#pragma once
#include "mysql/MySqlConnection.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

// Table layout for XAMPP (MySQL / MariaDB 10.4+). Table and column names follow the entities of the
// proposal's ER diagram (USER_ACCOUNT, CUSTOMER_PROFILE, BUSINESS, BRANCH, EQUIPMENT_LISTING, BOOKING,
// QUOTE, UNIT_ALLOCATION, UNIT_INSPECTION, RENTAL_PAYMENT, PLAN_VERSION, SUBSCRIPTION, ...).
// Money is stored as DECIMAL taka and times as DATETIME (Dhaka wall-clock time), so the rows are
// readable in phpMyAdmin. The C++ code keeps paisa and seconds; the helpers below convert exactly.
namespace tables {

constexpr const char* tableOptions = " ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci";

// Parents first. Foreign keys make the database itself enforce the ER relationships.
constexpr std::array<const char*, 31> schema{
    "CREATE TABLE IF NOT EXISTS renthub_meta ("
    " id TINYINT PRIMARY KEY CHECK (id = 1),"
    " revision BIGINT NOT NULL)",

    "CREATE TABLE IF NOT EXISTS user_account ("
    " user_id VARCHAR(64) COLLATE utf8mb4_bin PRIMARY KEY,"
    " role ENUM('CUSTOMER','BUSINESS_OWNER','PLATFORM_ADMINISTRATOR') NOT NULL,"
    " password_salt VARCHAR(255) NOT NULL,"
    " password_hash VARCHAR(255) NOT NULL,"
    " account_status ENUM('ACTIVE','PENDING_ACTIVATION','BOOKING_RESTRICTED') NOT NULL)",

    "CREATE TABLE IF NOT EXISTS customer_profile ("
    " user_id VARCHAR(64) COLLATE utf8mb4_bin PRIMARY KEY,"
    " full_name TEXT NOT NULL, phone TEXT NOT NULL, address TEXT NOT NULL, identification_ref TEXT NOT NULL,"
    " FOREIGN KEY (user_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS customer_booking_restriction ("
    " user_id VARCHAR(64) COLLATE utf8mb4_bin PRIMARY KEY,"
    " reason TEXT NOT NULL,"
    " FOREIGN KEY (user_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS business ("
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin PRIMARY KEY,"
    " name TEXT NOT NULL, address TEXT NOT NULL,"
    " approval_status ENUM('PENDING','APPROVED','REJECTED','CORRECTION') NOT NULL,"
    " review_notes TEXT NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS storefront_profile ("
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin PRIMARY KEY,"
    " description TEXT NOT NULL,"
    " confirmation_mode ENUM('PER_LISTING','MANUAL','INSTANT') NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS storefront_pause ("
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin PRIMARY KEY,"
    " reason TEXT NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS late_fee_policy ("
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin PRIMARY KEY,"
    " late_fee_per_hour DECIMAL(19,2) NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS plan_version ("
    " plan_version_id INT PRIMARY KEY,"
    " plan_name TEXT NOT NULL, monthly_fee DECIMAL(19,2) NOT NULL,"
    " listing_limit INT NOT NULL, optional_services BOOLEAN NOT NULL)",

    "CREATE TABLE IF NOT EXISTS subscription ("
    " subscription_id INT PRIMARY KEY,"
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " plan_version_id INT NOT NULL, plan_name TEXT NOT NULL, monthly_fee DECIMAL(19,2) NOT NULL,"
    " listing_limit INT NOT NULL, optional_services BOOLEAN NOT NULL,"
    " payment_method ENUM('NONE','BKASH','BANK_TRANSFER') NOT NULL,"
    " payment_reference TEXT NOT NULL, payment_amount DECIMAL(19,2) NOT NULL,"
    " review_status ENUM('PENDING','VERIFIED','REJECTED') NOT NULL, review_note TEXT NOT NULL,"
    " invoice_number INT NOT NULL, starts_at DATETIME NOT NULL, ends_at DATETIME NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS subscription_payment ("
    " subscription_id INT PRIMARY KEY,"
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " reference TEXT NOT NULL, amount DECIMAL(19,2) NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS branch ("
    " branch_id INT PRIMARY KEY,"
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " name TEXT NOT NULL, address TEXT NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS equipment_listing ("
    " listing_id INT PRIMARY KEY,"
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " branch_id INT NULL,"
    " category ENUM('UNCATEGORIZED','CAMERA','PROJECTOR','AUDIO_VIDEO','SPORTS','BICYCLE','COMPUTER_ACCESSORIES') NOT NULL,"
    " title TEXT NOT NULL, description TEXT NOT NULL, stock_quantity INT NOT NULL,"
    " hourly_rate DECIMAL(19,2) NOT NULL, daily_rate DECIMAL(19,2) NOT NULL, deposit DECIMAL(19,2) NOT NULL,"
    " instant_confirmation BOOLEAN NOT NULL,"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id),"
    " FOREIGN KEY (branch_id) REFERENCES branch(branch_id))",

    "CREATE TABLE IF NOT EXISTS listing_optional_service ("
    " listing_id INT NOT NULL, position INT NOT NULL,"
    " service_name TEXT NOT NULL, price DECIMAL(19,2) NOT NULL,"
    " PRIMARY KEY (listing_id, position),"
    " FOREIGN KEY (listing_id) REFERENCES equipment_listing(listing_id) ON DELETE CASCADE)",

    "CREATE TABLE IF NOT EXISTS booking ("
    " booking_id INT PRIMARY KEY,"
    " customer_user_id VARCHAR(64) COLLATE utf8mb4_bin NULL,"
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " listing_id INT NULL,"
    " equipment_title TEXT NOT NULL, quantity INT NOT NULL,"
    " status ENUM('PENDING_APPROVAL','CONFIRMED','REJECTED','EXPIRED','CHECKED_OUT','RETURNED','COMPLETED','CANCELLED') NOT NULL,"
    " start_at DATETIME NOT NULL, end_at DATETIME NOT NULL,"
    " pickup_location TEXT NOT NULL, offline_customer TEXT NOT NULL,"
    " FOREIGN KEY (customer_user_id) REFERENCES user_account(user_id),"
    " FOREIGN KEY (business_owner_id) REFERENCES user_account(user_id),"
    " FOREIGN KEY (listing_id) REFERENCES equipment_listing(listing_id))",

    "CREATE TABLE IF NOT EXISTS quote ("
    " booking_id INT PRIMARY KEY,"
    " base_amount DECIMAL(19,2) NOT NULL, rental_amount DECIMAL(19,2) NOT NULL, deposit DECIMAL(19,2) NOT NULL,"
    " hours_per_period INT NOT NULL, accepted_rate DECIMAL(19,2) NOT NULL, late_fee_per_hour DECIMAL(19,2) NOT NULL,"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id) ON DELETE CASCADE)",

    "CREATE TABLE IF NOT EXISTS unit_allocation ("
    " booking_id INT NOT NULL, position INT NOT NULL, unit_number INT NOT NULL,"
    " PRIMARY KEY (booking_id, position),"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id) ON DELETE CASCADE)",

    "CREATE TABLE IF NOT EXISTS unit_inspection ("
    " listing_id INT NOT NULL, unit_number INT NOT NULL, position INT NOT NULL,"
    " booking_id INT NULL,"
    " stage ENUM('HANDOVER','RETURN','INSPECTION_PASSED','INSPECTION_FAILED','SERVICE_COMPLETED','STOCK_ADDED','STOCK_UNAVAILABLE','STOCK_RESTORED') NOT NULL,"
    " recorded_at DATETIME NOT NULL, recorded_by VARCHAR(64) COLLATE utf8mb4_bin NOT NULL, checklist TEXT NOT NULL,"
    " PRIMARY KEY (listing_id, unit_number, position),"
    " FOREIGN KEY (listing_id) REFERENCES equipment_listing(listing_id))",

    "CREATE TABLE IF NOT EXISTS rental_payment ("
    " booking_id INT NOT NULL, position INT NOT NULL,"
    " reference TEXT NOT NULL, amount DECIMAL(19,2) NOT NULL,"
    " PRIMARY KEY (booking_id, position),"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id))",

    "CREATE TABLE IF NOT EXISTS rental_refund ("
    " booking_id INT PRIMARY KEY, reference TEXT NOT NULL, amount DECIMAL(19,2) NOT NULL,"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id))",

    "CREATE TABLE IF NOT EXISTS booking_extension ("
    " booking_id INT PRIMARY KEY, requested_end_at DATETIME NOT NULL, charge DECIMAL(19,2) NOT NULL,"
    " status ENUM('PENDING','APPROVED','REJECTED') NOT NULL,"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id))",

    "CREATE TABLE IF NOT EXISTS return_dispute ("
    " booking_id INT PRIMARY KEY, filed_by VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " reason TEXT NOT NULL, decision TEXT NOT NULL, resolved_fee DECIMAL(19,2) NOT NULL,"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id))",

    "CREATE TABLE IF NOT EXISTS return_settlement ("
    " booking_id INT PRIMARY KEY,"
    " late_fee DECIMAL(19,2) NOT NULL, deposit_return DECIMAL(19,2) NOT NULL, balance_due DECIMAL(19,2) NOT NULL,"
    " reference TEXT NOT NULL, recorded_at DATETIME NOT NULL,"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id))",

    "CREATE TABLE IF NOT EXISTS customer_order ("
    " order_id INT PRIMARY KEY,"
    " customer_user_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL, created_at DATETIME NOT NULL,"
    " FOREIGN KEY (customer_user_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS order_supplier_group ("
    " order_id INT NOT NULL, position INT NOT NULL,"
    " business_owner_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " business_name TEXT NOT NULL, pickup_location TEXT NOT NULL, branch_id INT NOT NULL,"
    " PRIMARY KEY (order_id, position),"
    " FOREIGN KEY (order_id) REFERENCES customer_order(order_id) ON DELETE CASCADE)",

    "CREATE TABLE IF NOT EXISTS order_booking ("
    " order_id INT NOT NULL, group_position INT NOT NULL, position INT NOT NULL, booking_id INT NOT NULL,"
    " PRIMARY KEY (order_id, group_position, position),"
    " FOREIGN KEY (order_id, group_position) REFERENCES order_supplier_group(order_id, position) ON DELETE CASCADE,"
    " FOREIGN KEY (booking_id) REFERENCES booking(booking_id))",

    "CREATE TABLE IF NOT EXISTS cart_item ("
    " customer_user_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL, position INT NOT NULL,"
    " listing_id INT NOT NULL, quantity INT NOT NULL, periods INT NOT NULL, hours_per_period INT NOT NULL,"
    " pickup_at DATETIME NOT NULL,"
    " PRIMARY KEY (customer_user_id, position),"
    " FOREIGN KEY (customer_user_id) REFERENCES user_account(user_id))",

    "CREATE TABLE IF NOT EXISTS cart_item_service ("
    " customer_user_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL, item_position INT NOT NULL, position INT NOT NULL,"
    " service_name TEXT NOT NULL,"
    " PRIMARY KEY (customer_user_id, item_position, position),"
    " FOREIGN KEY (customer_user_id, item_position) REFERENCES cart_item(customer_user_id, position) ON DELETE CASCADE)",

    "CREATE TABLE IF NOT EXISTS audit_entry ("
    " entry_number INT PRIMARY KEY, event_key BIGINT UNSIGNED NOT NULL, booking_id INT NOT NULL,"
    " action VARCHAR(40) NOT NULL, occurred_at DATETIME NOT NULL,"
    " customer_user_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL, owner_user_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL,"
    " actor_user_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL, detail TEXT NOT NULL)",

    "CREATE TABLE IF NOT EXISTS notification ("
    " notification_number INT PRIMARY KEY, event_key BIGINT UNSIGNED NOT NULL, booking_id INT NOT NULL,"
    " recipient_user_id VARCHAR(64) COLLATE utf8mb4_bin NOT NULL, message TEXT NOT NULL, is_read BOOLEAN NOT NULL)",

    "CREATE TABLE IF NOT EXISTS daily_availability_check ("
    " id TINYINT PRIMARY KEY CHECK (id = 1), checked_at DATETIME NOT NULL,"
    " expired_holds INT NOT NULL, reservations BIGINT NOT NULL, flagged BIGINT NOT NULL)",
};

// Children first, so foreign keys never block a full rewrite.
constexpr std::array<const char*, 30> clearOrder{
    "order_booking", "order_supplier_group", "customer_order", "cart_item_service", "cart_item",
    "return_settlement", "return_dispute", "booking_extension", "rental_refund", "rental_payment",
    "unit_inspection", "unit_allocation", "quote", "booking", "listing_optional_service", "equipment_listing",
    "branch", "subscription_payment", "subscription", "plan_version", "late_fee_policy", "storefront_pause",
    "storefront_profile", "business", "customer_booking_restriction", "customer_profile", "user_account",
    "audit_entry", "notification", "daily_availability_check",
};

// ENUM labels, in the same order as the C++ enum values.
constexpr std::array<std::string_view, 3> roles{"CUSTOMER", "BUSINESS_OWNER", "PLATFORM_ADMINISTRATOR"};
constexpr std::array<std::string_view, 7> categories{"UNCATEGORIZED", "CAMERA", "PROJECTOR", "AUDIO_VIDEO",
    "SPORTS", "BICYCLE", "COMPUTER_ACCESSORIES"};
constexpr std::array<std::string_view, 8> bookingStatuses{"PENDING_APPROVAL", "CONFIRMED", "REJECTED", "EXPIRED",
    "CHECKED_OUT", "RETURNED", "COMPLETED", "CANCELLED"};
constexpr std::array<std::string_view, 36> actions{"BOOKING_REQUESTED", "BOOKING_CONFIRMED", "BOOKING_APPROVED",
    "BOOKING_REJECTED", "ACCESS_DENIED", "BOOKING_EXPIRED", "BUSINESS_SUBMITTED", "BUSINESS_REVIEWED",
    "SUBSCRIPTION_PLAN_UPDATED", "SUBSCRIPTION_SUBMITTED", "SUBSCRIPTION_REJECTED", "SUBSCRIPTION_VERIFIED",
    "RENTAL_HANDED_OVER", "RENTAL_RETURNED", "UNIT_INSPECTED", "UNIT_DAMAGED", "UNIT_REPAIRED",
    "BOOKING_CANCELLED", "EXTENSION_REQUESTED", "EXTENSION_APPROVED", "EXTENSION_REJECTED", "RENTAL_REFUND_RECORDED",
    "LATE_FEE_POLICY_UPDATED", "RETURN_DISPUTED", "RETURN_DISPUTE_RESOLVED", "RETURN_SETTLED",
    "BRANCH_UPDATED", "STOREFRONT_UPDATED", "LISTING_CATALOG_UPDATED", "OFFLINE_RENTAL_RECORDED",
    "PHYSICAL_STOCK_UPDATED", "DAILY_AVAILABILITY_CHECKED", "CUSTOMER_BOOKING_RESTRICTED",
    "CUSTOMER_BOOKING_RESTORED", "STOREFRONT_PAUSED", "STOREFRONT_RESTORED"};
constexpr std::array<std::string_view, 4> admissions{"PENDING", "APPROVED", "REJECTED", "CORRECTION"};
constexpr std::array<std::string_view, 3> paymentMethods{"NONE", "BKASH", "BANK_TRANSFER"};
constexpr std::array<std::string_view, 3> reviews{"PENDING", "VERIFIED", "REJECTED"};
constexpr std::array<std::string_view, 8> unitStages{"HANDOVER", "RETURN", "INSPECTION_PASSED", "INSPECTION_FAILED",
    "SERVICE_COMPLETED", "STOCK_ADDED", "STOCK_UNAVAILABLE", "STOCK_RESTORED"};
constexpr std::array<std::string_view, 3> extensionStatuses{"PENDING", "APPROVED", "REJECTED"};
constexpr std::array<std::string_view, 3> confirmationModes{"PER_LISTING", "MANUAL", "INSTANT"};

template<std::size_t Size>
std::string label(const std::array<std::string_view, Size>& names, int value) {
    if (value < 0 || static_cast<std::size_t>(value) >= Size) throw std::invalid_argument("Value cannot be saved");
    return std::string(names[static_cast<std::size_t>(value)]);
}

template<std::size_t Size>
int value(const std::array<std::string_view, Size>& names, const std::string& text) {
    for (std::size_t i = 0; i < Size; ++i)
        if (names[i] == text) return static_cast<int>(i);
    throw std::invalid_argument("Unknown saved value: " + text);
}

// Paisa <-> DECIMAL taka text ("1250.50"), exact in both directions.
inline std::string taka(std::int64_t paisa) {
    const bool negative = paisa < 0;
    const auto amount = negative ? -static_cast<std::uint64_t>(paisa) : static_cast<std::uint64_t>(paisa);
    const auto cents = amount % 100;
    return (negative ? "-" : "") + std::to_string(amount / 100) + (cents < 10 ? ".0" : ".") + std::to_string(cents);
}

inline std::int64_t paisa(const std::string& text) {
    std::size_t at = 0;
    const bool negative = !text.empty() && text[0] == '-';
    if (negative) ++at;
    std::int64_t whole = 0, fraction = 0;
    int digits = 0;
    for (; at < text.size() && text[at] != '.'; ++at) whole = whole * 10 + (text[at] - '0');
    if (at < text.size()) ++at;
    for (; at < text.size() && digits < 2; ++at, ++digits) fraction = fraction * 10 + (text[at] - '0');
    if (digits == 1) fraction *= 10;
    const auto result = whole * 100 + fraction;
    return negative ? -result : result;
}

// Seconds since epoch <-> DATETIME text "YYYY-MM-DD HH:MM:SS".
inline std::string datetime(std::int64_t seconds) {
    using namespace std::chrono;
    const sys_seconds point{std::chrono::seconds{seconds}};
    const auto day = floor<days>(point);
    const year_month_day date{day};
    const hh_mm_ss clock{point - day};
    const int year = static_cast<int>(date.year());
    if (year < 1000 || year > 9999) throw std::invalid_argument("Date is outside the database range");
    char text[32];
    std::snprintf(text, sizeof text, "%04d-%02u-%02u %02d:%02d:%02d", year, static_cast<unsigned>(date.month()),
        static_cast<unsigned>(date.day()), static_cast<int>(clock.hours().count()),
        static_cast<int>(clock.minutes().count()), static_cast<int>(clock.seconds().count()));
    return text;
}

inline std::int64_t seconds(const std::string& text) {
    using namespace std::chrono;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (std::sscanf(text.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6)
        throw std::invalid_argument("Invalid saved date: " + text);
    const sys_days day{year{y} / month{static_cast<unsigned>(mo)} / std::chrono::day{static_cast<unsigned>(d)}};
    return (day.time_since_epoch() + hours{h} + minutes{mi} + std::chrono::seconds{s}).count();
}

// Text columns are utf8mb4. Bytes that are not valid UTF-8 (for example from a non-UTF-8 console)
// are kept readable by treating them as Latin-1 characters instead of failing the save.
inline std::string utf8(const std::string& text) {
    auto valid = [&](std::size_t at, std::size_t& length) {
        const auto c = static_cast<unsigned char>(text[at]);
        if (c < 0x80) { length = 1; return true; }
        if (c >= 0xC2 && c <= 0xDF) length = 2;
        else if (c >= 0xE0 && c <= 0xEF) length = 3;
        else if (c >= 0xF0 && c <= 0xF4) length = 4;
        else return false;
        if (at + length > text.size()) return false;
        for (std::size_t i = 1; i < length; ++i)
            if ((static_cast<unsigned char>(text[at + i]) & 0xC0) != 0x80) return false;
        const auto c1 = static_cast<unsigned char>(text[at + 1]);
        if (c == 0xE0 && c1 < 0xA0) return false;
        if (c == 0xED && c1 > 0x9F) return false;
        if (c == 0xF0 && c1 < 0x90) return false;
        if (c == 0xF4 && c1 > 0x8F) return false;
        return true;
    };
    std::string out;
    out.reserve(text.size());
    for (std::size_t at = 0; at < text.size();) {
        std::size_t length = 1;
        if (valid(at, length)) {
            out.append(text, at, length);
            at += length;
        } else {
            const auto c = static_cast<unsigned char>(text[at++]);
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

// Collects rows for one table and sends them as multi-row INSERT statements.
class Insert {
    std::string head, values;
    std::size_t count = 0;
    db::MySqlConnection& connection;

public:
    Insert(db::MySqlConnection& target, const std::string& table, const std::string& columns)
        : head("INSERT INTO " + table + " (" + columns + ") VALUES "), connection(target) {}

    void row(std::initializer_list<db::Param> cells) {
        values += count++ ? ",(" : "(";
        bool first = true;
        for (const auto& cell : cells) {
            if (!first) values += ',';
            values += cell.sql();
            first = false;
        }
        values += ')';
        if (values.size() > 400'000) flush(); // stay below XAMPP's 1 MB max_allowed_packet
    }

    void flush() {
        if (!values.empty()) connection.query(head + values);
        values.clear();
        count = 0;
    }
};

} // namespace tables
