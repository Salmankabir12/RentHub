#pragma once
#include "RentalOperations.hpp"
#include "../business/RentalFulfillment.hpp"
#include "AccountRegistry.hpp"
#include "../activity/ActivityPublisher.hpp"
#include <stdexcept>
#include <string>

// A refusal stops the operation and gives the caller a specific error type to handle.
class AccessDenied final: public std::runtime_error {
public:
    explicit AccessDenied(const std::string& reason):std::runtime_error("Access denied: "+reason){}
};

// Protection proxy: checks identity, role and ownership, then delegates to the real service.
// Refused attempts are published as ACCESS_DENIED events, so the audit log records them.
class ProtectedRentalOperations final: public RentalOperations {
    // target refers to the real service. The proxy reads inventory and bookings to establish
    // ownership from stored records before passing any change to that service.
    RentalOperations& target;
    const EquipmentInventory& inventory;
    const BookingService& bookings;
    ActivityPublisher& events;

    // Observer works with Proxy here. Publish the refusal for the audit log, then throw so
    // execution cannot reach the protected operation. A zero booking ID covers non-booking actions.
    [[noreturn]] void deny(const Account& actor,int booking,const std::string& owner,const std::string& reason){
        ActivityEvent e{booking,Action::ACCESS_DENIED,"",owner,actor.id()};
        e.detail=reason;
        events.publishEvent(e);
        throw AccessDenied(reason);
    }

    // Singleton supplies the exact registered object. Then the account's can() checks its role.
    void requirePermission(const Account& actor,Permission permission,int booking=0){
        if(!AccountRegistry::instance().isRegistered(actor)) deny(actor,booking,"","unregistered account");
        if(!actor.can(permission)) deny(actor,booking,"",roleName(actor.role())+" accounts cannot perform this operation");
    }

    // Check the listing's stored owner as well as the caller's equipment permission.
    // Two business owners have identical permissions but different inventories.
    void requireListingOwner(const Account& actor,int listing){
        requirePermission(actor,Permission::MANAGE_EQUIPMENT);
        const auto& e=inventory.get(listing);
        if(e.owner!=actor.id()) deny(actor,0,e.owner,"listing "+std::to_string(listing)+" belongs to another business");
    }

    // Look up the supplier on the booking itself. A customer or another supplier cannot review it.
    void requireBookingOwner(const Account& actor, int booking) {
        requirePermission(actor, Permission::REVIEW_BOOKINGS, booking);
        const auto& record = bookings.get(booking);
        if (record.owner != actor.id())
            deny(actor, booking, record.owner, "booking " + std::to_string(booking) + " belongs to another business");
    }

public:
    // The caller supplies all four objects by reference. They must remain alive while the proxy is used.
    ProtectedRentalOperations(RentalOperations& real,const EquipmentInventory& i,const BookingService& b,ActivityPublisher& p)
        :target(real),inventory(i),bookings(b),events(p){}

    // A new listing has no existing owner to look up. Check the role here, then let the catalog
    // check business approval and storefront status before adding equipment.
    int addEquipment(const Account& actor,EquipmentListing listing) override {
        requirePermission(actor,Permission::MANAGE_EQUIPMENT);
        return target.addEquipment(actor,std::move(listing));
    }

    // Limit edits of listing details to the business that owns the listing.
    void updateCatalog(const Account& actor, int listing, CatalogDetails details) override {
        requireListingOwner(actor, listing);
        target.updateCatalog(actor, listing, std::move(details));
    }
    // Prevent a different business from changing the rates used by the billing strategy.
    void updatePricing(const Account& actor,int listing,const ListingPricing& pricing) override {
        requireListingOwner(actor,listing);
        target.updatePricing(actor,listing,pricing);
    }

    // Only the listing owner can set up an extra that customers can add to a quote.
    void configureService(const Account& actor,int listing,const OptionalService& service) override {
        requireListingOwner(actor,listing);
        target.configureService(actor,listing,service);
    }

    // Check who owns the equipment before reserving stock for a walk-in rental.
    int recordOffline(const Account& actor, int listing, OfflineRentalDraft draft) override {
        requireListingOwner(actor, listing);
        return target.recordOffline(actor, listing, std::move(draft));
    }
    // After creation, the offline rental has a booking ID, so cancellation checks that record.
    void cancelOffline(const Account& actor, int booking) override {
        requireBookingOwner(actor, booking);
        target.cancelOffline(actor, booking);
    }
    // Only the owner can add physical units to a listing.
    int addStock(const Account& actor, int listing, int count) override {
        requireListingOwner(actor, listing);
        return target.addStock(actor, listing, count);
    }
    // Check the listing before allowing a change to one of its units.
    void changeUnitAvailability(const Account& actor, int listing, int unit, bool makeAvailable,
            const std::string& note) override {
        requireListingOwner(actor, listing);
        target.changeUnitAvailability(actor, listing, unit, makeAvailable, note);
    }
    // The owner decides a customer's rental request. Admin approval of the business is separate.
    void reviewBooking(const Account& actor,int booking,bool approve) override {
        requireBookingOwner(actor, booking);
        target.reviewBooking(actor, booking, approve);
    }

    // Only the supplier can accept or reject a request for more rental time.
    void reviewExtension(const Account& actor, int booking, bool approve) override {
        requireBookingOwner(actor, booking);
        target.reviewExtension(actor, booking, approve);
    }
    // Protect the final settlement reference using the supplier recorded on the booking.
    void recordSettlement(const Account& actor, int booking, const std::string& reference) override {
        requireBookingOwner(actor, booking);
        target.recordSettlement(actor, booking, reference);
    }
    // Check the supplier before recording a cancellation refund.
    void recordRefund(const Account& actor, int booking, const std::string& reference) override {
        requireBookingOwner(actor, booking);
        target.recordRefund(actor, booking, reference);
    }
    // Verify ownership first. The real service then handles identification and pickup checks.
    void handOver(const Account& actor, int booking, const std::string& identification, const std::string& checklist) override {
        requireBookingOwner(actor, booking);
        target.handOver(actor, booking, identification, checklist);
    }
    // A supplier return can cover several related bookings from the same order.
    void recordSupplierReturn(const Account& actor, int booking, const std::string& checklist) override {
        requireBookingOwner(actor, booking);
        target.recordSupplierReturn(actor, booking, checklist);
    }
    // This entry point handles a single booking's return.
    void recordReturn(const Account& actor, int booking, const std::string& checklist) override {
        requireBookingOwner(actor, booking);
        target.recordReturn(actor, booking, checklist);
    }
    // The inspector must own the booking to which the returned unit was assigned.
    void inspect(const Account& actor, int booking, int unit, bool passed, const std::string& note) override {
        requireBookingOwner(actor, booking);
        target.inspect(actor, booking, unit, passed, note);
    }
    // Repairs belong to the equipment listing and can finish after the rental has ended.
    void completeService(const Account& actor, int listing, int unit, const std::string& note) override {
        requireListingOwner(actor, listing);
        target.completeService(actor, listing, unit, note);
    }
    // The passport contains unit history. Only the listing owner may read it through this interface.
    const std::vector<UnitEntry>& viewPassport(const Account& actor, int listing, int unit) override {
        requireListingOwner(actor, listing);
        return target.viewPassport(actor, listing, unit);
    }
};
