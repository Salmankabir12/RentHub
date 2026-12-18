#pragma once
#include "Account.hpp"
#include "../business/EquipmentInventory.hpp"

struct UnitEntry;
struct OfflineRentalDraft;

// Proxy subject: business-owner operations. The real service and the protection proxy
// both implement this, so callers cannot tell which one they hold.
class RentalOperations {
public:
    // Proxy - Each pure virtual method (=0) is a promise both implementations must fulfill.
    // The menus pass the signed-in Account as actor. Dynamic dispatch runs the proxy first.
    virtual ~RentalOperations()=default;
    // Listing operations set up equipment, rates and the optional services used by Decorator.
    virtual int addEquipment(const Account& actor,EquipmentListing listing)=0;
    virtual void updateCatalog(const Account& actor, int listing, CatalogDetails details)=0;
    virtual void updatePricing(const Account& actor,int listing,const ListingPricing& pricing)=0;
    virtual void configureService(const Account& actor,int listing,const OptionalService& service)=0;
    // Offline rentals also affect the stock that customers see online.
    virtual int recordOffline(const Account& actor, int listing, OfflineRentalDraft draft)=0;
    virtual void cancelOffline(const Account& actor, int booking)=0;
    virtual int addStock(const Account& actor, int listing, int count)=0;
    virtual void changeUnitAvailability(const Account& actor, int listing, int unit, bool makeAvailable,
        const std::string& note)=0;
    // Booking decisions, extensions and financial records belong to the supplying business.
    virtual void reviewBooking(const Account& actor,int booking,bool approve)=0;
    virtual void reviewExtension(const Account& actor, int booking, bool approve)=0;
    virtual void recordSettlement(const Account& actor, int booking, const std::string& reference)=0;
    virtual void recordRefund(const Account& actor, int booking, const std::string& reference)=0;
    // These operations track physical pickup, return and condition after booking.
    virtual void handOver(const Account& actor, int booking, const std::string& identification, const std::string& checklist)=0;
    virtual void recordSupplierReturn(const Account& actor, int booking, const std::string& checklist)=0;
    virtual void recordReturn(const Account& actor, int booking, const std::string& checklist)=0;
    virtual void inspect(const Account& actor, int booking, int unit, bool passed, const std::string& note)=0;
    virtual void completeService(const Account& actor, int listing, int unit, const std::string& note)=0;
    // Even a read-only unit history must pass the listing ownership check.
    virtual const std::vector<UnitEntry>& viewPassport(const Account& actor, int listing, int unit)=0;
};
