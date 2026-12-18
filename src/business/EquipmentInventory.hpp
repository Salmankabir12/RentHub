#pragma once
#include "BookingService.hpp"
#include <algorithm>
enum class EquipmentCategory { UNCATEGORIZED, CAMERA, PROJECTOR, AUDIO_VIDEO, SPORTS, BICYCLE, COMPUTER_ACCESSORIES };

struct CatalogDetails {
    int branch = 0;
    EquipmentCategory category = EquipmentCategory::UNCATEGORIZED;
    std::string description;
};

struct EquipmentListing {
    int id;
    std::string owner, name;
    int stock;
    // Strategy selects between these two rental rates. The deposit has its own calculation.
    Money hourly, daily, deposit;
    bool instant;
    // Decorator inputs. These options affect a quote only when the customer selects them.
    std::vector<OptionalService> services;
    CatalogDetails catalog{};
};
struct ListingPricing {Money hourly,daily,deposit;bool instant;};
inline void applyPricing(EquipmentListing& e,const ListingPricing& p){if(p.hourly<0||p.daily<0||p.deposit<0)throw std::invalid_argument("Invalid price");e.hourly=p.hourly;e.daily=p.daily;e.deposit=p.deposit;e.instant=p.instant;}
// Ownership is not checked here; owner operations reach this class through ProtectedRentalOperations.
class EquipmentInventory {
 std::map<int,EquipmentListing> listings; int next=1;
 EquipmentListing& find(int id){auto it=listings.find(id);if(it==listings.end())throw std::invalid_argument("Listing not found");return it->second;}
public:
 const auto& all() const{return listings;}
 const EquipmentListing& get(int id) const{auto it=listings.find(id);if(it==listings.end())throw std::invalid_argument("Listing not found");return it->second;}
 int add(EquipmentListing e){if(e.owner.empty()||e.name.empty()||e.stock<1)throw std::invalid_argument("Required listing details missing");e.id=next++;int id=e.id;listings.emplace(id,std::move(e));return id;}
 int addStock(int id, int count) {
  auto& listing = find(id);
  if (count < 1 || count > 1000 - listing.stock)
   throw std::invalid_argument("Stock must stay within 1 to 1000 units per listing");
  const auto oldStock = listing.stock;
  listing.stock += count;
  return oldStock + 1;
 }
 void updateCatalog(int id, CatalogDetails details){find(id).catalog=std::move(details);}
 void updatePricing(int id,const ListingPricing& p){applyPricing(find(id),p);}
 // The proxy checks the owner before this method adds a service or replaces its price by name.
 void configureService(int id,const OptionalService& s){if(s.name.empty()||s.price<0)throw std::invalid_argument("Invalid service");auto& e=find(id);auto it=std::find_if(e.services.begin(),e.services.end(),[&](auto& x){return x.name==s.name;});if(it==e.services.end())e.services.push_back(s);else it->price=s.price;}
 void restore(EquipmentListing listing) {
  if (listing.id < 1 || !listings.emplace(listing.id, listing).second)
   throw std::invalid_argument("Invalid saved listing");
  next = std::max(next, listing.id + 1);
 }
};
