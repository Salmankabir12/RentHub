#pragma once
#include "AccountCreator.hpp"
#include "PasswordHash.hpp"

struct CustomerProfile {
    std::string fullName, phone, address, identificationReference;

    bool complete() const {
        const auto filled = [](const std::string& field, std::size_t maxLength) {
            return field.size() <= maxLength && field.find_first_not_of(" \t\r\n") != std::string::npos;
        };
        return filled(fullName, 120) && filled(phone, 32) && filled(address, 240)
            && filled(identificationReference, 80);
    }
};

struct AccountDetails {
    PasswordHash password;
    CustomerProfile profile;
};

class AccountAccess {
    std::map<std::string, AccountDetails> details;
    std::map<std::string, std::string> bookingRestrictions;

    // Factory Method - The role selects a creator. Each creator runs the shared create() steps
    // and overrides createAccount() to build its own account type.
    static const Account& create(Role role, const std::string& id) {
        switch (role) {
            case Role::CUSTOMER: return CustomerAccountCreator{}.create(id);
            case Role::BUSINESS_OWNER: return BusinessOwnerAccountCreator{}.create(id);
            case Role::PLATFORM_ADMINISTRATOR: return PlatformAdministratorAccountCreator{}.create(id);
        }
        throw std::invalid_argument("Unknown account role");
    }

    // Require renter details only for customer accounts. Owners submit a business application separately.
    static AccountDetails prepare(Role role, std::string_view password, CustomerProfile profile) {
        if (role == Role::CUSTOMER && !profile.complete())
            throw std::invalid_argument("Enter a full name, phone, address and identification reference");
        return {PasswordHash::create(password), std::move(profile)};
    }

public:
    // Public signup checks for reserved or duplicate IDs before calling the role-specific creator.
    const Account& registerAccount(Role role, const std::string& id, std::string_view password, CustomerProfile profile) {
        if (role == Role::PLATFORM_ADMINISTRATOR || id == "admin")
            throw std::invalid_argument("Administrator accounts require local setup");
        if (id.find_first_not_of(" \t\r\n") == std::string::npos)
            throw std::invalid_argument("Enter an identifier");
        if (AccountRegistry::instance().find(id))
            throw std::invalid_argument("Identifier already registered");
        // Prepare credentials first so invalid input cannot leave an account in the Singleton.
        auto record = prepare(role, password, std::move(profile));
        const auto& account = create(role, id);
        details.emplace(id, std::move(record));
        return account;
    }

    // Singleton - Reuse the registered object after checking its stored credentials.
    // Creating another object with the same ID would fail the proxy's identity check.
    const Account& login(const std::string& id, std::string_view password) const {
        const auto* account = AccountRegistry::instance().find(id);
        const auto* record = findDetails(id);
        if (!account || !record || !record->password.matches(password))
            throw std::invalid_argument("Invalid identifier or password");
        return *account;
    }

    // Local setup creates an administrator only if the registry has no existing admin account.
    void setupAdmin(std::string_view password) {
        const auto* current = AccountRegistry::instance().find("admin");
        if (current && current->role() != Role::PLATFORM_ADMINISTRATOR)
            throw std::invalid_argument("The admin identifier belongs to a legacy account with a different role");
        if (findDetails("admin")) throw std::invalid_argument("Administrator password is already set");
        auto record = prepare(Role::PLATFORM_ADMINISTRATOR, password, {});
        if (!current) create(Role::PLATFORM_ADMINISTRATOR, "admin");
        details.emplace("admin", std::move(record));
    }

    // Attach credentials to an existing account without running its creator again.
    void activateLegacy(const Account& account, std::string_view password, CustomerProfile profile) {
        if (account.role() == Role::PLATFORM_ADMINISTRATOR || account.id() == "admin")
            throw std::invalid_argument("Use local administrator setup");
        if (findDetails(account.id())) throw std::invalid_argument("Account already has a password");
        auto record = prepare(account.role(), password, std::move(profile));
        details.emplace(account.id(), std::move(record));
    }

    // Rebuild the correct concrete account from its saved role before restoring its login details.
    void restore(Role role, const std::string& id, AccountDetails record) {
        create(role, id);
        if (!record.password.hash.empty()) details.emplace(id, std::move(record));
    }

    const auto& allBookingRestrictions() const { return bookingRestrictions; }

    const std::string* bookingRestriction(const std::string& id) const {
        const auto it = bookingRestrictions.find(id);
        return it == bookingRestrictions.end() ? nullptr : &it->second;
    }

    void requireNewBooking(const std::string& id) const {
        if (bookingRestriction(id))
            throw std::invalid_argument("Your account is restricted from placing new rentals. See Notifications.");
    }

    void restoreBookingRestriction(const std::string& id, std::string reason) {
        // Check the shared directory before applying a restriction to a customer.
        const auto* account = AccountRegistry::instance().find(id);
        if (!account || account->role() != Role::CUSTOMER)
            throw std::invalid_argument("Booking restrictions require a registered customer");
        if (reason.empty()) bookingRestrictions.erase(id);
        else bookingRestrictions.insert_or_assign(id, std::move(reason));
    }

    const AccountDetails* findDetails(const std::string& id) const {
        const auto it = details.find(id);
        return it == details.end() ? nullptr : &it->second;
    }
};
