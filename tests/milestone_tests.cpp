#include "access/AccountCreator.hpp"
#include "billing/BillingDocuments.hpp"
#include "business/EquipmentInventory.hpp"
#include "business/BusinessSubscriptions.hpp"
#include "business/BookingChanges.hpp"
#include "business/RentalSettlement.hpp"
#include "access/PlatformModeration.hpp"
#include "business/DailyAvailabilityCheck.hpp"
#include <iostream>
#include <type_traits>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename Action>
void rejects(Action action, const char* message) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

void deadlineAndBilling() {
    static_assert(!std::is_default_constructible_v<RentalTimePolicy>);
    static_assert(!std::is_copy_constructible_v<RentalTimePolicy>);
    const auto& policy = RentalTimePolicy::instance();
    require(&policy == &RentalTimePolicy::instance(), "Expected one rental time policy");
    const DailyBilling daily;
    require(daily.hours(2) == 48, "Daily billing must use fixed 24-hour periods");

    ActivityPublisher events;
    AuditSubscriber audit;
    NotificationSubscriber notifications;
    events.attach(audit);
    events.attach(notifications);
    auto now = parsePickup("2027-01-01 12:00");
    BookingService bookings(events, [&] { return now; });
    EquipmentInventory inventory;
    EquipmentListing listing{0, "owner", "Camera", 1, 20000, 120000, 50000, false, {}};
    const auto listingId = inventory.add(listing);
    const auto pickup = now + std::chrono::hours{1};
    const Quote quote = RentalQuoteService{}.calculate({1, 1, daily, pickup}, listing.hourly, listing.daily, listing.deposit, {});
    AccountAccess access;
    BillingRecords billing;
    RentalFulfillment fulfillment(inventory, bookings, access, billing, events);
    const auto pending = bookings.place("renter", "owner", "Camera", quote, false, listingId, 1, {1}).id;
    require(fulfillment.available(listingId, pickup, quote.ends) == 0, "Pending booking should hold stock");
    now = pickup;
    require(fulfillment.available(listingId, pickup, quote.ends) == 1, "Expired hold should release stock at pickup");
    rejects([&] { bookings.review(pending, "owner", true); }, "Expired booking was approved");
    require(bookings.get(pending).status == BookingStatus::EXPIRED, "Expiry should be recorded");
    require(audit.records.size() == 2 && audit.records.back().action == Action::BOOKING_EXPIRED,
        "Expiry should publish one audit event");
    require(notifications.records.size() == 3, "Expiry should notify the customer and business once");
    bookings.expirePending();
    require(audit.records.size() == 2, "Repeated checks must not duplicate the expiry event");
    rejects([&] { bookings.place("renter", "owner", "Camera", quote, true, listingId); },
        "Booking should reject a pickup at the current time");

    now -= std::chrono::hours{1};
    const auto& confirmed = bookings.place("renter", "owner", "Camera", quote, true, listingId, 1, {1});
    now = pickup;
    bookings.expirePending();
    require(confirmed.status == BookingStatus::CONFIRMED, "Confirmed bookings must retain their status");
    require(fulfillment.available(listingId, pickup, quote.ends) == 0, "Confirmed booking should still hold stock");

    CustomerAccount renter("renter");
    CustomerAccount otherRenter("other-renter");
    BusinessOwnerAccount owner("owner");
    PlatformAdministratorAccount admin("admin");
    std::ostringstream output;
    rejects([&] { billing.printReceipt(renter, confirmed, output); }, "Receipt should require a recorded payment");
    billing.recordRental(owner, confirmed, "RENT-1");
    rejects([&] { billing.recordRental(owner, confirmed, "RENT-1"); }, "Duplicate payment should be blocked");
    rejects([&] { billing.printReceipt(otherRenter, confirmed, output); }, "Receipt should be private to the parties");
    billing.printReceipt(renter, confirmed, output);
    require(output.str().find("Rental payment receipt RR-") != std::string::npos
        && output.str().find("Amount received: BDT 1700.00") != std::string::npos,
        "Rental receipt should show the amount credited");
    rejects([&] { billing.recordSubscription(owner, owner, {"SUB-1", 50000}); },
        "Only administrators should record a verified subscription payment");
    const auto invoice = billing.recordSubscription(admin, owner, {"SUB-1", 50000});
    billing.printInvoice(owner, invoice, output);
    require(output.str().find("Subscription invoice SI-1") != std::string::npos
        && output.str().find("Verified amount: BDT 500.00") != std::string::npos,
        "Subscription invoice should show the verified payment");
}

void subscriptions() {
    const auto& owner = BusinessOwnerAccountCreator{}.create("plans-owner");
    const auto& admin = PlatformAdministratorAccountCreator{}.create("plans-admin");
    const auto now = parsePickup("2027-01-31 12:00");
    ActivityPublisher events;
    AuditSubscriber audit;
    NotificationSubscriber notifications;
    events.attach(audit);
    events.attach(notifications);
    EquipmentInventory inventory;
    BillingRecords billing;
    BusinessSubscriptions businesses(inventory, billing, events);

    businesses.submitApplication(owner, "Rentals", "Dhaka");
    require(!businesses.activeTerm(owner.id(), now), "Pending businesses must be private");
    rejects([&] { businesses.submitPayment(owner, 1, PaymentMethod::BKASH, {"TRX1", 50000}, now); },
        "Owners should need business approval before submitting payment");
    rejects([&] { businesses.decideApplication(owner, owner.id(), Admission::APPROVED, ""); },
        "An owner should not approve a business");
    businesses.decideApplication(admin, owner.id(), Admission::CORRECTION, "Verify the address");
    businesses.submitApplication(owner, "Rentals", "Uttara, Dhaka");
    businesses.decideApplication(admin, owner.id(), Admission::APPROVED, "");
    require(businesses.visible(owner.id()), "Approval must immediately publish the storefront");
    require(BusinessSubscriptions::monthlyFee == 100000, "All businesses pay BDT 1,000 per month");
    // Historical subscription records are independent of the current storefront approval.
    require(!businesses.activeTerm(owner.id(), now), "Approval must not invent a payment");
    rejects([&] { businesses.submitPayment(owner, 1, PaymentMethod::BKASH, {"TRX1", 49999}, now); },
        "Incorrect fee accepted");

    const auto rejected = businesses.submitPayment(owner, 1, PaymentMethod::BKASH, {"TRX1", 50000}, now);
    businesses.reviewPayment(admin, rejected, false, "Reference unconfirmed", now);
    require(!businesses.activeTerm(owner.id(), now) && billing.subscriptionPayments().empty(),
        "Rejected payments must not activate or issue an invoice");
    const auto first = businesses.submitPayment(owner, 1, PaymentMethod::BKASH, {"TRX1", 50000}, now);
    businesses.updatePlan(admin, 1, 60000, 1, false);
    require(!businesses.activeTerm(owner.id(), now), "Pending payment must not activate the business");
    require(businesses.reviewPayment(admin, first, true, "", now) == 1, "First verified payment must issue an invoice");
    const auto* active = businesses.activeTerm(owner.id(), now);
    const auto expiry = parsePickup("2027-02-28 12:00");
    require(active && active->ends == expiry && active->plan.fee == 50000 && active->plan.listingLimit == 10,
        "Calendar-month expiry or plan terms changed retroactively");
    rejects([&] { businesses.reviewPayment(admin, first, true, "", now); }, "Double verification accepted");
    rejects([&] { businesses.submitPayment(owner, 1, PaymentMethod::BANK_TRANSFER, {" trx1 ", 60000}, now); },
        "A verified reference must not be reused");

    const auto renewal = businesses.submitPayment(owner, 1, PaymentMethod::BANK_TRANSFER, {"TRX2", 60000}, now);
    require(businesses.reviewPayment(admin, renewal, true, "", now) == 2, "Renewal must issue a new invoice");
    require(businesses.activeTerm(owner.id(), now)->invoice == 1, "Early renewal must preserve the current term");
    const auto* renewed = businesses.activeTerm(owner.id(), expiry);
    require(renewed && renewed->invoice == 2 && renewed->starts == expiry && renewed->plan.listingLimit == 1,
        "Renewal must start where the previous term ends");
    inventory.add({0, owner.id(), "Camera", 1, 100, 100, 0, false, {}});
    rejects([&] { businesses.requireListingCapacity(owner, expiry); }, "Listing limit was not enforced");
    require(!businesses.activeTerm(owner.id(), renewed->ends) && businesses.visible(owner.id()),
        "An expired historical term must not hide an approved business");
    require(audit.records.back().action == Action::SUBSCRIPTION_VERIFIED
        && notifications.records.back().recipient == owner.id(), "Subscription verification must be audited and announced");

    AccountAccess access;
    PlatformModeration moderation(access, businesses, events);
    const auto& renter = CustomerAccountCreator{}.create("plans-customer");
    rejects([&] { moderation.change(owner, renter.id(), true, "Restricted"); }, "Owner can moderate customers");
    rejects([&] { moderation.change(admin, admin.id(), true, "Restricted"); }, "Admin may restrict its own account");
    moderation.change(admin, owner.id(), true, "Storefront review");
    require(!businesses.activeTerm(owner.id(), now) && businesses.paidTerm(owner.id(), now)->invoice == 1,
        "Pausing a storefront should preserve its paid term and remove marketplace access");
    moderation.change(admin, owner.id(), false, "Storefront cleared");
    require(businesses.activeTerm(owner.id(), now)->invoice == 1, "Paid term was lost when storefront resumed");
    moderation.change(admin, renter.id(), true, "Customer review");
    rejects([&] { access.requireNewBooking(renter.id()); }, "Restricted customer can place a new booking");
    moderation.change(admin, renter.id(), false, "Customer cleared");
    access.requireNewBooking(renter.id());
    require(audit.records.back().actor == admin.id() &&
        notifications.records.back().recipient == renter.id(), "Moderation should audit the administrator and notify the affected account");

}


void physicalFulfillment() {
    using namespace std::chrono;
    auto now = parsePickup("2027-01-01 09:00");
    const auto& owner = BusinessOwnerAccountCreator{}.create("units-owner");
    AccountAccess access;
    const auto& renter = access.registerAccount(Role::CUSTOMER, "units-renter", "demo password only",
        {"Demo Renter", "01300123456", "Demo address", "REF-FIXTURE"});
    ActivityPublisher events;
    AuditSubscriber audit;
    NotificationSubscriber notifications;
    events.attach(audit);
    events.attach(notifications);
    BookingService bookings(events, [&] { return now; });
    EquipmentInventory inventory;
    BillingRecords billing;
    RentalFulfillment fulfillment(inventory, bookings, access, billing, events);
    const auto listing = inventory.add({0, owner.id(), "Cameras", 2, 20000, 120000, 50000, true, {}});
    const HourlyBilling hourly;
    const auto pickup = now + hours{1};
    const auto quote = RentalQuoteService{}.calculate({1, 2, hourly, pickup}, 20000, 120000, 50000, {});
    const auto nextQuote = RentalQuoteService{}.calculate({1, 2, hourly, quote.ends}, 20000, 120000, 50000, {});
    const auto id = fulfillment.reserve(renter, listing, 2, quote).id;
    require(bookings.get(id).units == std::vector<int>{1, 2}, "Two different physical units should be assigned");
    rejects([&] { fulfillment.reserve(renter, listing, 2, quote); }, "Overlapping units were booked twice");
    rejects([&] { fulfillment.handOver(owner, id, "REF-FIXTURE", "Checked", now); }, "Handover before pickup accepted");
    const auto request = bookings.place(renter.id(), owner.id(), "Cameras", nextQuote, false, listing, 2, {1, 2}).id;
    now = pickup;
    rejects([&] { fulfillment.handOver(owner, id, "WRONG", "Checked", now); }, "Incorrect identification accepted");
    rejects([&] { fulfillment.handOver(owner, id, "REF-FIXTURE", "Checked", now); }, "Unpaid equipment handed over");
    billing.recordRental(owner, bookings.get(id), "RENT-FIXTURE");
    fulfillment.handOver(owner, id, "REF-FIXTURE", "Working cameras and batteries checked", now);
    require(bookings.get(id).status == BookingStatus::CHECKED_OUT, "Handover did not update the booking");
    rejects([&] { fulfillment.review(owner, request, true); }, "Approval must reject units still checked out");
    now = quote.ends + hours{1};
    require(fulfillment.available(listing, now, now + hours{1}) == 0, "Overdue units should remain blocked");
    fulfillment.recordReturn(owner, id, "Both units and batteries received", now);
    require(fulfillment.available(listing, now, now + hours{1}) == 0, "Uninspected units should remain blocked");
    require(fulfillment.passport(listing, 1).back().time == now, "Actual return time not recorded");
    fulfillment.inspect(owner, id, 1, true, "Working correctly", now);
    require(fulfillment.available(listing, now, now + hours{1}) == 1, "Passing unit should become available");
    rejects([&] { fulfillment.inspect(owner, id, 1, false, "Repeat", now); }, "Duplicate inspection accepted");
    fulfillment.inspect(owner, id, 2, false, "Damaged lens", now);
    require(fulfillment.available(listing, now, now + hours{1}) == 1 &&
        bookings.get(id).status == BookingStatus::COMPLETED, "Damaged unit should remain blocked after completion");
    fulfillment.completeService(owner, listing, 2, "Replaced lens and tested", now);
    require(fulfillment.available(listing, now, now + hours{1}) == 2, "Repaired unit should become available");
    require(fulfillment.passport(listing, 2).size() == 4, "Passport should preserve handover, return, inspection and repair");
    require(audit.records.back().action == Action::UNIT_REPAIRED &&
        notifications.records.back().recipient == renter.id(), "Fulfillment events did not reach subscribers");
}


void bookingChanges() {
    using namespace std::chrono;
    auto now = parsePickup("2027-01-01 09:00");
    const auto& owner = BusinessOwnerAccountCreator{}.create("changes-owner");
    AccountAccess access;
    const auto& renter = access.registerAccount(Role::CUSTOMER, "changes-renter", "demo password only",
        {"Demo Renter", "01300123456", "Demo address", "REF-FIXTURE"});
    const CustomerAccount other("changes-other-renter");
    ActivityPublisher events;
    AuditSubscriber audit;
    NotificationSubscriber notifications;
    events.attach(audit);
    events.attach(notifications);
    BookingService bookings(events, [&] { return now; });
    EquipmentInventory inventory;
    BillingRecords billing;
    RentalFulfillment fulfillment(inventory, bookings, access, billing, events);
    BookingChanges changes(bookings, fulfillment, billing, events);
    const auto listing = inventory.add({0, owner.id(), "Camera", 1, 20000, 120000, 50000, true, {}});
    const DailyBilling daily;
    const auto pickup = now + hours{1};
    const auto quote = RentalQuoteService{}.calculate({1, 1, daily, pickup}, 20000, 120000, 50000,
        {{"Tripod", 10000}});
    const int id = fulfillment.reserve(renter, listing, 1, quote).id;
    rejects([&] { changes.cancel(other, id, now); }, "A customer must not cancel someone else's booking");
    billing.recordRental(owner, bookings.get(id), "PAY-1");
    inventory.updatePricing(listing, {25000, 200000, 60000, true});
    const auto extra = changes.quoteExtension(renter, id, 1, now);
    require(extra.ends == quote.ends + hours{24} && extra.rental == 120000 && extra.deposit == 0,
        "Extensions must use the accepted daily rate without charging a deposit or extras again");
    changes.requestExtension(renter, id, 1, now);
    require(bookings.get(id).quote.ends == quote.ends, "A pending extension cannot extend the booking");
    const int competing = fulfillment.reserve(renter, listing, 1, extra).id;
    rejects([&] { changes.reviewExtension(owner, id, true, now); }, "Approval must recheck stock");
    changes.cancel(renter, competing, now);
    changes.reviewExtension(owner, id, true, now);
    require(bookings.get(id).quote.ends == extra.ends && billing.outstanding(bookings.get(id)) == 120000,
        "Approved extension should update the return time and leave only the extra amount outstanding");
    billing.recordRental(owner, bookings.get(id), "PAY-2");
    require(billing.paid(id) == quote.total() + extra.rental, "Payments must preserve the original and extension amounts");

    now = pickup;
    fulfillment.handOver(owner, id, "REF-FIXTURE", "Checked", now);
    rejects([&] { changes.cancel(renter, id, now); }, "Checked-out rental should not be cancellable");
    changes.requestExtension(renter, id, 1, now);
    changes.reviewExtension(owner, id, true, now);
    require(bookings.get(id).quote.ends == extra.ends + hours{24}, "Owner should be able to extend checked-out units");
    fulfillment.recordReturn(owner, id, "Received", now);
    fulfillment.inspect(owner, id, 1, true, "Checked", now);

    const auto laterQuote = RentalQuoteService{}.calculate({1, 1, daily, pickup + hours{24 * 5}}, 20000, 120000, 50000, {});
    const int cancelled = fulfillment.reserve(renter, listing, 1, laterQuote).id;
    billing.recordRental(owner, bookings.get(cancelled), "PAY-3");
    changes.cancel(renter, cancelled, now);
    require(fulfillment.available(listing, laterQuote.pickup, laterQuote.ends) == 1, "Cancellation must release the unit");
    require(billing.refundDue(bookings.get(cancelled)) == laterQuote.total(), "Paid cancellation needs a full refund");
    changes.recordRefund(owner, cancelled, "REFUND-3");
    require(billing.refundDue(bookings.get(cancelled)) == 0, "The refund must settle the recorded amount");
    rejects([&] { changes.recordRefund(owner, cancelled, "REFUND-DUPLICATE"); }, "Duplicate refund accepted");
    require(audit.records.back().action == Action::RENTAL_REFUND_RECORDED &&
        notifications.records.back().recipient == renter.id(), "Refund event should notify the customer and audit the actor");
}


void returnSettlement() {
    using namespace std::chrono;
    auto now = parsePickup("2027-01-01 09:00");
    const auto& owner = BusinessOwnerAccountCreator{}.create("settlement-owner");
    const auto& admin = PlatformAdministratorAccountCreator{}.create("settlement-admin");
    AccountAccess access;
    const auto& renter = access.registerAccount(Role::CUSTOMER, "settlement-renter", "demo password only",
        {"Demo Renter", "01300123456", "Demo address", "REF-FIXTURE"});
    const auto& other = BusinessOwnerAccountCreator{}.create("settlement-other");
    ActivityPublisher events;
    AuditSubscriber audit;
    NotificationSubscriber notifications;
    events.attach(audit);
    events.attach(notifications);
    BookingService bookings(events, [&] { return now; });
    EquipmentInventory inventory;
    BillingRecords billing;
    RentalFulfillment fulfillment(inventory, bookings, access, billing, events);
    RentalSettlement settlement(bookings, fulfillment, billing, events);
    const auto listing = inventory.add({0, owner.id(), "Camera", 1, 20000, 120000, 50000, true, {}});
    const HourlyBilling hourly;

    settlement.setRate(owner, 20000);
    auto quote = RentalQuoteService{}.calculate({1, 1, hourly, now + hours{1}}, 20000, 120000, 50000, {});
    quote.lateFeePerHour = settlement.rate(owner.id());
    const int id = fulfillment.reserve(renter, listing, 1, quote).id;
    const auto& booking = bookings.get(id);
    billing.recordRental(owner, booking, "RENT-1");
    settlement.setRate(owner, 80000);
    now = quote.pickup;
    fulfillment.handOver(owner, id, "REF-FIXTURE", "Checked", now);
    now = quote.ends + hours{1} + seconds{1};
    fulfillment.recordReturn(owner, id, "Received", now);
    rejects([&] { settlement.record(owner, id, "DEP-1", now); }, "Settlement before inspection accepted");
    fulfillment.inspect(owner, id, 1, true, "Checked", now);
    require(settlement.amounts(booking).lateFee == 40000 && settlement.amounts(booking).depositReturn == 10000,
        "Late fee must use the accepted rate for each started hour after the due time");
    rejects([&] { settlement.openDispute(other, id, "Question"); }, "Unrelated business can dispute a return");
    settlement.openDispute(renter, id, "Review the pickup records");
    rejects([&] { settlement.record(owner, id, "DEP-1", now); }, "Open dispute did not pause settlement");
    rejects([&] { settlement.resolveDispute(owner, id, 0, "Waive"); }, "Owner can resolve their own dispute");
    rejects([&] { settlement.resolveDispute(admin, id, 50000, "Increase"); }, "Admin can raise the agreed late fee");
    settlement.resolveDispute(admin, id, 10000, "Reduce fee");
    rejects([&] { settlement.record(owner, id, "", now); }, "Deposit refund must have a reference");
    settlement.record(owner, id, "DEP-1", now);
    require(settlement.allSettlements().at(id).amounts.depositReturn == 40000, "Deposit return amount is wrong after dispute");
    rejects([&] { settlement.record(owner, id, "DEP-2", now); }, "Duplicate return settlement accepted");
    require(audit.records.back().action == Action::RETURN_SETTLED && notifications.records.back().recipient == renter.id(),
        "Settlement should be audited and sent to the booking participants");

    auto next = RentalQuoteService{}.calculate({1, 1, hourly, now + hours{1}}, 20000, 120000, 50000, {});
    next.lateFeePerHour = settlement.rate(owner.id());
    const int nextId = fulfillment.reserve(renter, listing, 1, next).id;
    billing.recordRental(owner, bookings.get(nextId), "RENT-2");
    now = next.pickup;
    fulfillment.handOver(owner, nextId, "REF-FIXTURE", "Checked", now);
    now = next.ends + seconds{1};
    fulfillment.recordReturn(owner, nextId, "Received", now);
    fulfillment.inspect(owner, nextId, 1, true, "Checked", now);
    const auto amounts = settlement.amounts(bookings.get(nextId));
    require(amounts.lateFee == 80000 && amounts.depositReturn == 0 && amounts.balanceDue == 30000,
        "Fees beyond the deposit should produce only the difference as due");
    settlement.record(owner, nextId, "LATE-2", now);
}


void offlineRentalsAndStock() {
    using namespace std::chrono;
    auto now = parsePickup("2027-01-01 09:00");
    const auto& owner = BusinessOwnerAccountCreator{}.create("stock-owner");
    const auto& customer = CustomerAccountCreator{}.create("stock-customer");
    ActivityPublisher events;
    AuditSubscriber audit;
    NotificationSubscriber notifications;
    events.attach(audit);
    events.attach(notifications);
    AccountAccess access;
    BookingService bookings(events, [&] { return now; });
    EquipmentInventory inventory;
    BillingRecords billing;
    RentalFulfillment fulfillment(inventory, bookings, access, billing, events);
    const auto listing = inventory.add({0, owner.id(), "Camera", 1, 20000, 120000, 50000, true, {}});
    const auto pickup = now + hours{2};
    const Quote online{20000, 20000, 50000, pickup, pickup + hours{1}};
    const auto onlineId = fulfillment.reserve(customer, listing, 1, online).id;
    const OfflineRentalDraft scheduled{pickup, hours{1}, 1, "EXT-SCHEDULED", ""};
    rejects([&] { fulfillment.recordOffline(owner, listing, scheduled, "Studio", now); },
        "Offline rental overlapped a confirmed online booking");
    fulfillment.changeUnitAvailability(owner, listing, 1, false, "Missing", now);
    require(fulfillment.available(listing, pickup + hours{2}, pickup + hours{3}) == 0,
        "Missing unit appears available");
    const auto first = inventory.addStock(listing, 1);
    fulfillment.recordAddedStock(owner, listing, first, 1, now);
    require(first == 2, "Added stock should keep earlier unit IDs");
    const auto offline = fulfillment.recordOffline(owner, listing, scheduled, "Studio", now);
    require(bookings.get(offline).offline() && bookings.get(offline).customer.empty() &&
        bookings.get(offline).units == std::vector<int>{2}, "Offline booking should reserve a ready unit");
    rejects([&] { fulfillment.reserve(customer, listing, 1, online); }, "Online booking overlapped an offline reservation");
    fulfillment.cancelOffline(owner, offline);
    fulfillment.changeUnitAvailability(owner, listing, 1, true, "Found and checked", now);
    require(fulfillment.available(listing, pickup, pickup + hours{1}) == 1 &&
        bookings.get(onlineId).units == std::vector<int>{1}, "Stock changes must preserve active bookings");

    const auto walkIn = fulfillment.recordOffline(owner, listing,
        {std::nullopt, hours{1}, 1, "EXT-WALK-IN", "Accessories checked"}, "Studio", now);
    require(bookings.get(walkIn).status == BookingStatus::CHECKED_OUT, "Walk-in pickup was not recorded");
    rejects([&] { fulfillment.cancelOffline(owner, walkIn); }, "Checked-out offline booking should require a return");
    fulfillment.recordReturn(owner, walkIn, "Returned", now);
    require(fulfillment.available(listing, pickup, pickup + hours{1}) == 1, "Returned unit was released before inspection");
    fulfillment.inspect(owner, walkIn, bookings.get(walkIn).units.front(), true, "No damage", now);
    require(fulfillment.available(listing, pickup + hours{2}, pickup + hours{3}) == 2,
        "Inspected offline return should release the unit");
    require(notifications.records.size() == 2 && audit.records.back().action == Action::UNIT_INSPECTED,
        "Offline events should be audited without sending platform customer notifications");
}


void orderAllocation() {
    using namespace std::chrono;
    const auto pickup = parsePickup("2027-01-03 12:00");
    ActivityPublisher events;
    AccountAccess access;
    EquipmentInventory inventory;
    BillingRecords billing;
    BookingService bookings(events, [&] { return pickup - hours{3}; });
    RentalFulfillment fulfillment(inventory, bookings, access, billing, events);
    const auto listing = inventory.add({0, "order-owner", "Camera", 2, 20000, 120000, 50000, true, {}});
    const Quote quote{20000, 20000, 50000, pickup, pickup + hours{1}};
    std::vector<Booking> staged;
    for (int i = 0; i < 2; ++i) {
        auto units = fulfillment.planOrderUnits(listing, 1, quote, staged);
        staged.push_back({0, "order-renter", "order-owner", "Camera", quote, BookingStatus::CONFIRMED,
            listing, 1, std::move(units), "", ""});
    }
    require(staged[0].units == std::vector<int>{1} && staged[1].units == std::vector<int>{2},
        "Cart lines must reserve distinct units for an overlapping period");
    rejects([&] { fulfillment.planOrderUnits(listing, 1, quote, staged); }, "Cart exceeded the stock quantity");
    require(bookings.all().empty(), "Cart preflight should not create bookings");
    require(bookings.placeOrder(std::move(staged)).size() == 2, "All staged lines should become bookings");
    require(fulfillment.available(listing, quote.pickup, quote.ends) == 0, "Placed order should hold its units");
}


void dailyAvailability() {
    using namespace std::chrono;
    auto now = parsePickup("2027-01-01 12:00");
    const auto& owner = BusinessOwnerAccountCreator{}.create("daily-owner");
    ActivityPublisher events;
    AuditSubscriber audit;
    events.attach(audit);
    AccountAccess access;
    EquipmentInventory inventory;
    BillingRecords billing;
    BookingService bookings(events, [&] { return now; });
    RentalFulfillment fulfillment(inventory, bookings, access, billing, events);
    DailyAvailabilityCheck daily(bookings, fulfillment, events);

    const auto listing = inventory.add({0, owner.id(), "Camera", 1, 20000, 120000, 0, false, {}});
    const auto early = now + hours{1};
    const auto pending = bookings.place("daily-renter", owner.id(), "Camera",
        Quote{20000, 20000, 0, early, early + hours{1}}, false, listing, 1, {1}).id;
    const auto later = now + days{3};
    const auto confirmed = bookings.place("daily-renter", owner.id(), "Camera",
        Quote{20000, 20000, 0, later, later + hours{1}}, true, listing, 1, {1}).id;
    fulfillment.changeUnitAvailability(owner, listing, 1, false, "Missing", now);

    now += hours{2};
    daily.runIfDue(now);
    require(bookings.get(pending).status == BookingStatus::EXPIRED, "Daily check should release expired requests");
    require(bookings.get(confirmed).status == BookingStatus::CONFIRMED, "A flagged reservation must stay intact");
    require(daily.lastCheck()->expiredHolds == 1 && daily.lastCheck()->reservations == 1 && daily.lastCheck()->flagged == 1,
        "Daily check counts are incorrect");
    require(daily.review(now, owner.id()).issues.front().unavailableUnits == std::vector<int>{1},
        "Assigned missing unit should be flagged for the supplying owner");
    require(daily.review(now, "daily-other-owner").issues.empty(), "Other owners should see only their own reservations");

    const auto auditCount = audit.records.size();
    daily.runIfDue(now + hours{1});
    require(audit.records.size() == auditCount, "Daily check should be recorded only once each Bangladesh day");
    fulfillment.changeUnitAvailability(owner, listing, 1, true, "Located and checked", now);
    require(daily.review(now, owner.id()).issues.empty(), "Live review should reflect restored stock immediately");

    now += days{1};
    daily.runIfDue(now);
    require(daily.lastCheck()->at == now && daily.lastCheck()->flagged == 0 &&
        audit.records.back().action == Action::DAILY_AVAILABILITY_CHECKED, "Next Bangladesh day should trigger a fresh check");
}

}

int main() {
    try {
        deadlineAndBilling();
        subscriptions();
        physicalFulfillment();
        bookingChanges();
        returnSettlement();
        offlineRentalsAndStock();
        orderAllocation();
        dailyAvailability();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
