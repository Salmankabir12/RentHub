#pragma once
#include "EquipmentInventory.hpp"
#include "../access/AccountAccess.hpp"
#include "../billing/BillingDocuments.hpp"
#include <optional>

enum class UnitAction { HANDOVER, RETURN, INSPECTION_PASSED, INSPECTION_FAILED, SERVICE_COMPLETED, STOCK_ADDED, STOCK_UNAVAILABLE, STOCK_RESTORED };

inline const char* unitActionName(UnitAction action) {
    switch (action) {
        case UnitAction::HANDOVER: return "Handed over";
        case UnitAction::RETURN: return "Returned, awaiting inspection";
        case UnitAction::INSPECTION_PASSED: return "Passed inspection";
        case UnitAction::INSPECTION_FAILED: return "Damaged, awaiting repair";
        case UnitAction::SERVICE_COMPLETED: return "Repair completed";
        case UnitAction::STOCK_ADDED: return "Physical unit added";
        case UnitAction::STOCK_UNAVAILABLE: return "Manually unavailable";
        case UnitAction::STOCK_RESTORED: return "Returned to stock";
    }
    return "";
}

struct UnitEntry {
    int booking;
    UnitAction action;
    RentalTime time;
    std::string actor, note;
};

struct OfflineRentalDraft {
    std::optional<RentalTime> scheduledPickup;
    std::chrono::hours duration;
    int quantity;
    std::string customerReference, checklist;
};

class RentalFulfillment {
    const EquipmentInventory& inventory;
    BookingService& bookings;
    const AccountAccess& access;
    const BillingRecords& billing;
    ActivityPublisher& events;
    std::map<std::pair<int, int>, std::vector<UnitEntry>> passports;

    const UnitEntry* latest(int listing, int unit) const {
        const auto it = passports.find({listing, unit});
        return it == passports.end() ? nullptr : &it->second.back();
    }

    std::vector<int> availableUnits(int listing, RentalTime start, RentalTime end, int except = 0, bool extending = false,
            const std::vector<Booking>& staged = {}) const {
        const auto stock = inventory.get(listing).stock;
        std::vector<bool> reserved(stock + 1);
        for (const auto& [id, booking] : bookings.all()) {
            if (id == except || booking.listing != listing || !bookings.holdsStock(booking) ||
                booking.quote.pickup >= end || start >= booking.quote.ends)
                continue;
            for (const int unit : booking.units) reserved.at(unit) = true;
        }

        for (const auto& booking : staged) {
            if (booking.listing != listing || booking.quote.pickup >= end || start >= booking.quote.ends) continue;
            for (const int unit : booking.units) reserved.at(unit) = true;
        }

        std::vector<int> available;
        for (int unit = 1; unit <= stock; ++unit) {
            const auto* entry = latest(listing, unit);
            if (!reserved[unit] && (!entry || entry->action == UnitAction::INSPECTION_PASSED ||
                entry->action == UnitAction::SERVICE_COMPLETED || entry->action == UnitAction::STOCK_ADDED ||
                entry->action == UnitAction::STOCK_RESTORED ||
                (extending && entry->booking == except && entry->action == UnitAction::HANDOVER)))
                available.push_back(unit);
        }
        return available;
    }

    std::vector<int> recheckUnits(const Booking& booking, RentalTime start, const std::vector<Booking>& staged = {}) const {
        auto units = availableUnits(booking.listing, start, booking.quote.ends, booking.id, false, staged);
        if (static_cast<int>(units.size()) < booking.quantity)
            throw std::invalid_argument("The reserved quantity is unavailable");
        std::stable_partition(units.begin(), units.end(), [&](int unit) {
            return std::ranges::find(booking.units, unit) != booking.units.end();
        });
        units.resize(booking.quantity);
        return units;
    }

    // Observer - Publish the booking, parties and actor so pickup, return and inspection changes
    // reach the same subscribers as the original booking.
    void publish(const Booking& booking, Action action, const Account& actor, const std::string& note = "") {
        ActivityEvent event{booking.id, action, booking.customer, booking.owner, actor.id()};
        event.detail = note;
        events.publishEvent(std::move(event));
    }

    std::vector<int> selectUnits(int listing, int quantity, RentalTime start, RentalTime end, const std::vector<Booking>& staged = {}) const {
        auto units = availableUnits(listing, start, end, 0, false, staged);
        if (quantity < 1 || quantity > static_cast<int>(units.size()))
            throw std::invalid_argument("Insufficient availability for " + inventory.get(listing).name);
        units.resize(quantity);
        return units;
    }

    void checkOut(const Account& actor, const Booking& booking, std::vector<int> units,
            const std::string& checklist, RentalTime now) {
        for (const int unit : units)
            passports[{booking.listing, unit}].push_back({booking.id, UnitAction::HANDOVER, now, actor.id(), checklist});
        bookings.assignUnits(booking.id, std::move(units));
        bookings.setStatus(booking.id, BookingStatus::CHECKED_OUT);
        publish(booking, Action::RENTAL_HANDED_OVER, actor);
    }

    // Stock changes have a listing ID in their detail and no customer inbox recipient.
    void auditStock(const Account& actor, int listing, std::string detail) {
        ActivityEvent event{0, Action::PHYSICAL_STOCK_UPDATED, "", actor.id(), actor.id()};
        event.detail = "Listing " + std::to_string(listing) + " | " + detail;
        events.publishEvent(std::move(event));
    }

    void validateHandover(const Booking& booking, const std::string& identification, RentalTime now) const {
        if (booking.status != BookingStatus::CONFIRMED)
            throw std::invalid_argument("Only a confirmed booking can be handed over");
        if (now < booking.quote.pickup || now >= booking.quote.ends)
            throw std::invalid_argument("Hand over equipment during the scheduled rental window");
        if (!booking.offline()) {
            const auto* customer = access.findDetails(booking.customer);
            if (!customer || !customer->profile.complete() || identification != customer->profile.identificationReference)
                throw std::invalid_argument("Customer identification does not match the booking profile");
            if (billing.paid(booking.id) < booking.quote.total())
                throw std::invalid_argument("Record the required rental payment and deposit before handover");
        }
    }

    static void requireNote(const std::string& note) {
        if (note.size() > 240 || note.find_first_not_of(" \t\r\n") == std::string::npos)
            throw std::invalid_argument("Enter a checklist or condition note of up to 240 characters");
    }

public:
    RentalFulfillment(const EquipmentInventory& inventory, BookingService& bookings, const AccountAccess& access,
            const BillingRecords& billing, ActivityPublisher& events)
        : inventory(inventory), bookings(bookings), access(access), billing(billing), events(events) {}

    const auto& allPassports() const { return passports; }

    const std::vector<UnitEntry>& passport(int listing, int unit) const {
        requireUnit(listing, unit);
        static const std::vector<UnitEntry> empty;
        const auto it = passports.find({listing, unit});
        return it == passports.end() ? empty : it->second;
    }

    void requireUnit(int listing, int unit) const {
        if (unit < 1 || unit > inventory.get(listing).stock)
            throw std::invalid_argument("Unit number not found for this listing");
    }

    int available(int listing, RentalTime start, RentalTime end) const {
        return static_cast<int>(availableUnits(listing, start, end).size());
    }

    std::vector<int> unavailableAssignedUnits(const Booking& booking) const {
        const auto available = availableUnits(booking.listing, booking.quote.pickup, booking.quote.ends, booking.id);
        std::vector<int> blocked;
        for (const int unit : booking.units)
            if (!std::ranges::binary_search(available, unit)) blocked.push_back(unit);
        return blocked;
    }

    std::vector<int> planOrderUnits(int listing, int quantity, const Quote& quote,
            const std::vector<Booking>& staged) const {
        return selectUnits(listing, quantity, quote.pickup, quote.ends, staged);
    }

    void reviewGroup(const Account& actor, const std::vector<int>& ids, bool approve) {
        bookings.expirePending();
        std::vector<Booking> staged;
        for (const int id : ids) {
            const auto& booking = bookings.get(id);
            if (booking.status != BookingStatus::PENDING_APPROVAL) continue;
            auto planned = booking;
            if (approve) planned.units = recheckUnits(booking, booking.quote.pickup, staged);
            staged.push_back(std::move(planned));
        }
        if (staged.empty()) throw std::invalid_argument("No pending items in this supplier booking");
        bookings.reviewGroup(std::move(staged), actor.id(), approve);
    }

    void requireExtensionAvailability(const Booking& booking, RentalTime end) const {
        const auto units = availableUnits(booking.listing, booking.quote.ends, end, booking.id,
            booking.status == BookingStatus::CHECKED_OUT);
        if (booking.units.empty() || !std::ranges::all_of(booking.units, [&](int unit) {
            return std::ranges::binary_search(units, unit);
        }))
            throw std::invalid_argument("The assigned units are not available for that extension");
    }

    const Booking& reserve(const Account& customer, int listingId, int quantity, const Quote& quote,
            std::string pickupLocation = {}, std::optional<bool> instantOverride = std::nullopt) {
        const auto& listing = inventory.get(listingId);
        return bookings.place(customer.id(), listing.owner, listing.name, quote, instantOverride.value_or(listing.instant),
            listingId, quantity, selectUnits(listingId, quantity, quote.pickup, quote.ends), std::move(pickupLocation));
    }

    int recordOffline(const Account& actor, int listingId, OfflineRentalDraft draft, std::string pickupLocation, RentalTime now) {
        const auto& listing = inventory.get(listingId);
        if (draft.customerReference.size() > 100 || draft.customerReference.find_first_not_of(" \t\r\n") == std::string::npos)
            throw std::invalid_argument("Enter a walk-in customer reference of up to 100 characters");
        if (draft.duration <= std::chrono::hours{0} || draft.duration > std::chrono::hours{24 * 365})
            throw std::invalid_argument("Offline rental duration is out of range");
        if (draft.scheduledPickup) RentalTimePolicy::instance().requireFuture(*draft.scheduledPickup, now);
        else requireNote(draft.checklist);
        const auto pickup = draft.scheduledPickup.value_or(now);
        const Quote quote{0, 0, 0, pickup, pickup + draft.duration};
        auto units = selectUnits(listingId, draft.quantity, quote.pickup, quote.ends);
        const auto& booking = bookings.placeOffline(listing.owner, listing.name, quote, listingId, units,
            std::move(pickupLocation), std::move(draft.customerReference));
        if (!draft.scheduledPickup) checkOut(actor, booking, std::move(units), draft.checklist, now);
        return booking.id;
    }

    void cancelOffline(const Account& actor, int id) {
        const auto& booking = bookings.get(id);
        if (!booking.offline() || booking.status != BookingStatus::CONFIRMED)
            throw std::invalid_argument("Only a scheduled offline rental awaiting pickup can be cancelled here");
        bookings.setStatus(id, BookingStatus::CANCELLED);
        publish(booking, Action::BOOKING_CANCELLED, actor);
    }

    void recordAddedStock(const Account& actor, int listing, int firstUnit, int count, RentalTime now) {
        for (int unit = firstUnit; unit < firstUnit + count; ++unit)
            passports[{listing, unit}].push_back({0, UnitAction::STOCK_ADDED, now, actor.id(), "Added to physical stock"});
        auditStock(actor, listing, "Added " + std::to_string(count) + " physical units");
    }

    void changeUnitAvailability(const Account& actor, int listing, int unit, bool makeAvailable,
            const std::string& note, RentalTime now) {
        requireUnit(listing, unit);
        requireNote(note);
        const auto* entry = latest(listing, unit);
        const bool manualBlock = entry && entry->action == UnitAction::STOCK_UNAVAILABLE;
        if (makeAvailable && !manualBlock)
            throw std::invalid_argument("Only a manually unavailable unit can be restored here");
        if (!makeAvailable && (manualBlock || (entry && (entry->action == UnitAction::HANDOVER ||
            entry->action == UnitAction::RETURN || entry->action == UnitAction::INSPECTION_FAILED))))
            throw std::invalid_argument("This unit is already unavailable. Use return, inspection or repair as applicable");
        passports[{listing, unit}].push_back({0, makeAvailable ? UnitAction::STOCK_RESTORED : UnitAction::STOCK_UNAVAILABLE,
            now, actor.id(), note});
        auditStock(actor, listing, "Unit " + std::to_string(unit) + (makeAvailable ? " restored" : " marked unavailable"));
    }

    void allocateLegacy(RentalTime now) {
        std::vector<int> ids;
        for (const auto& [id, booking] : bookings.all()) {
            if (booking.listing && booking.quote.ends > now && bookings.holdsStock(booking))
                ids.push_back(id);
        }
        std::ranges::sort(ids, {}, [this](int id) { return bookings.get(id).quote.pickup; });
        for (const int id : ids) {
            const auto& booking = bookings.get(id);
            auto units = availableUnits(booking.listing, booking.quote.pickup, booking.quote.ends, id);
            if (static_cast<int>(units.size()) < booking.quantity)
                throw std::invalid_argument("Existing equipment reservations exceed stock");
            units.resize(booking.quantity);
            bookings.assignUnits(id, std::move(units));
        }
    }

    void review(const Account& actor, int id, bool approve) {
        bookings.expirePending();
        const auto& booking = bookings.get(id);
        if (approve && booking.status == BookingStatus::PENDING_APPROVAL)
            bookings.assignUnits(id, recheckUnits(booking, booking.quote.pickup));
        bookings.review(id, actor.id(), approve);
    }

    void handOver(const Account& actor, int id, const std::string& identification, const std::string& checklist, RentalTime now) {
        const auto& booking = bookings.get(id);
        validateHandover(booking, identification, now);
        requireNote(checklist);
        checkOut(actor, booking, recheckUnits(booking, now), checklist, now);
    }

    void handOverGroup(const Account& actor, const std::vector<int>& ids, const std::string& identification,
            const std::string& checklist, RentalTime now) {
        requireNote(checklist);
        std::vector<Booking> staged;
        for (int id : ids) {
            const auto& booking = bookings.get(id);
            if (booking.status == BookingStatus::CANCELLED || booking.status == BookingStatus::REJECTED ||
                booking.status == BookingStatus::EXPIRED || booking.status == BookingStatus::CHECKED_OUT ||
                booking.status == BookingStatus::RETURNED || booking.status == BookingStatus::COMPLETED) continue;
            validateHandover(booking, identification, now);
            auto planned = booking;
            planned.units = recheckUnits(booking, now, staged);
            staged.push_back(std::move(planned));
        }
        if (staged.empty()) throw std::invalid_argument("No equipment in this supplier booking is ready for pickup");
        for (auto& item : staged)
            checkOut(actor, bookings.get(item.id), std::move(item.units), checklist, now);
    }

    void recordReturn(const Account& actor, int id, const std::string& checklist, RentalTime now) {
        const auto& booking = bookings.get(id);
        if (booking.status != BookingStatus::CHECKED_OUT)
            throw std::invalid_argument("Only checked-out equipment can be returned");
        requireNote(checklist);
        for (const int unit : booking.units)
            passports.at({booking.listing, unit}).push_back({id, UnitAction::RETURN, now, actor.id(), checklist});
        bookings.setStatus(id, BookingStatus::RETURNED);
        publish(booking, Action::RENTAL_RETURNED, actor);
    }

    void returnGroup(const Account& actor, const std::vector<int>& ids, const std::string& checklist, RentalTime now) {
        requireNote(checklist);
        bool returned = false;
        for (int id : ids) {
            if (bookings.get(id).status == BookingStatus::CHECKED_OUT) {
                recordReturn(actor, id, checklist, now);
                returned = true;
            }
        }
        if (!returned) throw std::invalid_argument("No checked-out equipment in this supplier booking");
    }

    void inspect(const Account& actor, int id, int unit, bool passed, const std::string& note, RentalTime now) {
        const auto& booking = bookings.get(id);
        if (booking.status != BookingStatus::RETURNED || std::ranges::find(booking.units, unit) == booking.units.end())
            throw std::invalid_argument("Select a returned unit from this booking");
        const auto* entry = latest(booking.listing, unit);
        if (!entry || entry->booking != id || entry->action != UnitAction::RETURN)
            throw std::invalid_argument("This unit was already inspected");
        requireNote(note);
        passports.at({booking.listing, unit}).push_back({id,
            passed ? UnitAction::INSPECTION_PASSED : UnitAction::INSPECTION_FAILED, now, actor.id(), note});

        const bool fullyInspected = std::ranges::none_of(booking.units, [&](int item) {
            const auto* last = latest(booking.listing, item);
            return last && last->booking == id && last->action == UnitAction::RETURN;
        });
        if (fullyInspected) bookings.setStatus(id, BookingStatus::COMPLETED);
        publish(booking, passed ? Action::UNIT_INSPECTED : Action::UNIT_DAMAGED, actor, "Unit " + std::to_string(unit));
    }

    void completeService(const Account& actor, int listing, int unit, const std::string& note, RentalTime now) {
        requireUnit(listing, unit);
        const auto* entry = latest(listing, unit);
        if (!entry || entry->action != UnitAction::INSPECTION_FAILED)
            throw std::invalid_argument("Only a damaged unit can be marked repaired");
        requireNote(note);
        const int id = entry->booking;
        passports.at({listing, unit}).push_back({id, UnitAction::SERVICE_COMPLETED, now, actor.id(), note});
        publish(bookings.get(id), Action::UNIT_REPAIRED, actor, "Unit " + std::to_string(unit));
    }

    void restoreEntry(int listing, int unit, UnitEntry entry) {
        requireUnit(listing, unit);
        if (entry.action >= UnitAction::STOCK_ADDED) {
            if (entry.booking) throw std::invalid_argument("Invalid booking on a saved stock adjustment");
        } else {
            const auto& booking = bookings.get(entry.booking);
            if (booking.listing != listing || std::ranges::find(booking.units, unit) == booking.units.end())
                throw std::invalid_argument("Invalid booking link in saved Unit Passport");
        }
        passports[{listing, unit}].push_back(std::move(entry));
    }
};
