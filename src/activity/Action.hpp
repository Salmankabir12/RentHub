#pragma once
#include <string>

// Observer - Each event has one action. NotificationSubscriber tests ranges of these values,
// so their order also affects which accounts receive a message.
enum class Action {
    BOOKING_REQUESTED, BOOKING_CONFIRMED, BOOKING_APPROVED, BOOKING_REJECTED, ACCESS_DENIED, BOOKING_EXPIRED,
    BUSINESS_SUBMITTED, BUSINESS_REVIEWED, SUBSCRIPTION_PLAN_UPDATED, SUBSCRIPTION_SUBMITTED,
    SUBSCRIPTION_REJECTED, SUBSCRIPTION_VERIFIED,
    RENTAL_HANDED_OVER, RENTAL_RETURNED, UNIT_INSPECTED, UNIT_DAMAGED, UNIT_REPAIRED,
    BOOKING_CANCELLED, EXTENSION_REQUESTED, EXTENSION_APPROVED, EXTENSION_REJECTED, RENTAL_REFUND_RECORDED,
    LATE_FEE_POLICY_UPDATED, RETURN_DISPUTED, RETURN_DISPUTE_RESOLVED, RETURN_SETTLED,
    BRANCH_UPDATED, STOREFRONT_UPDATED, LISTING_CATALOG_UPDATED, OFFLINE_RENTAL_RECORDED, PHYSICAL_STOCK_UPDATED, DAILY_AVAILABILITY_CHECKED,
    CUSTOMER_BOOKING_RESTRICTED, CUSTOMER_BOOKING_RESTORED, STOREFRONT_PAUSED, STOREFRONT_RESTORED
};

// Convert an event type into the text the audit log and account inboxes display.
inline std::string message(Action action) {
    switch (action) {
        case Action::BOOKING_REQUESTED: return "New booking request";
        case Action::BOOKING_CONFIRMED: return "Booking confirmed automatically";
        case Action::BOOKING_APPROVED: return "Booking approved";
        case Action::BOOKING_REJECTED: return "Booking rejected";
        case Action::ACCESS_DENIED: return "Access denied";
        case Action::BOOKING_EXPIRED: return "Booking expired at pickup";
        case Action::BUSINESS_SUBMITTED: return "Business application submitted";
        case Action::BUSINESS_REVIEWED: return "Business application reviewed";
        case Action::SUBSCRIPTION_PLAN_UPDATED: return "Subscription plan updated";
        case Action::SUBSCRIPTION_SUBMITTED: return "Subscription payment submitted";
        case Action::SUBSCRIPTION_REJECTED: return "Subscription payment rejected";
        case Action::SUBSCRIPTION_VERIFIED: return "Subscription payment verified";
        case Action::RENTAL_HANDED_OVER: return "Equipment handed over";
        case Action::RENTAL_RETURNED: return "Equipment returned";
        case Action::UNIT_INSPECTED: return "Unit passed inspection";
        case Action::UNIT_DAMAGED: return "Unit failed inspection";
        case Action::UNIT_REPAIRED: return "Unit repaired";
        case Action::BOOKING_CANCELLED: return "Booking cancelled";
        case Action::EXTENSION_REQUESTED: return "Booking extension requested";
        case Action::EXTENSION_APPROVED: return "Booking extension approved";
        case Action::EXTENSION_REJECTED: return "Booking extension declined";
        case Action::RENTAL_REFUND_RECORDED: return "Cancellation refund recorded";
        case Action::LATE_FEE_POLICY_UPDATED: return "Business late fee updated";
        case Action::RETURN_DISPUTED: return "Return dispute opened";
        case Action::RETURN_DISPUTE_RESOLVED: return "Return dispute resolved";
        case Action::RETURN_SETTLED: return "Return settlement recorded";
        case Action::BRANCH_UPDATED: return "Business branch updated";
        case Action::STOREFRONT_UPDATED: return "Business storefront updated";
        case Action::LISTING_CATALOG_UPDATED: return "Equipment catalog updated";
        case Action::OFFLINE_RENTAL_RECORDED: return "Offline rental recorded";
        case Action::PHYSICAL_STOCK_UPDATED: return "Physical stock updated";
        case Action::DAILY_AVAILABILITY_CHECKED: return "Daily availability check completed";
        case Action::CUSTOMER_BOOKING_RESTRICTED: return "Customer booking access restricted";
        case Action::CUSTOMER_BOOKING_RESTORED: return "Customer booking access restored";
        case Action::STOREFRONT_PAUSED: return "Business storefront paused";
        case Action::STOREFRONT_RESTORED: return "Business storefront restored";
    }
    return {};
}
