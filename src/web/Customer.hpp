#pragma once
#include "Marketplace.hpp"

namespace renthub::web {

// Observer - Read the saved notifications for this account, newest first. Opening the inbox
// does not publish another event.
inline std::string inbox(const RentHubState& state, const Account& actor, const std::string& csrf) {
    std::string body;
    for (auto it = state.notifications.records.rbegin(); it != state.notifications.records.rend(); ++it) {
        const auto& notice = *it;
        if (notice.recipient != actor.id()) continue;
        body += "<article><p>" + escape(notice.text) + (notice.booking ? " · Booking #" + std::to_string(notice.booking) : "") + "</p>";
        if (!notice.read) body += postForm(csrf, "read-notice", hidden("notice", std::to_string(notice.key)), "Mark as read");
        body += "</article>";
    }
    return section("Notifications", body.empty() ? "<p>No notifications yet.</p>" : body, "notifications");
}

inline std::string bookingSummary(const RentHubState& state, const Booking& booking) {
    const auto key = std::to_string(booking.id);
    std::string summary = "<h3>" + escape(booking.equipment) + " <small>#" + key + "</small></h3>" +
        badge(bookingStatusName(booking.status)) + "<p>" + escape(supplierName(state, booking.owner)) +
        " · " + escape(booking.pickupLocation) + "</p><p>" + escape(formatTime(booking.quote.pickup)) +
        " to " + escape(formatTime(booking.quote.ends)) + " · " + std::to_string(booking.quantity) +
        " units</p><p>Rental " + bdt(booking.quote.rental) + " · Deposit " + bdt(booking.quote.deposit) + "</p>";
    const auto due = state.billing.outstanding(booking);
    if (due && state.billing.payable(booking)) summary += "<p>Amount due " + bdt(due) + "</p>";
    if (state.billing.paid(booking.id)) summary += "<p>" + link("/receipt?id=" + key, "Download rental receipt") + "</p>";
    const auto request = state.changes.allExtensions().find(booking.id);
    if (request != state.changes.allExtensions().end()) {
        const auto& extension = request->second;
        const auto status = extension.status == ExtensionStatus::PENDING ? "Pending" :
            extension.status == ExtensionStatus::APPROVED ? "Approved" : "Declined";
        summary += "<p>Extension " + std::string(status) + " · " + escape(formatTime(extension.ends)) +
            " · " + bdt(extension.charge) + "</p>";
    }
    const auto dispute = state.settlement.allDisputes().find(booking.id);
    if (dispute != state.settlement.allDisputes().end()) {
        summary += "<p>Dispute · " + escape(dispute->second.reason) + "</p>";
        if (!dispute->second.open()) summary += "<p>Resolution · " + escape(dispute->second.decision) + "</p>";
    }
    const auto settlement = state.settlement.allSettlements().find(booking.id);
    if (settlement != state.settlement.allSettlements().end()) {
        const auto& final = settlement->second.amounts;
        summary += "<p>Deposit returned " + bdt(final.depositReturn) + " · Late fee " + bdt(final.lateFee) + "</p>";
    }
    return summary;
}

inline std::string customerDashboard(Project& project, const Account& actor, const std::string& csrf) {
    auto& state = project.state;
    auto intro = "<h1>Your rentals</h1><nav class=\"tabs\">" + link("/#equipment", "Browse equipment") +
        link("#cart", "Cart") + link("#bookings", "My bookings") + link("#notifications", "Notifications") + "</nav>";
    if (state.access.bookingRestriction(actor.id()))
        intro += "<p class=\"feedback\">New rentals are restricted for this account.</p>";
    intro += categoryMenu();
    std::string cart;
    const auto& items = state.orders.cart(actor.id());
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        cart += "<article class=\"card\"><h3>" + escape(state.inventory.get(item.listing).name) +
            "</h3><p>" + std::to_string(item.quantity) + " units · " + escape(formatTime(item.pickup)) +
            "</p>" + postForm(csrf, "remove-cart", hidden("index", static_cast<int>(i)), "Remove item") + "</article>";
    }
    if (items.empty()) cart = "<p>Your cart is empty.</p>";
    else {
        try {
            const auto order = state.orders.quote(actor, clock().now());
            for (const auto& supplier : order.suppliers) {
                Money sum = 0;
                for (int i : supplier.bookings) sum += order.bookings.at(i).quote.total();
                cart += "<p><strong>" + escape(supplierName(state, supplier.business)) + "</strong> · " +
                    escape(supplier.pickup) + " · " + bdt(sum) + "</p>";
            }
            cart += postForm(csrf, "checkout", {}, "Place full order");
        } catch (const std::invalid_argument& problem) {
            cart += "<p class=\"feedback\">" + escape(problem.what()) + "</p>";
        }
    }
    std::string orders;
    for (const auto& [id, order] : state.orders.allOrders()) {
        if (order.customer != actor.id()) continue;
        orders += "<p><strong>Order #" + std::to_string(id) + "</strong> · " + escape(formatTime(order.placedAt)) + "</p>";
    }
    std::string bookings;
    for (const auto& [id, booking] : state.bookings.all()) {
        if (booking.customer != actor.id()) continue;
        const auto identifier = hidden("booking", id);
        std::string actions;
        if (booking.status == BookingStatus::PENDING_APPROVAL || booking.status == BookingStatus::CONFIRMED)
            actions += postForm(csrf, "cancel", identifier, "Cancel booking");
        if (state.changes.canExtend(booking, clock().now()))
            actions += postForm(csrf, "extension", identifier + input("extra", "Extra hours or days in original billing unit",
                "number", "1", true, "min=\"1\" max=\"365\""), "Request extension");
        if (booking.status == BookingStatus::COMPLETED)
            actions += postForm(csrf, "dispute", identifier + input("reason", "Return dispute reason"), "Report dispute");
        bookings += "<article class=\"card\">" + bookingSummary(state, booking) + actions + "</article>";
    }
    return intro + section("Cart", cart, "cart") +
        section("My bookings", orders + (bookings.empty() ? "<p>You have no bookings yet.</p>" : bookings), "bookings") +
        inbox(state, actor, csrf);
}

inline std::string customerAction(Project& project, const Account& actor, const std::string& action, const Fields& form) {
    auto& state = project.state;
    const auto now = clock().now();
    if (action == "add-cart") {
        const auto& listing = state.inventory.get(form.number("listing"));
        if (!state.businesses.visible(listing.owner)) throw std::invalid_argument("The supplying business is unavailable");
        // Store the chosen billing unit and extras so checkout can rebuild the price.
        state.orders.add(actor, window(form, now), listing.id, selectedServices(listing, form));
        return "Equipment added to your cart.";
    }
    if (action == "remove-cart") {
        state.orders.remove(actor, form.number("index", 0));
        return "Item removed from your cart.";
    }
    if (action == "checkout")
        return "Order #" + std::to_string(state.orders.submit(actor, now)) + " placed.";
    if (action == "cancel") {
        state.changes.cancel(actor, form.number("booking"), now);
        return "Booking cancelled.";
    }
    if (action == "extension") {
        state.changes.requestExtension(actor, form.number("booking"), form.number("extra", 1, 365), now);
        return "Extension requested.";
    }
    if (action == "dispute") {
        state.settlement.openDispute(actor, form.number("booking"), form.text("reason"));
        return "Dispute sent to the platform administrator.";
    }
    throw WebError(403, "This action is unavailable from the customer dashboard.");
}

} // namespace renthub::web
