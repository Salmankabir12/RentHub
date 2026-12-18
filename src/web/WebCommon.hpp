#pragma once
#include "httplib.h"
#include "../storage/RentHubState.hpp"
#include "../storage/RentHubDatabase.hpp"
#include "../access/RentalApplicationService.hpp"
#include "../access/ProtectedRentalOperations.hpp"
#include <openssl/rand.h>
#include <charconv>
#include <initializer_list>
#include <string_view>

namespace renthub::web {

inline std::string escape(std::string_view value) {
    std::string out;
    for (char c : value) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c;
        }
    }
    return out;
}

inline std::string urlValue(std::string_view value) {
    std::string out;
    constexpr std::string_view hex = "0123456789ABCDEF";
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

struct WebError : std::runtime_error {
    int status;
    WebError(int code, const std::string& text) : std::runtime_error(text), status(code) {}
};

struct Fields {
    const httplib::Request& request;

    std::string text(const char* name, bool required = true, std::size_t max = 240) const {
        if (request.get_param_value_count(name) > 1) throw std::invalid_argument("Duplicate form field");
        auto value = request.get_param_value(name);
        if (value.size() > max || value.find('\0') != std::string::npos)
            throw std::invalid_argument(std::string("Invalid value for ") + name);
        if (required && value.find_first_not_of(" \r\n\t") == std::string::npos)
            throw std::invalid_argument(std::string("Enter ") + name);
        return value;
    }

    int number(const char* name, int min = 1, int max = 1000000000) const {
        auto value = text(name);
        int parsed = 0;
        auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
        if (error != std::errc{} || end != value.data() + value.size() || parsed < min || parsed > max)
            throw std::invalid_argument(std::string("Invalid number for ") + name);
        return parsed;
    }

    bool checked(const char* name) const { return request.has_param(name); }

    Money money(const char* name, bool allowZero = true) const {
        const auto value = text(name, true, 14);
        const auto dot = value.find('.');
        const auto whole = value.substr(0, dot);
        const auto cents = dot == std::string::npos ? "" : value.substr(dot + 1);
        int amount = 0, fraction = 0;
        const auto digits = [](const std::string& digits, int& result) {
            auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), result);
            return error == std::errc{} && end == digits.data() + digits.size() && result >= 0;
        };
        if (!digits(whole, amount) || amount > 1000000000 || (dot != std::string::npos &&
            (cents.empty() || cents.size() > 2 || !digits(cents, fraction) ||
                cents.find_first_not_of("0123456789") != std::string::npos)))
            throw std::invalid_argument(std::string("Enter a BDT amount for ") + name);
        Money result = Money(amount) * 100 + (cents.size() == 1 ? fraction * 10 : fraction);
        if (!allowZero && !result) throw std::invalid_argument("Amount must be greater than zero");
        return result;
    }
};

inline std::string decimal(Money value) {
    const auto cents = value % 100;
    return std::to_string(value / 100) + "." + (cents < 10 ? "0" : "") + std::to_string(cents);
}

inline std::string input(std::string_view name, std::string_view label, std::string_view type = "text",
                         std::string_view value = {}, bool required = true, std::string_view attributes = {}) {
    return "<label>" + escape(label) + "<input name=\"" + escape(name) + "\" type=\"" +
        escape(type) + "\" value=\"" + escape(value) + "\"" + (required ? " required" : "") +
        (attributes.empty() ? "" : " " + std::string(attributes)) + "></label>";
}

inline std::string hidden(std::string_view name, std::string_view value) {
    return "<input type=\"hidden\" name=\"" + escape(name) + "\" value=\"" + escape(value) + "\">";
}

inline std::string hidden(std::string_view name, int value) { return hidden(name, std::to_string(value)); }

inline std::string option(std::string_view value, std::string_view name, bool selected) {
    return "<option value=\"" + escape(value) + "\"" + (selected ? " selected" : "") + ">" +
        escape(name) + "</option>";
}

inline std::string select(std::string_view name, std::string_view label,
                          std::initializer_list<std::pair<std::string_view, std::string_view>> options,
                          std::string_view current = {}) {
    auto html = "<label>" + escape(label) + "<select name=\"" + escape(name) + "\">";
    for (const auto& [value, text] : options) html += option(value, text, value == current);
    return html + "</select></label>";
}

inline std::string checkbox(std::string_view name, std::string_view label, bool checked = false) {
    return "<label class=\"check\"><input type=\"checkbox\" name=\"" + escape(name) + "\" value=\"1\"" +
        (checked ? " checked" : "") + ">" + escape(label) + "</label>";
}

inline std::string submit(std::string_view label) { return "<button>" + escape(label) + "</button>"; }

inline std::string postForm(const std::string& csrf, std::string_view action, const std::string& controls,
                            std::string_view label) {
    return "<form method=\"post\" action=\"/act\" class=\"controls\">" + hidden("csrf", csrf) +
        hidden("action", action) + controls + submit(label) + "</form>";
}

inline std::string section(std::string_view title, std::string body, std::string_view id = {}) {
    const auto anchor = id.empty() ? "" : " id=\"" + escape(id) + "\"";
    return "<section class=\"panel\"" + anchor + "><h2>" + escape(title) + "</h2>" +
        std::move(body) + "</section>";
}

inline std::string link(std::string_view to, std::string_view title) {
    return "<a href=\"" + escape(to) + "\">" + escape(title) + "</a>";
}

inline std::string details(std::string_view label, std::string body) {
    return "<details><summary>" + escape(label) + "</summary>" + std::move(body) + "</details>";
}

inline std::string badge(std::string_view text) { return "<span class=\"badge\">" + escape(text) + "</span>"; }

// Singleton - Browser date parsing and validation use the same time policy as the terminal.
inline const RentalTimePolicy& clock() { return RentalTimePolicy::instance(); }

inline RentalTime pickupTime(std::string value) {
    if (value.size() == 16 && value[10] == 'T') value[10] = ' ';
    return clock().parsePickup(value);
}

inline std::string pickupInput(RentalTime time) {
    auto value = formatTime(time);
    value[10] = 'T';
    return value;
}

inline std::string dateControls(const std::string& date = {}, const std::string& basis = "hour",
                                const std::string& periods = "1", const std::string& quantity = "1",
                                bool required = true) {
    return input("pickup", "Pickup (Bangladesh time)", "datetime-local", date, required, "step=\"3600\"") +
        select("basis", "Rental unit", {{"hour","Hourly"}, {"day","Daily (24 hours)"}}, basis) +
        input("periods", "Hours or days", "number", periods, true, "min=\"1\" max=\"365\"") +
        input("quantity", "Quantity", "number", quantity, true, "min=\"1\" max=\"1000\"");
}

// Strategy - Translate the submitted hour/day choice into a Billing reference.
// Static storage keeps the chosen object alive when the window is returned to its caller.
inline RentalWindow window(const Fields& form, RentalTime now, bool scheduled = true) {
    static const HourlyBilling hourly;
    static const DailyBilling daily;
    const auto basis = form.text("basis");
    if (basis != "hour" && basis != "day") throw std::invalid_argument("Select hourly or daily");
    RentalWindow result{form.number("periods", 1, 365), form.number("quantity", 1, 1000),
        basis == "day" ? static_cast<const Billing&>(daily) : static_cast<const Billing&>(hourly),
        scheduled ? pickupTime(form.text("pickup")) : now};
    if (scheduled) clock().requireFuture(result.pickup, now);
    return result;
}

inline std::string categories(std::string_view current, bool filter) {
    std::string output = "<label>Category<select name=\"category\">";
    if (filter) output += option("", "All categories", current.empty());
    for (int index = filter || current != "0" ? 1 : 0; index <= static_cast<int>(EquipmentCategory::COMPUTER_ACCESSORIES); ++index) {
        const auto id = std::to_string(index);
        output += option(id, categoryName(static_cast<EquipmentCategory>(index)), id == current);
    }
    return output + "</select></label>";
}

inline std::string token() {
    unsigned char bytes[32];
    if (RAND_bytes(bytes, sizeof bytes) != 1) throw std::runtime_error("Unable to open a session");
    std::string result;
    constexpr std::string_view hex = "0123456789abcdef";
    for (const auto byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

// The web request owns the state and real service. The proxy references them, so the order
// of these members ensures its dependencies exist before it is constructed.
struct Project {
    RentHubDatabase database;
    RentHubState state;
    RentalApplicationService service{state.inventory, state.fulfillment, state.changes,
        state.settlement, state.catalog, state.orders};
    // Proxy - Owner actions use operations to check access before forwarding to service.
    ProtectedRentalOperations operations{service, state.inventory, state.bookings, state.events};

    explicit Project(const std::string& path) : database(path) { state.restore(database.snapshot()); }

    void refresh() {
        state.availability.runIfDue(clock().now());
        save();
    }

    void save() { database.save(state); }
};

} // namespace renthub::web
