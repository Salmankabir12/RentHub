#pragma once
#include "RentalFulfillment.hpp"

struct ReturnAmounts {
    Money lateFee, depositReturn, balanceDue;
};

struct ReturnSettlement {
    ReturnAmounts amounts;
    std::string reference;
    RentalTime recordedAt;
};

struct ReturnDispute {
    std::string filedBy, reason, decision;
    Money resolvedFee = 0;

    bool open() const { return decision.empty(); }
};

class RentalSettlement {
    const BookingService& bookings;
    const RentalFulfillment& fulfillment;
    const BillingRecords& billing;
    ActivityPublisher& events;
    std::map<std::string, Money> rates;
    std::map<int, ReturnSettlement> settlements;
    std::map<int, ReturnDispute> disputes;

    static bool filled(const std::string& text, std::size_t maxLength) {
        return text.size() <= maxLength && text.find_first_not_of(" \t\r\n") != std::string::npos;
    }

    static void requireRole(const Account& actor, Role role) {
        if (actor.role() != role || !AccountRegistry::instance().isRegistered(actor))
            throw std::invalid_argument("This operation requires a signed-in " + roleName(role));
    }

    // Observer - Both parties can follow a dispute or settlement using the same booking number.
    void publish(const Booking& booking, const Account& actor, Action action, std::string detail = "") {
        ActivityEvent event{booking.id, action, booking.customer, booking.owner, actor.id()};
        event.detail = std::move(detail);
        events.publishEvent(std::move(event));
    }

public:
    RentalSettlement(const BookingService& bookings, const RentalFulfillment& fulfillment,
        const BillingRecords& billing, ActivityPublisher& events)
        : bookings(bookings), fulfillment(fulfillment), billing(billing), events(events) {}

    const auto& allRates() const { return rates; }
    const auto& allSettlements() const { return settlements; }
    const auto& allDisputes() const { return disputes; }

    Money rate(const std::string& owner) const {
        const auto it = rates.find(owner);
        return it == rates.end() ? 0 : it->second;
    }

    void setRate(const Account& owner, Money amount) {
        requireRole(owner, Role::BUSINESS_OWNER);
        restoreRate(owner.id(), amount);
        // A change to the owner's late fee is audited without sending a booking notice.
        events.publishEvent({0, Action::LATE_FEE_POLICY_UPDATED, "", owner.id(), owner.id(), 0, {}, bdt(amount)});
    }

    const Booking& participantBooking(const Account& actor, int id) const {
        const auto& booking = bookings.get(id);
        if (!AccountRegistry::instance().isRegistered(actor) ||
            !((actor.role() == Role::CUSTOMER && actor.id() == booking.customer) ||
              (actor.role() == Role::BUSINESS_OWNER && actor.id() == booking.owner)))
            throw std::invalid_argument("This booking belongs to another account");
        return booking;
    }

    Money scheduledLateFee(const Booking& booking) const {
        if (booking.offline()) throw std::invalid_argument("Offline rental payments are handled outside RentHub");
        if (booking.status != BookingStatus::COMPLETED || booking.units.empty())
            throw std::invalid_argument("Finish the return inspection before settlement");
        const auto& entries = fulfillment.passport(booking.listing, booking.units.front());
        const auto returned = std::ranges::find_if(entries, [&](const UnitEntry& entry) {
            return entry.booking == booking.id && entry.action == UnitAction::RETURN;
        });
        if (returned == entries.end()) throw std::invalid_argument("Actual return time is missing");
        const auto late = std::max(RentalTime::duration::zero(), returned->time - booking.quote.ends);
        return std::chrono::ceil<std::chrono::hours>(late).count() * booking.quote.lateFeePerHour;
    }

    ReturnAmounts amounts(const Booking& booking) const {
        const auto dispute = disputes.find(booking.id);
        auto fee = scheduledLateFee(booking);
        if (dispute != disputes.end() && !dispute->second.open()) fee = dispute->second.resolvedFee;
        const auto deposit = booking.quote.deposit;
        return {fee, std::max<Money>(0, deposit - fee), std::max<Money>(0, fee - deposit)};
    }

    void openDispute(const Account& actor, int id, std::string reason) {
        const auto& booking = participantBooking(actor, id);
        scheduledLateFee(booking);
        if (settlements.contains(id) || disputes.contains(id))
            throw std::invalid_argument("This booking has already been settled or disputed");
        if (!filled(reason, 240)) throw std::invalid_argument("Enter a dispute reason of up to 240 characters");
        disputes.emplace(id, ReturnDispute{actor.id(), std::move(reason), ""});
        publish(booking, actor, Action::RETURN_DISPUTED);
    }

    void resolveDispute(const Account& admin, int id, Money finalFee, std::string decision) {
        requireRole(admin, Role::PLATFORM_ADMINISTRATOR);
        const auto& booking = bookings.get(id);
        const auto it = disputes.find(id);
        if (it == disputes.end() || !it->second.open())
            throw std::invalid_argument("Open return dispute not found");
        if (finalFee < 0 || finalFee > scheduledLateFee(booking))
            throw std::invalid_argument("The final late fee must be between zero and the quoted late fee");
        if (!filled(decision, 240))
            throw std::invalid_argument("Enter a resolution note of up to 240 characters");
        it->second.resolvedFee = finalFee;
        it->second.decision = std::move(decision);
        publish(booking, admin, Action::RETURN_DISPUTE_RESOLVED, "Final late fee " + bdt(finalFee));
    }

    void record(const Account& owner, int id, std::string reference, RentalTime now) {
        const auto& booking = participantBooking(owner, id);
        requireRole(owner, Role::BUSINESS_OWNER);
        if (settlements.contains(id)) throw std::invalid_argument("Return settlement already recorded");
        const auto dispute = disputes.find(id);
        if (dispute != disputes.end() && dispute->second.open())
            throw std::invalid_argument("The administrator must resolve the open dispute first");
        if (billing.outstanding(booking))
            throw std::invalid_argument("Record the remaining rental payment before settling the deposit");
        const auto totals = amounts(booking);
        if ((totals.depositReturn || totals.balanceDue) && !filled(reference, 120))
            throw std::invalid_argument("Enter the transfer reference for the payment or deposit return");
        settlements.emplace(id, ReturnSettlement{totals, std::move(reference), now});
        publish(booking, owner, Action::RETURN_SETTLED);
    }

    void restoreRate(std::string owner, Money amount) {
        if (amount < 0 || amount > 100000000 || amount % 100 != 0)
            throw std::invalid_argument("Enter a whole-BDT late fee within the supported range");
        rates.insert_or_assign(std::move(owner), amount);
    }

    void restoreDispute(int id, ReturnDispute dispute) {
        const auto& booking = bookings.get(id);
        if (dispute.resolvedFee < 0 || dispute.resolvedFee > scheduledLateFee(booking) ||
            !disputes.emplace(id, std::move(dispute)).second)
            throw std::invalid_argument("Invalid saved return dispute");
    }

    void restoreSettlement(int id, ReturnSettlement settlement) {
        const auto expected = amounts(bookings.get(id));
        const auto& stored = settlement.amounts;
        if (stored.lateFee != expected.lateFee || stored.depositReturn != expected.depositReturn ||
            stored.balanceDue != expected.balanceDue || !settlements.emplace(id, std::move(settlement)).second)
            throw std::invalid_argument("Invalid saved return settlement");
    }
};
