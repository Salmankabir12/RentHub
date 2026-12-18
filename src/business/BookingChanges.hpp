#pragma once
#include "RentalFulfillment.hpp"

enum class ExtensionStatus { PENDING, APPROVED, REJECTED };

struct ExtensionRequest {
    RentalTime ends;
    Money charge;
    ExtensionStatus status;
};

class BookingChanges {
    BookingService& bookings;
    const RentalFulfillment& fulfillment;
    BillingRecords& billing;
    ActivityPublisher& events;
    std::map<int, ExtensionRequest> extensions;

    const Booking& customerBooking(const Account& customer, int id) const {
        const auto& booking = bookings.get(id);
        if (customer.role() != Role::CUSTOMER || booking.customer != customer.id())
            throw std::invalid_argument("This booking belongs to another customer");
        return booking;
    }

    // Observer - Send a cancellation, extension or refund event with both parties and the caller's ID.
    void publish(const Booking& booking, const Account& actor, Action action, std::string detail = "") {
        ActivityEvent event{booking.id, action, booking.customer, booking.owner, actor.id()};
        event.detail = std::move(detail);
        events.publishEvent(std::move(event));
    }

public:
    BookingChanges(BookingService& bookings, const RentalFulfillment& fulfillment, BillingRecords& billing,
        ActivityPublisher& events) : bookings(bookings), fulfillment(fulfillment), billing(billing), events(events) {}

    const auto& allExtensions() const { return extensions; }

    bool canExtend(const Booking& booking, RentalTime now) const {
        return (booking.status == BookingStatus::CONFIRMED || booking.status == BookingStatus::CHECKED_OUT)
            && booking.quote.ends > now;
    }

    void cancel(const Account& customer, int id, RentalTime now) {
        const auto& booking = customerBooking(customer, id);
        if ((booking.status != BookingStatus::PENDING_APPROVAL && booking.status != BookingStatus::CONFIRMED) ||
            now >= booking.quote.pickup)
            throw std::invalid_argument("Only pending or confirmed bookings can be cancelled before pickup");
        bookings.setStatus(id, BookingStatus::CANCELLED);
        publish(booking, customer, Action::BOOKING_CANCELLED);
    }

    Quote quoteExtension(const Account& customer, int id, int extraPeriods, RentalTime now) const {
        const auto& booking = customerBooking(customer, id);
        if (!canExtend(booking, now))
            throw std::invalid_argument("Only confirmed or checked-out bookings can be extended before the return deadline");
        if (!booking.quote.hoursPerPeriod)
            throw std::invalid_argument("The original billing terms were not saved for this booking");
        // Strategy - Reuse the original unit of time and accepted rate for an extension.
        // Start at the old return time. Zero deposit and an empty service list avoid charging either twice.
        const HourlyBilling hourly;
        const DailyBilling daily;
        const Billing& rule = booking.quote.hoursPerPeriod == 1 ? static_cast<const Billing&>(hourly)
                                                                : static_cast<const Billing&>(daily);
        const auto rate = booking.quote.acceptedRate;
        const auto extra = RentalQuoteService{}.calculate({extraPeriods, booking.quantity, rule, booking.quote.ends},
            rate, rate, 0, {});
        if (extra.ends - booking.quote.pickup > std::chrono::hours{365 * booking.quote.hoursPerPeriod})
            throw std::invalid_argument("The total rental cannot exceed 365 billing periods");
        fulfillment.requireExtensionAvailability(booking, extra.ends);
        return extra;
    }

    void requestExtension(const Account& customer, int id, int extraPeriods, RentalTime now) {
        const auto it = extensions.find(id);
        if (it != extensions.end() && it->second.status == ExtensionStatus::PENDING)
            throw std::invalid_argument("There is already an extension request awaiting review");
        const auto extra = quoteExtension(customer, id, extraPeriods, now);
        extensions.insert_or_assign(id, ExtensionRequest{extra.ends, extra.rental, ExtensionStatus::PENDING});
        publish(bookings.get(id), customer, Action::EXTENSION_REQUESTED,
            formatTime(extra.ends) + " | " + bdt(extra.rental));
    }

    void reviewExtension(const Account& owner, int id, bool approve, RentalTime now) {
        const auto& booking = bookings.get(id);
        const auto it = extensions.find(id);
        if (it == extensions.end() || it->second.status != ExtensionStatus::PENDING || !canExtend(booking, now))
            throw std::invalid_argument("No active extension request for this booking");
        auto& request = it->second;
        if (approve) {
            fulfillment.requireExtensionAvailability(booking, request.ends);
            bookings.applyExtension(id, Quote{request.charge, request.charge, 0, booking.quote.ends, request.ends});
        }
        request.status = approve ? ExtensionStatus::APPROVED : ExtensionStatus::REJECTED;
        publish(booking, owner, approve ? Action::EXTENSION_APPROVED : Action::EXTENSION_REJECTED,
            formatTime(request.ends) + " | " + bdt(request.charge));
    }

    void recordRefund(const Account& owner, int id, std::string reference) {
        const auto& booking = bookings.get(id);
        const auto amount = billing.refundDue(booking);
        billing.recordRefund(owner, booking, std::move(reference));
        publish(booking, owner, Action::RENTAL_REFUND_RECORDED, bdt(amount));
    }

    void restoreExtension(int booking, ExtensionRequest request) {
        bookings.get(booking);
        if (!extensions.emplace(booking, request).second)
            throw std::invalid_argument("Duplicate saved extension request");
    }
};
