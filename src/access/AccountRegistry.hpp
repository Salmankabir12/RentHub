#pragma once
#include "Account.hpp"
#include <map>
#include <memory>
#include <stdexcept>

// Singleton: the one platform-wide directory of accounts.
// Account factories register accounts here; the protection proxy verifies identities here.
class AccountRegistry {
    // The map owns each role-specific account through a unique_ptr, indexed by its login ID.
    std::map<std::string,std::unique_ptr<Account>> accounts;
    // The private constructor blocks ordinary callers. RentHubState can clear the registry on reload.
    // Clearing the map invalidates old account references, so look up users again after a reload.
    AccountRegistry()=default;
    friend class RentHubState;
    void clear() { accounts.clear(); }
public:
    // Disable copying and moving so callers always work with the original directory.
    AccountRegistry(const AccountRegistry&)=delete;
    AccountRegistry& operator=(const AccountRegistry&)=delete;
    AccountRegistry(AccountRegistry&&)=delete;
    AccountRegistry& operator=(AccountRegistry&&)=delete;

    // instance() returns the same object within one process. Separate web and terminal processes
    // share saved data through the database, each with its own in-memory registry.
    static AccountRegistry& instance(){
        static AccountRegistry registry; // created on first use, thread-safe since C++11
        return registry;
    }

    // A lookup borrows the stored account or returns nullptr when the ID is unknown.
    const Account* find(const std::string& id) const {
        auto it=accounts.find(id);
        return it==accounts.end()?nullptr:it->second.get();
    }

    // Take ownership only through this entry point. A repeated ID cannot replace an existing user.
    const Account& add(std::unique_ptr<Account> account){
        if(!account) throw std::invalid_argument("Account required");
        auto [it,inserted]=accounts.emplace(account->id(),std::move(account));
        if(!inserted) throw std::invalid_argument("Identifier already registered");
        return *it->second;
    }

    // True only for the exact object the registry owns, so a copy-constructed or
    // hand-made Account with a borrowed identifier is not accepted.
    bool isRegistered(const Account& account) const {return find(account.id())==&account;}

    // Expose a read-only view of the directory for persistence and administrator listings.
    const auto& all() const {return accounts;}
};
