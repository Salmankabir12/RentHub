#pragma once
#include "Business.hpp"

namespace renthub::web {

inline std::string adminDashboard(Project& project, const Account&, const std::string& csrf) {
    auto& state = project.state;
    std::string applications;
    for (const auto& [id, item] : state.businesses.allApplications()) {
        applications += "<article class=\"card\"><h3>" + escape(item.name) + "</h3><p>" + escape(item.address) +
            " · " + escape(id) + "</p>" + badge(admissionName(item.status));
        if (item.status == Admission::PENDING)
            applications += postForm(csrf, "admission", hidden("owner", id) +
                select("decision", "Decision", {{"1","Approve"},{"2","Reject"}}) +
                input("note", "Reviewer feedback", "text", {}, false), "Save decision");
        applications += "</article>";
    }
    std::string listings;
    for (const auto& [id, item] : state.inventory.all()) {
        listings += "<article class=\"card listing\">" + art(item.catalog.category) +
            "<div><h3>" + escape(item.name) + "</h3><p>" + escape(supplierName(state, item.owner)) +
            " · " + escape(categoryName(item.catalog.category)) + "</p><p>" + std::to_string(item.stock) +
            " units · " + bdt(item.hourly) + " / hour · " + bdt(item.daily) + " / day</p>" +
            badge(state.businesses.visible(item.owner) ? "Published" : "Hidden") + "</div></article>";
    }
    std::string moderation;
    for (const auto& [id, account] : AccountRegistry::instance().all()) {
        if (account->role() == Role::PLATFORM_ADMINISTRATOR) continue;
        moderation += details(id + " · " + roleName(account->role()) +
            (state.moderation.restricted(*account) ? " · Restricted" : " · Active"), postForm(csrf, "moderate",
            hidden("account", id) + select("restrict", "Account setting", {{"1","Restrict bookings or pause storefront"},
                {"0","Restore access"}}) + input("reason", "Reason shown to this account"), "Save setting"));
    }
    std::string disputes;
    for (const auto& [id, dispute] : state.settlement.allDisputes()) {
        if (!dispute.open()) continue;
        disputes += "<article class=\"card\"><h3>Booking #" + std::to_string(id) + "</h3><p>" +
            escape(dispute.filedBy) + " · " + escape(dispute.reason) + "</p>" + postForm(csrf, "resolve",
                hidden("booking", id) + input("amount", "Adjusted late fee (BDT)", "number", "0.00", true,
                    "min=\"0\" step=\"0.01\"") + input("note", "Resolution"), "Resolve dispute") + "</article>";
    }
    std::string audit, bookings;
    int count = 0;
    // Observer - Show the most recent audit entries, including events with no customer notification.
    for (auto it = state.audit.records.rbegin(); it != state.audit.records.rend() && count < 100; ++it, ++count) {
        audit += "<li>" + escape(message(it->action)) + " · " + escape(it->actor) +
            " · " + escape(formatTime(std::chrono::floor<std::chrono::seconds>(it->timestamp))) + " UTC" +
            (it->booking ? " · Booking #" + std::to_string(it->booking) : "") +
            (it->detail.empty() ? "" : " · " + escape(it->detail)) + "</li>";
    }
    for (auto it = state.bookings.all().rbegin(); it != state.bookings.all().rend(); ++it)
        bookings += details("Booking #" + std::to_string(it->first) + " · " + it->second.equipment,
            bookingSummary(state, it->second));
    return "<h1>Platform administration</h1><nav class=\"tabs\">" + link("#applications", "Applications") +
        link("#listings", "Listings") + link("#moderation", "Moderation") + link("#audit", "Audit log") +
        link("#availability", "Availability") + "</nav>" +
        section("Business applications", applications.empty() ? "<p>No applications submitted.</p>" : applications, "applications") +
        section("Equipment listings", listings.empty() ? "<p>No listings yet.</p>" :
            "<div class=\"grid\">" + listings + "</div>", "listings") +
        platformFee() + billingHistory(state) +
        section("Account moderation", moderation.empty() ? "<p>No customer or business accounts.</p>" : moderation, "moderation") +
        section("Open return disputes", disputes.empty() ? "<p>No open disputes.</p>" : disputes) +
        section("Bookings", bookings.empty() ? "<p>No bookings yet.</p>" : bookings) +
        availabilityContent(state) +
        section("Audit log", audit.empty() ? "<p>No activity yet.</p>" : "<ol class=\"audit\">" + audit + "</ol>", "audit");
}

inline std::string adminAction(Project& project, const Account& actor, const std::string& action, const Fields& form) {
    auto& state = project.state;
    if (action == "admission") {
        state.businesses.decideApplication(actor, form.text("owner", true, 120),
            static_cast<Admission>(form.number("decision", 1, 2)), form.text("note", false));
        return "Business application reviewed.";
    }
    if (action == "resolve") {
        state.settlement.resolveDispute(actor, form.number("booking"), form.money("amount"), form.text("note"));
        return "Dispute resolved.";
    }
    if (action == "moderate") {
        state.moderation.change(actor, form.text("account", true, 120), form.number("restrict", 0, 1) == 1,
            form.text("reason"));
        return "Moderation setting saved.";
    }
    throw WebError(403, "This action is unavailable from the administrator dashboard.");
}

} // namespace renthub::web
