#pragma once
#include "Customer.hpp"

namespace renthub::web {

inline std::string pricingFields(const EquipmentListing* current = nullptr) {
    return input("hourly", "Hourly rate (BDT)", "number", current ? decimal(current->hourly) : "", true,
            "step=\"0.01\" min=\"0.01\"") +
        input("daily", "Daily rate (BDT)", "number", current ? decimal(current->daily) : "", true,
            "step=\"0.01\" min=\"0.01\"") +
        input("deposit", "Deposit per unit (BDT)", "number", current ? decimal(current->deposit) : "0.00",
            true, "step=\"0.01\" min=\"0\"") +
        checkbox("instant", "Instant confirmation for this listing", current && current->instant);
}

inline std::string branchField(const RentHubState& state, const Account& owner, int current = 0) {
    auto body = "<label>Pickup branch<select name=\"branch\">" + option("0", "Registered business address", current == 0);
    for (const auto& [id, branch] : state.catalog.allBranches())
        if (branch.owner == owner.id()) body += option(std::to_string(id), branch.name, current == id);
    return body + "</select></label>";
}

inline std::string catalogFields(const RentHubState& state, const Account& owner, const CatalogDetails& current) {
    return branchField(state, owner, current.branch) +
        categories(std::to_string(static_cast<int>(current.category)), false) +
        input("description", "Equipment description", "text", current.description, false, "maxlength=\"240\"");
}

inline std::string billingHistory(const RentHubState& state, const std::string& actor = {}) {
    std::string result;
    for (const auto& [id, invoice] : state.billing.subscriptionPayments()) {
        if (!actor.empty() && actor != invoice.owner) continue;
        result += "<p>" + link("/invoice?id=" + std::to_string(id), "Download invoice SI-" + std::to_string(id))
            + " · " + escape(invoice.owner) + " · " + bdt(invoice.payment.amount) + "</p>";
    }
    return result;
}

inline std::string businessProfile(const RentHubState& state, const Account& owner, const std::string& csrf) {
    const auto* application = state.businesses.findApplication(owner.id());
    const auto approved = application && application->status == Admission::APPROVED;
    auto body = platformFee();
    if (application)
        body += "<p><strong>" + escape(application->name) + "</strong> " + badge(admissionName(application->status)) +
            "</p><p>" + escape(application->address) + "</p><p>" + escape(application->note) + "</p>";
    if (!approved && (!application || application->status != Admission::PENDING)) {
        body += postForm(csrf, "apply", input("name", "Business name", "text", application ? application->name : "") +
            input("address", "Business address", "text", application ? application->address : ""), "Submit business application");
    }
    if (!approved) {
        if (application && application->status == Admission::PENDING)
            body += "<p>Your account is awaiting admin approval. You can list equipment once approved.</p>";
        return section("Business application", body, "business");
    }

    const auto* profile = state.catalog.storefront(owner.id());
    const auto mode = profile ? std::to_string(static_cast<int>(profile->mode)) : "0";
    body += postForm(csrf, "storefront", input("description", "Storefront description", "text",
        profile ? profile->description : "", false) +
        select("mode", "Booking confirmation", {{"0","Per listing"},{"1","Manual"},{"2","Instant"}}, mode),
        "Save storefront");
    body += "<h3>Pickup branches</h3>";
    for (const auto& [id, branch] : state.catalog.allBranches())
        if (branch.owner == owner.id())
            body += details(branch.name, postForm(csrf, "branch", hidden("branch", id) +
                input("name", "Branch name", "text", branch.name) + input("address", "Pickup address", "text", branch.address),
                "Save branch"));
    body += postForm(csrf, "branch", hidden("branch", 0) + input("name", "New branch name") +
        input("address", "Pickup address"), "Add branch");

    if (state.businesses.storefrontPause(owner.id()))
        body += "<p class=\"feedback\">Your storefront is paused. Existing bookings remain accessible.</p>";
    body += billingHistory(state, owner.id());
    return section("Business profile", body, "business");
}

inline std::string ownerInventory(const RentHubState& state, const Account& owner, const std::string& csrf) {
    std::string result;
    if (state.businesses.visible(owner.id())) {
        auto fields = input("name", "Equipment name") +
            input("stock", "Physical units", "number", "1", true, "min=\"1\" max=\"1000\"") +
            pricingFields() + catalogFields(state, owner, {0, EquipmentCategory::CAMERA, {}});
        result = details("Add an equipment listing", postForm(csrf, "add-listing", fields, "Create listing"));
    }
    for (const auto& [id, item] : state.inventory.all()) {
        if (item.owner != owner.id()) continue;
        const auto listing = hidden("listing", id);
        auto panel = postForm(csrf, "pricing", listing + pricingFields(&item), "Save rates") +
            postForm(csrf, "catalog", listing + catalogFields(state, owner, item.catalog), "Save catalog details") +
            postForm(csrf, "service", listing + input("name", "Optional service name") +
                input("fee", "Service price (BDT)", "number", "", true, "step=\"0.01\" min=\"0\""), "Save optional service") +
            postForm(csrf, "stock", listing + input("stock", "Units to add", "number", "1", true, "min=\"1\" max=\"1000\""), "Add physical units");
        panel += "<form class=\"controls\" method=\"get\" action=\"/passport\">" + listing +
            input("unit", "Unit number", "number", "1", true, "min=\"1\"") + submit("View Unit Passport") + "</form>";
        panel += postForm(csrf, "unit-status", listing + input("unit", "Unit number", "number", "1", true, "min=\"1\"") +
            select("ready", "Stock action", {{"0","Mark unavailable"},{"1","Restore availability"}}) +
            input("note", "Condition or reason"), "Update unit availability");
        panel += postForm(csrf, "repair", listing + input("unit", "Unit number", "number", "1", true, "min=\"1\"") +
            input("note", "Repair and condition notes"), "Record completed repair");
        panel += details("Record offline rental", postForm(csrf, "offline", listing +
            select("scheduled", "Pickup", {{"1","Schedule pickup"},{"0","Hand over now"}}) +
            dateControls({}, "hour", "1", "1", false) +
            input("name", "Walk-in customer or external reference") +
            input("note", "Handover checklist for immediate pickup", "text", {}, false), "Record offline rental"));
        result += details(item.name + " · " + std::to_string(item.stock) + " physical units", panel);
    }
    return section("Inventory", result, "inventory");
}

inline std::string ownerBookings(Project& project, const Account& owner, const std::string& csrf) {
    auto& state = project.state;
    std::string bookings;
    for (const auto& [id, booking] : state.bookings.all()) {
        if (booking.owner != owner.id()) continue;
        const auto tag = hidden("booking", id);
        std::string actions;
        if (booking.status == BookingStatus::PENDING_APPROVAL)
            actions += postForm(csrf, "decision", tag + select("approve", "Decision", {{"1","Approve"},{"0","Reject"}}), "Save decision");
        if (state.billing.payable(booking) && state.billing.outstanding(booking))
            actions += postForm(csrf, "payment", tag + input("reference", "Payment reference"), "Record direct payment");
        if (booking.status == BookingStatus::CONFIRMED) {
            const auto identification = booking.offline() ? "" : input("identification", "Identification reference checked", "password");
            actions += postForm(csrf, "handover", tag + identification +
                input("note", "Handover checklist · equipment and accessories"), "Record handover");
            if (booking.offline()) actions += postForm(csrf, "cancel-offline", tag, "Cancel offline rental");
        }
        if (booking.status == BookingStatus::CHECKED_OUT) {
            actions += postForm(csrf, "return", tag + input("note", "Return checklist · units and accessories"), "Record return");
            if (state.orders.supplierFor(id))
                actions += postForm(csrf, "supplier-return", tag + input("note", "Checklist for all returned items"), "Record supplier return");
        }
        if (booking.status == BookingStatus::RETURNED) {
            for (int unit : booking.units)
                actions += postForm(csrf, "inspect", tag + hidden("unit", unit) +
                    select("passed", "Inspection result for unit " + std::to_string(unit), {{"1","Passed"},{"0","Damaged"}}) +
                    input("note", "Inspection notes"), "Save inspection");
        }
        const auto extension = state.changes.allExtensions().find(id);
        if (extension != state.changes.allExtensions().end() && extension->second.status == ExtensionStatus::PENDING)
            actions += postForm(csrf, "extension-decision", tag +
                select("approve", "Extension decision", {{"1","Approve"},{"0","Decline"}}), "Review extension");
        if (state.billing.refundDue(booking))
            actions += postForm(csrf, "refund", tag + input("reference", "Refund reference"), "Record refund");
        if (booking.status == BookingStatus::COMPLETED && !booking.offline()) {
            if (auto existing = state.settlement.allSettlements().find(id); existing != state.settlement.allSettlements().end()) {
                actions += "<p>Deposit returned " + bdt(existing->second.amounts.depositReturn) +
                    " · Late fee " + bdt(existing->second.amounts.lateFee) + "</p>";
            } else {
                const auto amounts = state.settlement.amounts(booking);
                actions += "<p>Deposit to return " + bdt(amounts.depositReturn) +
                    " · Late fee " + bdt(amounts.lateFee) + " · Balance due " + bdt(amounts.balanceDue) + "</p>" +
                    postForm(csrf, "settle", tag + input("reference", "Settlement transfer reference", "text", {},
                        amounts.depositReturn || amounts.balanceDue), "Record settlement");
            }
            actions += postForm(csrf, "dispute", tag + input("reason", "Return dispute reason"), "Report return dispute");
        }
        bookings += "<article class=\"card\">" + bookingSummary(state, booking) +
            (actions.empty() ? "" : details("Manage booking #" + std::to_string(id), actions)) + "</article>";
    }
    return section("Bookings and fulfillment", bookings.empty() ? "<p>No bookings yet.</p>" : bookings, "bookings");
}

inline std::string availabilityContent(const RentHubState& state, const std::string& owner = {}) {
    const auto review = state.availability.review(clock().now(), owner);
    std::string body = "<p>" + std::to_string(review.reservations) + " active reservations · " +
        std::to_string(review.issues.size()) + " flagged</p>";
    if (owner.empty() && state.availability.lastCheck()) {
        const auto record = *state.availability.lastCheck();
        body += "<p>Last daily check · " + escape(formatTime(record.at)) + " · " + std::to_string(record.expiredHolds) +
            " expired holds released · " + std::to_string(record.flagged) + " flagged at the time of the check</p>";
    }
    for (const auto& item : review.issues) {
        body += "<p>Booking #" + std::to_string(item.booking) + " needs an availability review.</p>";
    }
    return section("Availability review", body, "availability");
}

inline std::string ownerDashboard(Project& project, const Account& owner, const std::string& csrf) {
    auto& state = project.state;
    if (!state.businesses.approved(owner.id()))
        return "<h1>Your rental business</h1>" + businessProfile(state, owner, csrf) + inbox(state, owner, csrf);
    return "<h1>Your rental business</h1><nav class=\"tabs\">" + link("#inventory", "Inventory") +
        link("#business", "Business") + link("#bookings", "Bookings") + link("#notifications", "Notifications") + "</nav>" +
        ownerInventory(state, owner, csrf) + businessProfile(state, owner, csrf) + ownerBookings(project, owner, csrf) +
        section("Late return policy", postForm(csrf, "late-fee", input("rate", "Fee per started hour (BDT)", "number",
            decimal(state.settlement.rate(owner.id())), true, "step=\"0.01\" min=\"0\""), "Save policy")) +
        availabilityContent(state, owner.id()) + inbox(state, owner, csrf);
}

inline std::string ownerAction(Project& project, const Account& actor, const std::string& action, const Fields& form) {
    auto& state = project.state;
    // Proxy - Calls through rentals go to ProtectedRentalOperations. Other actions such as
    // recording a payment have separate checks in the handler and billing service.
    RentalOperations& rentals = project.operations;
    const auto now = clock().now();
    const auto listingId = [&] { return form.number("listing"); };
    const auto bookingId = [&] { return form.number("booking"); };
    const auto unit = [&] { return form.number("unit", 1, 1000); };
    const auto price = [&] { return ListingPricing{form.money("hourly", false), form.money("daily", false),
        form.money("deposit"), form.checked("instant")}; };
    const auto catalog = [&] { return CatalogDetails{form.number("branch", 0),
        static_cast<EquipmentCategory>(form.number("category", action == "add-listing" ? 1 : 0, 6)), form.text("description", false)}; };

    if (action == "apply") {
        state.businesses.submitApplication(actor, form.text("name"), form.text("address"));
        return "Business submitted for admin approval.";
    }
    if (!state.businesses.approved(actor.id()))
        throw WebError(403, "Your business needs admin approval first.");
    if (action == "branch") state.catalog.saveBranch(actor, form.number("branch", 0), form.text("name"), form.text("address"), now);
    else if (action == "storefront") state.catalog.updateProfile(actor,
        {form.text("description", false), static_cast<ConfirmationMode>(form.number("mode", 0, 2))});
    else if (action == "add-listing") {
        EquipmentListing item{};
        item.name = form.text("name", true, 120);
        item.stock = form.number("stock", 1, 1000);
        applyPricing(item, price());
        auto info = catalog();
        const int id = rentals.addEquipment(actor, std::move(item));
        rentals.updateCatalog(actor, id, std::move(info));
        return "Listing published. Customers can now find it in the marketplace.";
    } else if (action == "pricing") rentals.updatePricing(actor, listingId(), price());
    else if (action == "catalog") rentals.updateCatalog(actor, listingId(), catalog());
    else if (action == "service") {
        rentals.configureService(actor, listingId(), {form.text("name"), form.money("fee")});
    } else if (action == "stock") rentals.addStock(actor, listingId(), form.number("stock", 1, 1000));
    else if (action == "unit-status") rentals.changeUnitAvailability(actor, listingId(), unit(),
        form.number("ready", 0, 1) == 1, form.text("note"));
    else if (action == "repair") rentals.completeService(actor, listingId(), unit(), form.text("note"));
    // The proxy checks the booking owner before review. Observer delivers the resulting decision.
    else if (action == "decision") rentals.reviewBooking(actor, bookingId(), form.number("approve", 0, 1) == 1);
    else if (action == "extension-decision") rentals.reviewExtension(actor, bookingId(), form.number("approve", 0, 1) == 1);
    else if (action == "handover") rentals.handOver(actor, bookingId(), form.text("identification", false, 80), form.text("note"));
    else if (action == "return") rentals.recordReturn(actor, bookingId(), form.text("note"));
    else if (action == "supplier-return") rentals.recordSupplierReturn(actor, bookingId(), form.text("note"));
    else if (action == "inspect") rentals.inspect(actor, bookingId(), unit(), form.number("passed", 0, 1) == 1, form.text("note"));
    else if (action == "cancel-offline") rentals.cancelOffline(actor, bookingId());
    else if (action == "refund") rentals.recordRefund(actor, bookingId(), form.text("reference"));
    else if (action == "settle") rentals.recordSettlement(actor, bookingId(), form.text("reference", false));
    else if (action == "late-fee") state.settlement.setRate(actor, form.money("rate"));
    else if (action == "dispute") state.settlement.openDispute(actor, bookingId(), form.text("reason"));
    else if (action == "payment") {
        const auto& booking = state.bookings.get(bookingId());
        if (booking.owner != actor.id()) throw WebError(403, "The booking belongs to another business.");
        state.billing.recordRentalGroup(actor, state.orders.paymentGroup(booking.id), form.text("reference"));
    } else if (action == "offline") {
        const bool scheduled = form.number("scheduled", 0, 1) == 1;
        const auto period = window(form, now, scheduled);
        rentals.recordOffline(actor, listingId(), {scheduled ? std::optional(period.pickup) : std::nullopt,
            std::chrono::hours{period.hours()}, period.quantity, form.text("name"), form.text("note", !scheduled)});
    } else {
        throw WebError(403, "This action is unavailable from the business dashboard.");
    }
    return "Changes saved.";
}

} // namespace renthub::web
