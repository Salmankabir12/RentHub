#pragma once
#include "RentalOperations.hpp"
#include "../business/BookingChanges.hpp"
#include "../business/CustomerOrders.hpp"
#include "../business/EquipmentCatalog.hpp"
#include "../business/RentalSettlement.hpp"

// Proxy real subject: performs the operation with no access checks.
// Only ProtectedRentalOperations should hold a reference to it.
class RentalApplicationService final: public RentalOperations {
    EquipmentInventory& inventory;
    RentalFulfillment& fulfillment;
    BookingChanges& changes;
    RentalSettlement& settlement;
    EquipmentCatalog& catalog;
    CustomerOrders& orders;

    // Singleton gives time-sensitive operations a consistent Bangladesh clock.
    RentalTime now() const { return RentalTimePolicy::instance().now(); }
public:
    // Proxy - The real service uses references to the live application state. Each call below
    // routes an authorized action to the domain object that implements its business rules.
    RentalApplicationService(EquipmentInventory& i, RentalFulfillment& f, BookingChanges& c, RentalSettlement& s, EquipmentCatalog& e, CustomerOrders& o)
        : inventory(i), fulfillment(f), changes(c), settlement(s), catalog(e), orders(o) {}

    // The catalog checks approval and sets the listing owner from the signed-in account.
    int addEquipment(const Account& actor,EquipmentListing listing) override {
        return catalog.addListing(actor, std::move(listing));
    }
    // The catalog checks the requested changes against current bookings.
    void updateCatalog(const Account& actor, int listing, CatalogDetails details) override {
        catalog.updateListing(actor, listing, std::move(details), now());
    }
    // Pricing and extras are listing data. The proxy already verified the actor for these two calls.
    void updatePricing(const Account&,int listing,const ListingPricing& pricing) override {inventory.updatePricing(listing,pricing);}
    void configureService(const Account&,int listing,const OptionalService& service) override {inventory.configureService(listing,service);}
    // Use the catalog location when recording a walk-in rental against existing stock.
    int recordOffline(const Account& actor, int listing, OfflineRentalDraft draft) override {
        return fulfillment.recordOffline(actor, listing, std::move(draft), catalog.pickupLocation(inventory.get(listing)), now());
    }
    // Fulfillment checks whether the offline rental can still be cancelled.
    void cancelOffline(const Account& actor, int booking) override {
        fulfillment.cancelOffline(actor, booking);
    }
    // Create the physical units and record their history, starting at the first new unit ID.
    int addStock(const Account& actor, int listing, int count) override {
        const int first = inventory.addStock(listing, count);
        fulfillment.recordAddedStock(actor, listing, first, count, now());
        return first;
    }
    // Fulfillment applies availability rules and records the reason for this unit change.
    void changeUnitAvailability(const Account& actor, int listing, int unit, bool makeAvailable,
            const std::string& note) override {
        fulfillment.changeUnitAvailability(actor, listing, unit, makeAvailable, note, now());
    }
    // CustomerOrders determines whether to review one booking or the supplier's whole group.
    void reviewBooking(const Account& actor,int booking,bool approve) override {orders.review(actor, booking, approve);}
    // An extension uses the original booking terms and the current decision time.
    void reviewExtension(const Account& actor, int booking, bool approve) override {
        changes.reviewExtension(actor, booking, approve, now());
    }
    // Record a return settlement separately from the initial rental payment.
    void recordSettlement(const Account& actor, int booking, const std::string& reference) override {
        settlement.record(actor, booking, reference, now());
    }
    // BookingChanges checks the cancellation and refund balance.
    void recordRefund(const Account& actor, int booking, const std::string& reference) override {
        changes.recordRefund(actor, booking, reference);
    }
    // Orders chooses a single or grouped handover using the supplied identity and checklist.
    void handOver(const Account& actor, int booking, const std::string& identification, const std::string& checklist) override {
        orders.handOver(actor, booking, identification, checklist, now());
    }
    // Follow the order's supplier grouping when several rentals come back together.
    void recordSupplierReturn(const Account& actor, int booking, const std::string& checklist) override {
        orders.recordReturn(actor, booking, checklist, now());
    }
    // A direct return goes to fulfillment for just this booking.
    void recordReturn(const Account& actor, int booking, const std::string& checklist) override {
        fulfillment.recordReturn(actor, booking, checklist, now());
    }
    // Store the inspection result against the actual unit that came back.
    void inspect(const Account& actor, int booking, int unit, bool passed, const std::string& note) override {
        fulfillment.inspect(actor, booking, unit, passed, note, now());
    }
    // Record completion of maintenance for the named physical unit.
    void completeService(const Account& actor, int listing, int unit, const std::string& note) override {
        fulfillment.completeService(actor, listing, unit, note, now());
    }
    // Return a read-only reference to the unit history without copying its entries.
    const std::vector<UnitEntry>& viewPassport(const Account&, int listing, int unit) override {
        return fulfillment.passport(listing, unit);
    }
};
