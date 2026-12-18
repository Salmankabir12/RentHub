#pragma once
#include "AccountAccess.hpp"
#include "../business/BusinessSubscriptions.hpp"

class PlatformModeration {
    AccountAccess& access;
    BusinessSubscriptions& businesses;
    ActivityPublisher& events;

public:
    PlatformModeration(AccountAccess& access, BusinessSubscriptions& businesses, ActivityPublisher& events)
        : access(access), businesses(businesses), events(events) {}

    bool restricted(const Account& account) const {
        if (account.role() == Role::CUSTOMER) return access.bookingRestriction(account.id()) != nullptr;
        return account.role() == Role::BUSINESS_OWNER && businesses.storefrontPause(account.id()) != nullptr;
    }

    void change(const Account& admin, const std::string& id, bool restrict, const std::string& reason) {
        // Singleton - Verify the administrator and locate the affected account in the same registry.
        auto& registry = AccountRegistry::instance();
        if (admin.role() != Role::PLATFORM_ADMINISTRATOR || !registry.isRegistered(admin))
            throw std::invalid_argument("Only a signed-in administrator can moderate accounts");
        const auto* account = registry.find(id);
        if (!account || account->role() == Role::PLATFORM_ADMINISTRATOR)
            throw std::invalid_argument("Select a registered customer or business owner");
        if (restricted(*account) == restrict)
            throw std::invalid_argument(restrict ? "This account already has that restriction" : "This account has no restriction to restore");
        if (reason.size() > 240 || reason.find_first_not_of(" \t\r\n") == std::string::npos)
            throw std::invalid_argument("Enter a moderation reason of up to 240 characters");

        const bool customer = account->role() == Role::CUSTOMER;
        if (customer) access.restoreBookingRestriction(id, restrict ? reason : "");
        else businesses.restoreStorefrontPause(id, restrict ? reason : "");
        const auto action = customer
            ? (restrict ? Action::CUSTOMER_BOOKING_RESTRICTED : Action::CUSTOMER_BOOKING_RESTORED)
            : (restrict ? Action::STOREFRONT_PAUSED : Action::STOREFRONT_RESTORED);
        // Observer - Keep the administrator as actor and route the reason to the affected account.
        ActivityEvent event{0, action, customer ? id : "", customer ? "" : id, admin.id()};
        event.detail = reason;
        events.publishEvent(std::move(event));
    }
};
