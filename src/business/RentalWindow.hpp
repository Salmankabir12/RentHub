#pragma once
#include <cstdint>
#include <chrono>
#include <string>
#include <sstream>
#include <iomanip>
#include <stdexcept>
using RentalTime = std::chrono::sys_seconds;

// Singleton - RentalTimePolicy keeps the website and terminal on the same time rules.
// Each running process gets one policy. Its private constructor prevents direct creation.
class RentalTimePolicy final {
    RentalTimePolicy() = default;
public:
    // Deleting both copy operations keeps callers from duplicating the shared policy.
    RentalTimePolicy(const RentalTimePolicy&) = delete;
    RentalTimePolicy& operator=(const RentalTimePolicy&) = delete;

    // The local static is built on first use. Returning a const reference lets every caller reuse it.
    static const RentalTimePolicy& instance() {
        static const RentalTimePolicy policy;
        return policy;
    }

    // Express the current instant as Bangladesh wall time (UTC+6) for comparison with typed pickup times.
    RentalTime now() const {
        return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now())
            + std::chrono::hours{6};
    }

    // A day runs from the pickup hour to the same hour the next day, even across a month boundary.
    int dailyHours(int periods) const { return 24 * periods; }

    // Reject a pickup at or before the supplied current time. Passing current also lets tests fix the clock.
    void requireFuture(RentalTime pickup, RentalTime current) const {
        if (pickup <= current) throw std::invalid_argument("Pickup must be in the future (Bangladesh time)");
    }

    RentalTime parsePickup(const std::string& text) const;
};

using Money = std::int64_t; // BDT in paisa
// Strategy - Billing is the contract shared by two interchangeable rental rules.
// hours() converts the selected periods to elapsed hours. rate() picks the price of ONE period.
// The virtual destructor allows cleanup through a Billing pointer.
class Billing { public: virtual ~Billing()=default; virtual int hours(int periods) const=0; virtual Money rate(Money hourly,Money daily) const=0; };
// Hourly strategy. For two periods, hours() returns 2 and rate() selects the hourly price h.
class HourlyBilling final: public Billing { public: int hours(int p) const override{return p;} Money rate(Money h,Money) const override{return h;} };
// Daily strategy. For two periods, the Singleton converts 2 days to 48 hours.
// rate() still selects one daily price d, so the quote charges for 2 periods, never 48 days.
class DailyBilling final: public Billing { public: int hours(int p) const override{return RentalTimePolicy::instance().dailyHours(p);} Money rate(Money,Money d) const override{return d;} };
// Parse a whole-hour pickup and reject impossible calendar dates such as 31 February.
// The caller checks whether this valid date is in the future separately.
inline RentalTime RentalTimePolicy::parsePickup(const std::string& text) const {
    int y,m,d,h,min; char a,b,c; std::istringstream in(text);
    if (!(in>>y>>a>>m>>b>>d>>h>>c>>min) || a!='-' || b!='-' || c!=':' || h<0 || h>23 || min!=0 || y<1970 || y>9998 || m<1 || m>12 || d<1 || d>31) throw std::invalid_argument("Use YYYY-MM-DD HH:00");
    in>>std::ws; if(!in.eof()) throw std::invalid_argument("Invalid pickup time");
    using namespace std::chrono;
    year_month_day date{year{y},month{unsigned(m)},day{unsigned(d)}};
    if(!date.ok()) throw std::invalid_argument("Invalid pickup date");
    return sys_days{date}+hours{h}; // local Dhaka wall-clock representation
}
// This convenience function sends callers through the same Singleton parser.
inline RentalTime parsePickup(const std::string& text) {
    return RentalTimePolicy::instance().parsePickup(text);
}

// Display the saved wall time directly. Applying the UTC offset again would shift the pickup.
inline std::string formatTime(RentalTime time) {
    using namespace std::chrono;
    auto date=floor<days>(time); year_month_day ymd{date}; hh_mm_ss clock{time-date};
    std::ostringstream out; out<<std::setfill('0')<<std::setw(4)<<int(ymd.year())<<'-'<<std::setw(2)<<unsigned(ymd.month())<<'-'<<std::setw(2)<<unsigned(ymd.day())<<' '<<std::setw(2)<<clock.hours().count()<<':'<<std::setw(2)<<clock.minutes().count(); return out.str();
}
// Strategy context. The window borrows its Billing object, so that object must outlive the window.
// See readRentalWindow() in main.cpp and window() in web/WebCommon.hpp for the selection.
struct RentalWindow {
    int periods,quantity; const Billing& billing; RentalTime pickup;
    // Virtual dispatch chooses the hourly or daily implementation. Quantity affects price only.
    int hours() const {return billing.hours(periods);}
    // Bound the number of periods and equipment units before calculating a quote or end time.
    void validate() const {if(periods<1||periods>365||quantity<1||quantity>1000) throw std::invalid_argument("Invalid rental duration or quantity");}
    // Add the strategy's duration to pickup to get the scheduled end used by availability checks.
    RentalTime end() const {validate(); return pickup+std::chrono::hours{hours()};}
};
