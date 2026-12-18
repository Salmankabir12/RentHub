#pragma once
#include <string>
#include <utility>

// Factory Method products: one Account subclass per platform role.
enum class Role {CUSTOMER,BUSINESS_OWNER,PLATFORM_ADMINISTRATOR};
enum class Permission {REQUEST_RENTAL,MANAGE_EQUIPMENT,REVIEW_BOOKINGS,VIEW_AUDIT_LOG};

// Convert the stored role into a display name for menus and access-denied messages.
inline std::string roleName(Role r){
    switch(r){
        case Role::CUSTOMER: return "Customer";
        case Role::BUSINESS_OWNER: return "Business Owner";
        case Role::PLATFORM_ADMINISTRATOR: return "Platform Administrator";
    }
    return {};
}

// Factory Method - Account is the common product returned by the role-specific creators.
// The registry owns the object. Its id() identifies it, role() selects the dashboard and
// can() answers the permission questions asked by ProtectedRentalOperations.
class Account {
    std::string identifier;
protected:
    explicit Account(std::string id):identifier(std::move(id)){}
public:
    // The registry deletes concrete accounts through Account pointers. Copying is disabled so each
    // registered object keeps a distinct identity for the proxy's pointer comparison.
    virtual ~Account()=default;
    Account(const Account&)=delete;
    Account& operator=(const Account&)=delete;
    const std::string& id() const {return identifier;}
    virtual Role role() const=0;
    virtual bool can(Permission p) const=0;
};

// CustomerAccountCreator produces this role for rental requests.
class CustomerAccount final: public Account {
public:
    explicit CustomerAccount(std::string id):Account(std::move(id)){}
    Role role() const override {return Role::CUSTOMER;}
    bool can(Permission p) const override {return p==Permission::REQUEST_RENTAL;}
};

// BusinessOwnerAccountCreator gives this role equipment and booking permissions.
// The proxy still checks which listing or booking belongs to this particular owner.
class BusinessOwnerAccount final: public Account {
public:
    explicit BusinessOwnerAccount(std::string id):Account(std::move(id)){}
    Role role() const override {return Role::BUSINESS_OWNER;}
    bool can(Permission p) const override {return p==Permission::MANAGE_EQUIPMENT||p==Permission::REVIEW_BOOKINGS;}
};

// PlatformAdministratorAccountCreator creates the audit viewer. Other admin actions
// such as application review check the administrator role in their own services.
class PlatformAdministratorAccount final: public Account {
public:
    explicit PlatformAdministratorAccount(std::string id):Account(std::move(id)){}
    Role role() const override {return Role::PLATFORM_ADMINISTRATOR;}
    bool can(Permission p) const override {return p==Permission::VIEW_AUDIT_LOG;}
};
