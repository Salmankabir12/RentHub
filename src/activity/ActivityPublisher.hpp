#pragma once
#include "Observer.hpp"
#include "AuditSubscriber.hpp"
#include "NotificationSubscriber.hpp"
#include <vector>
#include <algorithm>
// Observer - The publisher connects event sources to subscribers without knowing their classes.
// attach() remembers each observer once. detach() removes it. The pointers are borrowed,
// so RentHubState keeps both subscribers alive while events are delivered.
// publishEvent() assigns a fresh key and timestamp, then calls update() on each subscriber
// synchronously. Both subscribers see the same key even when just one creates a notice.
// resumeAfter() continues numbering from the last saved event when the application reloads.
class ActivityPublisher {std::vector<Observer*> observers;std::uint64_t next=1;public:void attach(Observer& o){if(std::find(observers.begin(),observers.end(),&o)==observers.end())observers.push_back(&o);}void detach(Observer& o){std::erase(observers,&o);}void resumeAfter(std::uint64_t key){next=key+1;}void publishEvent(ActivityEvent e){e.key=next++;e.timestamp=std::chrono::system_clock::now();for(auto* o:observers)o->update(e);}};
