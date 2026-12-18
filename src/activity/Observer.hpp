#pragma once
#include "ActivityEvent.hpp"
// Observer - Every subscriber implements update(). The publisher calls it with a read-only event.
// A subscriber that needs the event later must keep its own copy.
class Observer {public:virtual ~Observer()=default;virtual void update(const ActivityEvent& event)=0;};
