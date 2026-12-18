#pragma once
#include "Action.hpp"
#include <chrono>
#include <cstdint>
// Observer - One event describes one action. The actor performed it, while customer and owner
// identify the affected parties. A booking can have many events, each with its own key and time.
// Publishers can use booking 0 for account changes and put the reason in detail.
struct ActivityEvent {int booking; Action action; std::string customer,owner,actor; std::uint64_t key=0; std::chrono::system_clock::time_point timestamp{}; std::string detail{};};
