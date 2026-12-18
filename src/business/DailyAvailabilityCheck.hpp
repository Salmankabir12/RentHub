#pragma once
#include "RentalFulfillment.hpp"

struct AvailabilityIssue {
    int booking;
    std::vector<int> unavailableUnits;
};

struct AvailabilityReview {
    std::size_t reservations = 0;
    std::vector<AvailabilityIssue> issues;
};

struct AvailabilityCheckRecord {
    RentalTime at;
    int expiredHolds;
    std::size_t reservations, flagged;
};

class DailyAvailabilityCheck {
    BookingService& bookings;
    const RentalFulfillment& fulfillment;
    ActivityPublisher& events;
    std::optional<AvailabilityCheckRecord> last;

public:
    DailyAvailabilityCheck(BookingService& bookings, const RentalFulfillment& fulfillment, ActivityPublisher& events)
        : bookings(bookings), fulfillment(fulfillment), events(events) {}

    const auto& lastCheck() const { return last; }

    AvailabilityReview review(RentalTime now, const std::string& owner = "") const {
        AvailabilityReview result;
        for (const auto& [id, booking] : bookings.all()) {
            if ((!owner.empty() && booking.owner != owner) || !booking.listing ||
                !bookings.holdsStock(booking) || booking.quote.ends <= now) continue;
            ++result.reservations;
            auto blocked = fulfillment.unavailableAssignedUnits(booking);
            if (!blocked.empty() || booking.units.empty())
                result.issues.push_back({id, std::move(blocked)});
        }
        return result;
    }

    void runIfDue(RentalTime now) {
        using namespace std::chrono;
        const auto expired = bookings.expirePending();
        if (last && floor<days>(last->at) >= floor<days>(now)) return;
        const auto result = review(now);
        last = AvailabilityCheckRecord{now, expired, result.reservations, result.issues.size()};

        // Observer - Log one summary for the daily check. Individual expired bookings have their own events.
        ActivityEvent event{0, Action::DAILY_AVAILABILITY_CHECKED, "", "", "system"};
        event.detail = std::to_string(expired) + " expired holds released | " +
            std::to_string(result.reservations) + " reservations checked | " +
            std::to_string(result.issues.size()) + " flagged";
        events.publishEvent(std::move(event));
    }

    void restore(AvailabilityCheckRecord record) {
        if (record.expiredHolds < 0 || record.flagged > record.reservations)
            throw std::invalid_argument("Invalid saved availability check");
        last = record;
    }
};
