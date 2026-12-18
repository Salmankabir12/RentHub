#pragma once
#include "Observer.hpp"
#include <vector>
// Observer - update() calls record() to keep a copy of every event, including denied requests.
// Restoring history calls record() directly so old events do not trigger new notifications.
class AuditSubscriber final:public Observer {public:std::vector<ActivityEvent> records;void record(const ActivityEvent& e){records.push_back(e);}void update(const ActivityEvent& e) override{record(e);}};
