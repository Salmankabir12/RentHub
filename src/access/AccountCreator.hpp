#pragma once
#include "AccountRegistry.hpp"

// Factory Method: create() registers the account; each subclass decides which
// Account type createAccount() produces.
class AccountCreator {
public:
    virtual ~AccountCreator()=default;

    // All creators share this entry point. Validate the identifier once before selecting the product.
    const Account& create(const std::string& id) const {
        if(id.empty()||id.size()>64) throw std::invalid_argument("Identifier must be 1-64 characters");
        // The subclass supplies the account. The Singleton takes ownership and returns a reference
        // that sign-in and the protection proxy can look up again.
        return AccountRegistry::instance().add(createAccount(id));
    }

protected:
    // This pure virtual function is the factory method. Each override chooses a concrete Account.
    virtual std::unique_ptr<Account> createAccount(const std::string& id) const=0;
};

// The customer creator constructs the account used to request rentals.
class CustomerAccountCreator final: public AccountCreator {
protected:
    std::unique_ptr<Account> createAccount(const std::string& id) const override {return std::make_unique<CustomerAccount>(id);}
};

// Creating the owner account and approving its business are separate steps.
// RentHubState::registerBusiness submits the application after this creator runs.
class BusinessOwnerAccountCreator final: public AccountCreator {
protected:
    std::unique_ptr<Account> createAccount(const std::string& id) const override {return std::make_unique<BusinessOwnerAccount>(id);}
};

// Local setup and saved-account restoration use this creator for the administrator role.
class PlatformAdministratorAccountCreator final: public AccountCreator {
protected:
    std::unique_ptr<Account> createAccount(const std::string& id) const override {return std::make_unique<PlatformAdministratorAccount>(id);}
};
