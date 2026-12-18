// Tests for Factory Method, Singleton and Proxy.
#include "access/AccountCreator.hpp"
#include "access/RentalApplicationService.hpp"
#include "access/ProtectedRentalOperations.hpp"
#include <iostream>
#include <type_traits>

static int failures=0;
static void check(bool ok,const char* name){if(!ok){++failures;std::cerr<<"FAILED: "<<name<<'\n';}}
template<class E,class F> static bool throws(F&& f){try{f();}catch(const E&){return true;}catch(...){return false;}return false;}

static void singletonTests(){
    static_assert(!std::is_copy_constructible_v<AccountRegistry>&&!std::is_move_constructible_v<AccountRegistry>,"registry must not be copyable");
    static_assert(!std::is_default_constructible_v<AccountRegistry>,"registry constructor must be private");
    check(&AccountRegistry::instance()==&AccountRegistry::instance(),"Singleton: one instance");
    CustomerAccountCreator customers;
    const Account& a=customers.create("singleton-customer");
    check(AccountRegistry::instance().find("singleton-customer")==&a,"Singleton: factories register in the shared instance");
}

static void factoryMethodTests(){
    CustomerAccountCreator customers;BusinessOwnerAccountCreator owners;PlatformAdministratorAccountCreator admins;
    const AccountCreator* creators[]{&customers,&owners,&admins};
    const Role expected[]{Role::CUSTOMER,Role::BUSINESS_OWNER,Role::PLATFORM_ADMINISTRATOR};
    const char* ids[]{"fm-customer","fm-owner","fm-admin"};
    for(int i=0;i<3;++i) check(creators[i]->create(ids[i]).role()==expected[i],"Factory Method: each creator makes its own account type");

    const Account& c=*AccountRegistry::instance().find("fm-customer");
    const Account& o=*AccountRegistry::instance().find("fm-owner");
    check(c.can(Permission::REQUEST_RENTAL)&&!c.can(Permission::MANAGE_EQUIPMENT)&&!c.can(Permission::REVIEW_BOOKINGS),"Factory Method: customer permissions");
    check(o.can(Permission::MANAGE_EQUIPMENT)&&o.can(Permission::REVIEW_BOOKINGS)&&!o.can(Permission::VIEW_AUDIT_LOG),"Factory Method: owner permissions");
    check(throws<std::invalid_argument>([&]{customers.create("fm-customer");}),"Factory Method: duplicate registration is rejected");
    check(throws<std::invalid_argument>([&]{owners.create("fm-customer");}),"Factory Method: identifier cannot change role");
    check(throws<std::invalid_argument>([&]{customers.create("");}),"Factory Method: empty identifier rejected");
}

static void proxyTests(){
    ActivityPublisher events;AuditSubscriber audit;NotificationSubscriber notifications;
    events.attach(audit);events.attach(notifications);
    BookingService bookings(events,[]{ return parsePickup("2026-12-20 09:00"); });EquipmentInventory inv;
    AccountAccess access;
    BillingRecords billing;
    RentalFulfillment fulfillment(inv, bookings, access, billing, events);
    BookingChanges changes(bookings, fulfillment, billing, events);
    RentalSettlement settlement(bookings, fulfillment, billing, events);
    BusinessSubscriptions businesses(inv, billing, events);
    EquipmentCatalog catalog(inv, businesses, fulfillment, bookings, events);
    CustomerOrders orders(access, inv, businesses, catalog, fulfillment, settlement, bookings);
    RentalApplicationService real(inv, fulfillment, changes, settlement, catalog, orders);
    ProtectedRentalOperations ops(real,inv,bookings,events);
    RentalOperations& operations=ops; // client sees only the shared interface

    CustomerAccountCreator customers;BusinessOwnerAccountCreator owners;
    const Account& ownerA=owners.create("proxy-owner-a");
    const Account& ownerB=owners.create("proxy-owner-b");
    const Account& customer=customers.create("proxy-customer");

    EquipmentListing camera{};camera.name="Camera";camera.stock=2;applyPricing(camera,{20000,100000,50000,false});
    businesses.submitApplication(ownerA, "Camera shop", "Dhaka");
    check(throws<std::invalid_argument>([&]{operations.addEquipment(ownerA,camera);}),
        "Pending business cannot add equipment");
    const auto& admin = PlatformAdministratorAccountCreator{}.create("proxy-admin");
    businesses.decideApplication(admin, ownerA.id(), Admission::APPROVED, "");
    int listing=operations.addEquipment(ownerA,camera);
    check(inv.get(listing).owner=="proxy-owner-a","Proxy: owner set from the signed-in account");
    check(throws<AccessDenied>([&]{operations.addEquipment(customer,camera);}),"Proxy: customer cannot add equipment");
    check(inv.all().size()==1,"Proxy: denied call never reaches the real service");

    check(throws<AccessDenied>([&]{operations.updatePricing(ownerB,listing,{1,1,1,true});}),"Proxy: other owner cannot change pricing");
    check(throws<AccessDenied>([&]{operations.updateCatalog(ownerB,listing,{0,EquipmentCategory::CAMERA,"Camera"});}),
        "Proxy: other owner cannot change listing metadata");
    check(throws<AccessDenied>([&]{operations.addStock(ownerB,listing,1);}),"Proxy: other owner cannot add stock");
    check(throws<AccessDenied>([&]{operations.changeUnitAvailability(ownerB,listing,1,false,"Missing");}),
        "Proxy: other owner cannot mark units unavailable");
    check(throws<AccessDenied>([&]{operations.recordOffline(ownerB,listing,{});}),"Proxy: other owner cannot record offline rentals");
    check(inv.get(listing).hourly==20000,"Proxy: pricing unchanged after denial");
    check(audit.records.back().action==Action::ACCESS_DENIED&&audit.records.back().actor=="proxy-owner-b","Proxy: denial recorded in audit log");
    std::size_t noticesBefore=notifications.records.size();

    operations.updatePricing(ownerA,listing,{30000,120000,50000,false});
    check(inv.get(listing).hourly==30000,"Proxy: owner can change own pricing");
    check(throws<AccessDenied>([&]{operations.configureService(ownerB,listing,{"Tripod",5000});}),"Proxy: other owner cannot add services");
    operations.configureService(ownerA,listing,{"Tripod",5000});
    operations.configureService(ownerA,listing,{"Tripod",7000});
    check(inv.get(listing).services.size()==1&&inv.get(listing).services[0].price==7000,"Proxy: service added then repriced");

    RentalQuoteService quotes;HourlyBilling hourly;
    auto q=quotes.calculate(RentalWindow{2,1,hourly,parsePickup("2026-12-20 10:00")},30000,120000,50000,{});
    int booking=bookings.place(customer.id(),ownerA.id(),"Camera",q,false,listing,1).id;
    check(throws<AccessDenied>([&]{operations.reviewBooking(ownerB,booking,true);}),"Proxy: other owner cannot review booking");
    check(bookings.get(booking).status==BookingStatus::PENDING_APPROVAL,"Proxy: booking unchanged after denial");
    check(throws<AccessDenied>([&]{operations.reviewExtension(ownerB,booking,true);}),"Proxy: other owner cannot approve an extension");
    check(throws<AccessDenied>([&]{operations.recordSettlement(ownerB,booking,"ref");}),"Proxy: other owner cannot settle a return");
    check(throws<AccessDenied>([&]{operations.recordRefund(ownerB,booking,"ref");}),"Proxy: other owner cannot record a refund");
    check(throws<AccessDenied>([&]{operations.handOver(ownerB,booking,"ref","Checked");}),"Proxy: other owner cannot hand over equipment");
    check(throws<AccessDenied>([&]{operations.recordReturn(customer,booking,"Checked");}),"Proxy: customer cannot record return");
    check(throws<AccessDenied>([&]{operations.inspect(ownerB,booking,1,true,"Checked");}),"Proxy: other owner cannot inspect equipment");
    check(throws<AccessDenied>([&]{operations.viewPassport(ownerB,listing,1);}),"Proxy: passport belongs to the supplying owner");
    check(throws<AccessDenied>([&]{operations.reviewBooking(customer,booking,true);}),"Proxy: customer cannot review booking");

    BusinessOwnerAccount forged("proxy-owner-a"); // same identifier, but not issued by a factory
    check(throws<AccessDenied>([&]{operations.reviewBooking(forged,booking,true);}),"Proxy: unregistered account rejected");

    check(notifications.records.size()==noticesBefore+1,"Proxy: denials do not create notifications");
    operations.reviewBooking(ownerA,booking,true);
    check(bookings.get(booking).status==BookingStatus::CONFIRMED,"Proxy: owner can approve own booking");
    check(audit.records.back().action==Action::BOOKING_APPROVED&&audit.records.back().actor=="proxy-owner-a","Proxy: approval audited with actor");
    check(throws<std::invalid_argument>([&]{operations.reviewBooking(ownerA,999,true);}),"Proxy: unknown booking reported as not found");
}

int main(){
    singletonTests();
    factoryMethodTests();
    proxyTests();
    if(failures){std::cerr<<failures<<" check(s) failed\n";return 1;}
    std::cout<<"All Factory Method, Singleton and Proxy tests passed\n";
}
