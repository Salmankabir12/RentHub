#pragma once
#include "Observer.hpp"
#include <vector>
#include <stdexcept>
// Two recipients can share one event key. Each gets an independent read flag.
struct Notification {std::uint64_t key; int booking;std::string recipient,text;bool read=false;};
// Observer - This subscriber converts selected events into in-app inbox entries.
class NotificationSubscriber final:public Observer {
public:
 std::vector<Notification> records;
 // Decide who needs a notice. Skipping a message here leaves the audit subscriber unaffected.
 void notifyAccounts(const ActivityEvent& e){
  if(e.action==Action::ACCESS_DENIED||e.action==Action::UNIT_REPAIRED) return; // security events go to the audit log only
  // Send the moderation reason to the affected customer or business account.
  if(e.action>=Action::CUSTOMER_BOOKING_RESTRICTED && e.action<=Action::STOREFRONT_RESTORED){
   const auto& recipient = e.customer.empty() ? e.owner : e.customer;
   records.push_back({e.key,0,recipient,message(e.action)+" ("+e.detail+")"});
   return;
  }
  // These policy and inventory changes stay in the audit trail without generating inbox entries.
  if(e.action==Action::LATE_FEE_POLICY_UPDATED || e.action>=Action::BRANCH_UPDATED) return;
  // Both parties need the outcome of a settlement or dispute.
  if(e.action==Action::RETURN_DISPUTED||e.action==Action::RETURN_DISPUTE_RESOLVED||e.action==Action::RETURN_SETTLED){
   records.push_back({e.key,e.booking,e.owner,message(e.action)});
   records.push_back({e.key,e.booking,e.customer,message(e.action)});
   return;
  }
  // Send the review outcome to the owner. The initial submission already came from that owner.
  if(e.action>=Action::BUSINESS_SUBMITTED && e.action<=Action::SUBSCRIPTION_VERIFIED){
   if(e.action==Action::BUSINESS_REVIEWED||e.action==Action::SUBSCRIPTION_REJECTED||e.action==Action::SUBSCRIPTION_VERIFIED)
    records.push_back({e.key,0,e.owner,message(e.action)+" ("+e.detail+")"});
   return;
  }
  if(e.customer.empty()) return; // Offline rental events stay in the audit log.
  // Owners handle new booking and extension requests. Instant confirmation, expiry and
  // cancellation also reach the owner because these events change equipment commitments.
  if(e.action==Action::BOOKING_REQUESTED||e.action==Action::BOOKING_CONFIRMED||e.action==Action::BOOKING_EXPIRED||e.action==Action::BOOKING_CANCELLED||e.action==Action::EXTENSION_REQUESTED) records.push_back({e.key,e.booking,e.owner,message(e.action)});
  // Customers receive decisions and status changes. Their own requests go only to the owner.
  if(e.action!=Action::BOOKING_REQUESTED && e.action!=Action::EXTENSION_REQUESTED) records.push_back({e.key,e.booking,e.customer,message(e.action)});
 }
 // This is the callback ActivityPublisher invokes for every event.
 void update(const ActivityEvent& e) override{notifyAccounts(e);}
 // Match both key and recipient so reading one inbox never marks another account's copy as read.
 void markRead(std::uint64_t key,const std::string& recipient){for(auto& n:records)if(n.key==key&&n.recipient==recipient){n.read=true;return;}throw std::invalid_argument("Notification not found");}
};
