#pragma once
#include "RentalQuoteService.hpp"
#include "../activity/ActivityPublisher.hpp"
#include <algorithm>
#include <functional>
#include <map>
#include <vector>

enum class BookingStatus { PENDING_APPROVAL, CONFIRMED, REJECTED, EXPIRED, CHECKED_OUT, RETURNED, COMPLETED, CANCELLED };

struct Booking {
    int id;
    std::string customer, owner, equipment;
    Quote quote;
    BookingStatus status;
    int listing = 0, quantity = 1;
    std::vector<int> units;
    std::string pickupLocation;
    std::string offlineCustomer;

    bool offline() const { return !offlineCustomer.empty(); }
};

inline const char* bookingStatusName(BookingStatus status) {
    switch (status) {
        case BookingStatus::PENDING_APPROVAL: return "Pending approval";
        case BookingStatus::CONFIRMED: return "Confirmed";
        case BookingStatus::REJECTED: return "Rejected";
        case BookingStatus::EXPIRED: return "Expired";
        case BookingStatus::CHECKED_OUT: return "Checked out";
        case BookingStatus::RETURNED: return "Returned, awaiting inspection";
        case BookingStatus::COMPLETED: return "Completed";
        case BookingStatus::CANCELLED: return "Cancelled";
    }
    throw std::logic_error("Unknown booking status");
}

class BookingService {
    ActivityPublisher& events;
    std::function<RentalTime()> clock;
    std::map<int, Booking> bookings;
    int next = 1;

    const Booking& add(Booking booking) {
        booking.id = next++;
        const auto id = booking.id;
        return bookings.emplace(id, std::move(booking)).first->second;
    }

    // Observer - Store the booking first so its event carries the assigned booking number.
    // A manual request alerts the owner. Instant confirmation alerts both parties.
    const Booking& recordRequest(Booking booking) {
        const auto& saved = add(std::move(booking));
        const auto action = saved.status == BookingStatus::CONFIRMED ? Action::BOOKING_CONFIRMED : Action::BOOKING_REQUESTED;
        events.publishEvent({saved.id, action, saved.customer, saved.owner, saved.customer});
        return saved;
    }

    // Change the status before publishing the decision. The owner is the actor and the customer
    // receives the outcome. The audit subscriber records both approvals and rejections.
    void reviewPrepared(Booking& booking, const std::string& actor, bool approve) {
        booking.status = approve ? BookingStatus::CONFIRMED : BookingStatus::REJECTED;
        events.publishEvent({booking.id, approve ? Action::BOOKING_APPROVED : Action::BOOKING_REJECTED,
            booking.customer, booking.owner, actor});
    }

public:
    // Use the shared publisher from RentHubState. By default the clock reads the Singleton,
    // but tests can supply a fixed time to check deadlines.
    explicit BookingService(ActivityPublisher& publisher,
            std::function<RentalTime()> now = [] { return RentalTimePolicy::instance().now(); })
        : events(publisher), clock(std::move(now)) {}

    const Booking& place(std::string customer, std::string owner, std::string equipment,
                         Quote quote, bool instant = false, int listing = 0, int quantity = 1, std::vector<int> units = {}, std::string pickupLocation = {}) {
        if (customer.empty() || owner.empty() || equipment.empty())
            throw std::invalid_argument("Required booking details missing");
        RentalTimePolicy::instance().requireFuture(quote.pickup, clock());
        return recordRequest({0, std::move(customer), std::move(owner), std::move(equipment), quote,
            instant ? BookingStatus::CONFIRMED : BookingStatus::PENDING_APPROVAL, listing, quantity,
            std::move(units), std::move(pickupLocation), ""});
    }

    std::vector<int> placeOrder(std::vector<Booking> prepared) {
        const auto now = clock();
        for (const auto& booking : prepared)
            RentalTimePolicy::instance().requireFuture(booking.quote.pickup, now);
        std::vector<int> ids;
        ids.reserve(prepared.size());
        // Each booking in the order gets its own ID and event, even when several share an owner.
        for (auto& booking : prepared) ids.push_back(recordRequest(std::move(booking)).id);
        return ids;
    }

    const Booking& placeOffline(std::string owner, std::string equipment, Quote quote, int listing,
            std::vector<int> units, std::string pickupLocation, std::string customerReference) {
        const auto quantity = static_cast<int>(units.size());
        const auto& booking = add({0, "", owner, std::move(equipment), quote, BookingStatus::CONFIRMED, listing, quantity,
            std::move(units), std::move(pickupLocation), std::move(customerReference)});
        // The empty customer ID identifies an offline rental. The audit log still records it.
        events.publishEvent({booking.id, Action::OFFLINE_RENTAL_RECORDED, "", owner, owner});
        return booking;
    }

    bool holdsStock(const Booking& booking) const {
        return booking.status == BookingStatus::CONFIRMED ||
            (booking.status == BookingStatus::PENDING_APPROVAL && booking.quote.pickup > clock());
    }

    int expirePending() {
        const auto now = clock();
        int expired = 0;
        for (auto& [id, booking] : bookings) {
            if (booking.status == BookingStatus::PENDING_APPROVAL && booking.quote.pickup <= now) {
                booking.status = BookingStatus::EXPIRED;
                ++expired;
                // Publish the expiry once when the status changes so both parties learn the hold ended.
                events.publishEvent({id, Action::BOOKING_EXPIRED, booking.customer, booking.owner, "system"});
            }
        }
        return expired;
    }

    // The protection proxy checks the reviewer before this method is called.
    void review(int id, const std::string& actor, bool approve) {
        expirePending();
        auto it = bookings.find(id);
        if (it == bookings.end()) throw std::invalid_argument("Booking not found");
        auto& booking = it->second;
        if (booking.status == BookingStatus::EXPIRED)
            throw std::invalid_argument("Booking expired at pickup time");
        if (booking.status != BookingStatus::PENDING_APPROVAL)
            throw std::invalid_argument("Booking cannot be reviewed");
        reviewPrepared(booking, actor, approve);
    }

    void reviewGroup(std::vector<Booking> prepared, const std::string& actor, bool approve) {
        expirePending();
        for (const auto& item : prepared) {
            if (get(item.id).status != BookingStatus::PENDING_APPROVAL)
                throw std::invalid_argument("The supplier booking changed before review");
        }
        for (auto& item : prepared) {
            auto& booking = bookings.at(item.id);
            if (approve) booking.units = std::move(item.units);
            reviewPrepared(booking, actor, approve);
        }
    }

    void assignUnits(int id, std::vector<int> units) {
        bookings.at(id).units = std::move(units);
    }

    void setStatus(int id, BookingStatus status) {
        bookings.at(id).status = status;
    }

    void applyExtension(int id, const Quote& extra) {
        auto& quote = bookings.at(id).quote;
        quote.base += extra.base;
        quote.rental += extra.rental;
        quote.ends = extra.ends;
    }

    void restore(const Booking& booking) {
        if (booking.id < 1 || !bookings.emplace(booking.id, booking).second)
            throw std::invalid_argument("Invalid saved booking");
        next = std::max(next, booking.id + 1);
    }

    const Booking& get(int id) const {
        auto it = bookings.find(id);
        if (it == bookings.end()) throw std::invalid_argument("Booking not found");
        return it->second;
    }

    const auto& all() const { return bookings; }
};
