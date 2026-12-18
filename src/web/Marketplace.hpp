#pragma once
#include "WebCommon.hpp"

namespace renthub::web {

inline constexpr std::string_view categoryImages[] = {
    "", "cameras", "projectors", "audio", "sports", "bicycles", "computer"
};

inline std::string art(EquipmentCategory category) {
    return "<span class=\"equipment-art art-" + std::string(categoryImages[static_cast<int>(category)]) +
        "\" aria-hidden=\"true\"></span>";
}

inline std::string supplierName(const RentHubState& state, const std::string& owner) {
    const auto* application = state.businesses.findApplication(owner);
    return application ? application->name : owner;
}

inline std::string shell(std::string_view title, const std::string& body, const Account* account,
                         std::string_view csrf, std::string_view messageText = {}) {
    std::string nav = link("/", "Browse equipment");
    if (account) {
        nav += link("/dashboard", "My dashboard");
        nav += "<form method=\"post\" action=\"/act\">" + hidden("csrf", csrf) +
            hidden("action", "logout") + "<button class=\"quiet\">Sign out</button></form>";
    } else {
        nav += link("/account", "Sign in") + link("/account?mode=register", "Create account");
    }
    return "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>" + escape(title) + " | RentHub</title><link rel=\"stylesheet\" href=\"/assets/styles.css\"></head>"
        "<body><header><div class=\"masthead\"><a class=\"brand\" href=\"/\">RentHub<span>.</span></a><nav>" +
        nav + "</nav>"
        "<form class=\"site-search\" role=\"search\" method=\"get\" action=\"/\">"
        "<input type=\"search\" name=\"keyword\" placeholder=\"Search equipment\" aria-label=\"Search equipment\" maxlength=\"240\">"
        "<button>Search</button></form></div></header><main>" +
        (messageText.empty() ? "" : "<p class=\"feedback\" role=\"status\">" + escape(messageText) + "</p>") +
        body + "</main><footer>RentHub · Equipment rental marketplace</footer></body></html>";
}

inline std::string platformFee() {
    return "<p class=\"fee\">Platform fee <strong>" + bdt(BusinessSubscriptions::monthlyFee) + " per month</strong></p>";
}

inline std::string accountContent(const std::string& csrf, bool creating, bool owner) {
    const auto credentials = input("id", "Account identifier", "text", {}, true,
            "maxlength=\"64\" autocomplete=\"username\"") +
        input("password", creating ? "Password (at least 12 characters)" : "Password", "password", {}, true,
            creating ? "minlength=\"12\" maxlength=\"128\" autocomplete=\"new-password\"" :
                       "maxlength=\"256\" autocomplete=\"current-password\"");
    if (!creating)
        return "<div class=\"narrow\">" + section("Sign in", postForm(csrf, "login", credentials, "Sign in") +
            "<p>" + link("/account?mode=register", "Create an account") + "</p>") + "</div>";

    auto roles = std::string("<nav class=\"roles\" aria-label=\"Account type\">") +
        (owner ? link("/account?mode=register", "Customer") : "<strong>Customer</strong>") +
        (owner ? "<strong>Business owner</strong>" : link("/account?mode=register&role=owner", "Business owner")) +
        "</nav>";
    auto fields = hidden("role", owner ? "owner" : "customer") + credentials;
    if (owner) {
        roles += platformFee() + "<p>Submit your business for review. Once approved, you can publish listings immediately.</p>";
        fields += input("business", "Business name", "text", {}, true, "maxlength=\"120\"") +
            input("address", "Business address", "text", {}, true, "maxlength=\"240\"");
    } else {
        fields += input("name", "Full name", "text", {}, true, "maxlength=\"120\"") +
            input("phone", "Phone", "tel", {}, true, "maxlength=\"32\"") +
            input("address", "Address", "text", {}, true, "maxlength=\"240\"") +
            input("identification", "Identification reference", "text", {}, true, "maxlength=\"80\"");
    }
    return "<div class=\"narrow signup\">" + section("Create an account", roles +
        postForm(csrf, "register", fields, owner ? "Submit for approval" : "Create account") +
        "<p>" + link("/account", "Already registered? Sign in") + "</p>") + "</div>";
}

inline std::string categoryMenu() {
    std::string cards;
    for (int i = 1; i <= static_cast<int>(EquipmentCategory::COMPUTER_ACCESSORIES); ++i) {
        const auto category = static_cast<EquipmentCategory>(i);
        cards += "<a href=\"/?category=" + std::to_string(i) + "\">" + art(category) +
            "<span>" + escape(categoryName(category)) + "</span></a>";
    }
    return "<section id=\"equipment\" class=\"categories\"><div class=\"section-heading\">"
        "<h2>Browse by category</h2>" + link("/?all=1", "All equipment") +
        "</div><div class=\"category-grid\">" + cards + "</div></section>";
}

inline std::string marketplace(const RentHubState& state, const Fields& form) {
    const auto now = clock().now();
    CatalogFilter filter;
    filter.keyword = form.text("keyword", false);
    filter.business = form.text("business", false);
    filter.location = form.text("location", false);
    const auto category = form.text("category", false, 2);
    if (!category.empty()) filter.category = static_cast<EquipmentCategory>(form.number("category", 1, 6));
    const auto date = form.text("pickup", false, 25);
    const auto basis = form.text("basis", false, 4);
    const auto periods = form.text("periods", false, 3);
    const auto quantity = form.text("quantity", false, 4);
    if (!date.empty()) {
        const auto selected = window(form, now);
        filter.period = CatalogPeriod{selected.pickup, selected.end(), selected.quantity};
    }
    const auto supplier = form.text("supplier", false, 120);
    if (filter.keyword.empty() && filter.business.empty() && filter.location.empty() &&
        !filter.category && !filter.period && supplier.empty() && !form.checked("all")) {
        return "<section class=\"hero\"><div><h1>Rent gear for your next project.</h1>"
            "<p>Choose a category, compare local businesses and book by the hour or day.</p>"
            "<a class=\"button\" href=\"#equipment\">Browse equipment</a></div></section>" + categoryMenu();
    }

    std::map<std::string, std::vector<CatalogMatch>> groups;
    for (const auto& item : state.catalog.search(filter, now)) {
        if (supplier.empty() || supplier == item.listing->owner)
            groups[item.listing->owner].push_back(item);
    }

    std::string title = filter.category ? categoryName(*filter.category) : "All equipment";
    if (!filter.keyword.empty()) title = "Results for “" + filter.keyword + "”";
    auto body = "<nav class=\"tabs\">" + link("/#equipment", "All categories");
    if (!supplier.empty() && filter.category)
        body += link("/?category=" + category, title);
    if (!supplier.empty() && !groups.empty()) title = supplierName(state, supplier);
    body += "</nav><h1>" + escape(title) + "</h1>";

    auto filters = hidden("all", 1) + hidden("category", category) + hidden("keyword", filter.keyword) +
        hidden("supplier", supplier) + hidden("business", filter.business) +
        input("location", "Pickup area", "search", filter.location, false) +
        dateControls(date, basis.empty() ? "hour" : basis, periods.empty() ? "1" : periods,
            quantity.empty() ? "1" : quantity, false);
    body += details("Filter by pickup area and dates",
        "<form method=\"get\" action=\"/\" class=\"search\">" + filters + submit("Apply filters") + "</form>");
    if (groups.empty())
        return body + "<p class=\"empty\">No matching equipment. " + link("/?all=1", "View all equipment") + "</p>";

    const auto schedule = date.empty() ? std::string{} : "&pickup=" + urlValue(date) +
        "&basis=" + urlValue(basis) + "&periods=" + urlValue(periods) + "&quantity=" + urlValue(quantity);
    if (filter.category && supplier.empty()) {
        body += "<nav class=\"suppliers\" aria-label=\"Rental businesses\">";
        for (const auto& [owner, items] : groups) {
            const auto path = "/?category=" + category + "&supplier=" + urlValue(owner) +
                "&location=" + urlValue(filter.location) + "&keyword=" + urlValue(filter.keyword) + schedule;
            body += link(path, supplierName(state, owner) + " (" + std::to_string(items.size()) + ")");
        }
        body += "</nav>";
    }
    for (const auto& [owner, items] : groups) {
        std::string cards;
        for (const auto& item : items) {
            const auto& listing = *item.listing;
            auto quotePath = "/quote?listing=" + std::to_string(listing.id) + schedule;
            cards += "<article class=\"card listing\">" + art(listing.catalog.category) +
                "<div>" + badge(categoryName(listing.catalog.category)) + "<h3>" + escape(listing.name) +
                "</h3><p>" + escape(state.catalog.pickupLocation(listing)) + "</p><p>" +
                escape(listing.catalog.description) + "</p><p><strong>" + bdt(listing.hourly) +
                "</strong> / hour · <strong>" + bdt(listing.daily) + "</strong> / day</p><p>" +
                std::to_string(item.available) + (filter.period ? " available for your dates" : " available now") +
                "</p>" + link(quotePath, "Check dates and get a quote") + "</div></article>";
        }
        const auto* profile = state.catalog.storefront(owner);
        auto description = profile ? "<p>" + escape(profile->description) + "</p>" : "";
        body += section(supplier.empty() ? supplierName(state, owner) : "Equipment",
            description + "<div class=\"grid\">" + cards + "</div>");
    }
    return body;
}

// Decorator - Match checked options to the listing so the server supplies each fee.
inline std::vector<OptionalService> selectedServices(const EquipmentListing& listing, const Fields& form) {
    std::vector<OptionalService> result;
    for (std::size_t index = 0; index < listing.services.size(); ++index)
        if (form.checked(("service" + std::to_string(index)).c_str())) result.push_back(listing.services[index]);
    return result;
}

inline std::string quoteContent(Project& project, const Account* actor, const std::string& csrf, const Fields& form) {
    const auto now = clock().now();
    auto& state = project.state;
    const int id = form.number("listing");
    const auto& listing = state.inventory.get(id);
    if (!state.businesses.visible(listing.owner)) throw WebError(404, "This equipment is currently unavailable.");
    const auto date = form.text("pickup", false, 25);
    const auto basis = form.text("basis", false, 4);
    const auto periods = form.text("periods", false, 3);
    const auto quantity = form.text("quantity", false, 4);
    auto fields = hidden("listing", id) + dateControls(date, basis.empty() ? "hour" : basis,
        periods.empty() ? "1" : periods, quantity.empty() ? "1" : quantity);
    std::string choices;
    std::string selected;
    if (!listing.services.empty()) {
        for (std::size_t index = 0; index < listing.services.size(); ++index) {
            const auto& service = listing.services[index];
            auto name = "service" + std::to_string(index);
            const bool on = form.checked(name.c_str());
            choices += checkbox(name, service.name + " · " + bdt(service.price), on);
            if (on) selected += hidden(name, "1");
        }
    }
    auto formHtml = "<form class=\"search\" method=\"get\" action=\"/quote\">" + fields + choices +
        submit("Check price and availability") + "</form>";
    if (!date.empty()) {
        // Strategy - The same billing choice sets the availability interval and selects the price.
        const auto selection = window(form, now);
        const int available = state.fulfillment.available(id, selection.pickup, selection.end());
        // Decorator - The calculator wraps the base rental once for each chosen extra.
        const auto quote = RentalQuoteService{}.calculate(selection, listing.hourly, listing.daily, listing.deposit,
            selectedServices(listing, form));
        formHtml += "<div class=\"quote\"><h3>Rental quote</h3><p>" + escape(formatTime(quote.pickup)) +
            " to " + escape(formatTime(quote.ends)) + " (Bangladesh time)</p><p>" + std::to_string(available) +
            " units available</p><dl><dt>Base rental</dt><dd>" + bdt(quote.base) +
            "</dd><dt>Optional services</dt><dd>" + bdt(quote.rental - quote.base) +
            "</dd><dt>Deposit</dt><dd>" + bdt(quote.deposit) + "</dd><dt>Total</dt><dd>" + bdt(quote.total()) + "</dd></dl>";
        if (available >= selection.quantity && actor && actor->role() == Role::CUSTOMER) {
            auto hiddenSelection = hidden("listing", id) + hidden("pickup", date) + hidden("basis", basis) +
                hidden("periods", periods) + hidden("quantity", quantity) + selected;
            formHtml += postForm(csrf, "add-cart", hiddenSelection, "Add to cart");
        } else if (!actor) {
            formHtml += "<p>" + link("/account", "Sign in to book") + "</p>";
        }
        formHtml += "</div>";
    }
    return section(listing.name, "<p>" + escape(supplierName(state, listing.owner)) + " · " +
        escape(state.catalog.pickupLocation(listing)) + "</p><p>" + escape(listing.catalog.description) + "</p>" + formHtml);
}

} // namespace renthub::web
