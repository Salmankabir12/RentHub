#include "access/RentalApplicationService.hpp"
#include "access/ProtectedRentalOperations.hpp"
#include "storage/RentHubState.hpp"
#include "storage/RentHubDatabase.hpp"
#include "storage/DatabaseRecovery.hpp"
#include <iostream>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <filesystem>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {
std::string line(const char* prompt, bool required = true) {
    std::cout << prompt;
    std::string value;
    if (!std::getline(std::cin, value)) throw std::runtime_error("Input closed");
    if (required && value.empty()) throw std::invalid_argument("Value required");
    return value;
}

class HiddenInput {
#ifdef _WIN32
    HANDLE console = GetStdHandle(STD_INPUT_HANDLE);
    DWORD originalMode{};
    bool active = false;
public:
    HiddenInput() {
        if (!GetConsoleMode(console, &originalMode)) return;
        if (!SetConsoleMode(console, originalMode & ~ENABLE_ECHO_INPUT))
            throw std::runtime_error("Could not hide password input");
        active = true;
    }
    ~HiddenInput() {
        if (active) SetConsoleMode(console, originalMode);
    }
#else
    termios originalMode{};
    bool active = false;
public:
    HiddenInput() {
        if (!isatty(STDIN_FILENO)) return;
        if (tcgetattr(STDIN_FILENO, &originalMode) != 0)
            throw std::runtime_error("Could not read terminal settings");
        auto mode = originalMode;
        mode.c_lflag &= ~(ECHO | ECHONL | ISIG);
        if (tcsetattr(STDIN_FILENO, TCSANOW, &mode) != 0)
            throw std::runtime_error("Could not hide password input");
        active = true;
    }
    ~HiddenInput() {
        if (active) tcsetattr(STDIN_FILENO, TCSANOW, &originalMode);
    }
#endif

    std::string read(const char* prompt) const {
        std::cout << prompt;
        std::string value;
        const bool success = static_cast<bool>(std::getline(std::cin, value));
        if (active) std::cout << '\n';
        if (!success || value.find('\x03') != std::string::npos)
            throw std::invalid_argument("Password entry cancelled");
        return value;
    }
};

std::string passwordInput(bool confirm = false) {
    const HiddenInput input;
    auto value = input.read(confirm ? "Choose a password (12-128 bytes): " : "Password: ");
    if (confirm && value != input.read("Confirm password: "))
        throw std::invalid_argument("Passwords do not match");
    return value;
}

CustomerProfile customerProfile() {
    return {line("Full name: "), line("Phone: "), line("Address: "),
        line("Identification reference: ")};
}

int number(const char* prompt, int min = 0, int max = 1000000) {
    const auto text = line(prompt);
    std::size_t used = 0;
    const int value = std::stoi(text, &used);
    if (used != text.size() || value < min || value > max)
        throw std::invalid_argument("Invalid number");
    return value;
}

void amount(const char* label, Money value) {
    std::cout << label << ' ' << bdt(value) << '\n';
}

ListingPricing pricing() {
    const auto hourly = number("Hourly rate (BDT): ", 1);
    const auto daily = number("Daily rate (BDT): ", 1);
    const auto deposit = number("Deposit per unit (BDT): ");
    const bool instant = number("Booking mode (1 instant, 0 manual): ", 0, 1) == 1;
    return {Money(hourly) * 100, Money(daily) * 100, Money(deposit) * 100, instant};
}

void displayListing(const EquipmentListing& listing, const std::string& business) {
    std::cout << listing.id << " | " << listing.name << " | " << business << " | Stock: " << listing.stock << '\n';
    amount("Hourly:", listing.hourly);
    amount("Daily:", listing.daily);
    amount("Deposit:", listing.deposit);
}

void displayCatalogDetails(const EquipmentCatalog& catalog, const EquipmentListing& listing) {
    std::cout << "Category: " << categoryName(listing.catalog.category);
    const auto pickup = catalog.pickupLocation(listing);
    if (!pickup.empty()) std::cout << " | Pickup: " << pickup;
    std::cout << '\n';
    if (!listing.catalog.description.empty()) std::cout << listing.catalog.description << '\n';
}

void showEquipment(const RentHubState& state, const std::string& owner = "") {
    for (const auto& [id, listing] : state.inventory.all()) {
        if (!owner.empty() && listing.owner != owner) continue;
        displayListing(listing, listing.owner);
        displayCatalogDetails(state.catalog, listing);
    }
}

bool showPublicEquipment(const RentHubState& state, const CatalogFilter& filter = {}) {
    const auto now = RentalTimePolicy::instance().now();
    const auto matches = state.catalog.search(filter, now);
    for (const auto& match : matches) {
        const auto& listing = *match.listing;
        displayListing(listing, state.businesses.findApplication(listing.owner)->name);
        displayCatalogDetails(state.catalog, listing);
        const auto* profile = state.catalog.storefront(listing.owner);
        if (profile && !profile->description.empty()) std::cout << "Business: " << profile->description << '\n';
        std::cout << (filter.period ? "Available for your dates: " : "Available now: ")
                  << match.available << '\n';
    }
    if (matches.empty()) {
        if (filter.keyword.empty() && filter.business.empty() && filter.location.empty() && !filter.category && !filter.period)
            std::cout << "No equipment is currently listed by active businesses.\n";
        else
            std::cout << "No equipment matches the search. Try widening the filters or changing the dates.\n";
    }
    return !matches.empty();
}

void showCategories() {
    for (int i = 1; i <= static_cast<int>(EquipmentCategory::COMPUTER_ACCESSORIES); ++i)
        std::cout << i << ". " << categoryName(static_cast<EquipmentCategory>(i)) << '\n';
}

// Strategy - Choose one billing rule for the customer's rental window. Both objects are static
// because the returned window keeps a reference after this function returns.
RentalWindow readRentalWindow(bool scheduled = true) {
    static const HourlyBilling hourly;
    static const DailyBilling daily;
    const auto mode = number("Billing (1 hourly, 2 daily): ", 1, 2);
    const auto periods = number("Periods: ", 1, 365);
    const auto quantity = number("Quantity: ", 1, 1000);
    // Singleton - Use the same Bangladesh pickup rules as the browser.
    const auto& policy = RentalTimePolicy::instance();
    const auto pickup = scheduled ? parsePickup(line("Pickup (YYYY-MM-DD HH:00, Bangladesh time): ")) : policy.now();
    if (scheduled) policy.requireFuture(pickup, policy.now());
    const Billing& billing = mode == 1 ? static_cast<const Billing&>(hourly) : static_cast<const Billing&>(daily);
    return {periods, quantity, billing, pickup};
}

void searchCatalog(const RentHubState& state) {
    CatalogFilter filter;
    filter.keyword = line("Equipment keyword (Enter for all): ", false);
    filter.business = line("Business name or identifier (Enter for all): ", false);
    showCategories();
    const auto category = number("Category number (0 for all): ", 0, static_cast<int>(EquipmentCategory::COMPUTER_ACCESSORIES));
    if (category) filter.category = static_cast<EquipmentCategory>(category);
    filter.location = line("Pickup area or address (Enter for all): ", false);
    if (number("Filter by rental dates (1 yes, 0 no): ", 0, 1)) {
        const auto window = readRentalWindow();
        filter.period = CatalogPeriod{window.pickup, window.end(), window.quantity};
    }
    showPublicEquipment(state, filter);
}

void showBookings(const BookingService& bookings, const std::string& customer = "", const std::string& owner = "") {
    for (const auto& [id, booking] : bookings.all()) {
        if ((!customer.empty() && booking.customer != customer) || (!owner.empty() && booking.owner != owner))
            continue;
        std::cout << id << " | " << booking.equipment << " | "
            << (booking.offline() ? booking.offlineCustomer + " (offline)" : booking.customer)
            << " | " << bookingStatusName(booking.status) << " | "
            << formatTime(booking.quote.pickup) << " - " << formatTime(booking.quote.ends);
        if (booking.status == BookingStatus::CHECKED_OUT && booking.quote.ends <= RentalTimePolicy::instance().now())
            std::cout << " | Overdue";
        if (!booking.units.empty()) {
            std::cout << " | Units:";
            for (int unit : booking.units) std::cout << ' ' << booking.listing << '-' << unit;
        }
        if (!booking.pickupLocation.empty()) std::cout << " | Pickup at " << booking.pickupLocation;
        std::cout << '\n';
    }
}

// Observer - Show just this account's notifications and mark a chosen event read for that recipient.
void showNotices(NotificationSubscriber& subscriber, const std::string& who) {
    for (const auto& notice : subscriber.records) {
        if (notice.recipient != who) continue;
        std::cout << notice.key << " | ";
        if (notice.booking) std::cout << "Booking " << notice.booking << " | ";
        std::cout << notice.text << " | " << (notice.read ? "Read" : "Unread") << '\n';
    }
    const auto key = number("Event number to mark read (0 back): ");
    if (key) subscriber.markRead(key, who);
}

// Factory Method - Selecting a saved invoice sends its ID to BillingRecords::printInvoice().
void showInvoices(const Account& actor, const BillingRecords& billing) {
    for (const auto& [id, record] : billing.subscriptionPayments()) {
        if (actor.role() == Role::PLATFORM_ADMINISTRATOR || record.owner == actor.id())
            std::cout << id << " | " << record.owner << " | " << bdt(record.payment.amount) << '\n';
    }
    const auto id = number("Invoice number (0 back): ");
    if (id != 0) billing.printInvoice(actor, id, std::cout);
}

enum class QuoteAction { CHECK, BOOK, ADD_TO_CART };

void quoteRental(RentHubState& state, const Account& account, QuoteAction action, std::string& feedback) {
    const auto* details = state.access.findDetails(account.id());
    if (action != QuoteAction::CHECK && (!details || !details->profile.complete()))
        throw std::invalid_argument("Complete your customer details before renting");
    if (action != QuoteAction::CHECK) state.access.requireNewBooking(account.id());
    if (!showPublicEquipment(state)) return;
    const auto& listing = state.inventory.get(number("Listing number: ", 1));
    if (!state.businesses.visible(listing.owner))
        throw std::invalid_argument("This business is unavailable");
    // Strategy - The window's end time drives the stock check even when no price is requested.
    const auto window = readRentalWindow();
    const auto available = state.fulfillment.available(listing.id, window.pickup, window.end());
    std::cout << "Available quantity: " << available << '\n';
    if (window.quantity > available) throw std::invalid_argument("Insufficient availability");
    if (action == QuoteAction::CHECK) return;

    std::vector<OptionalService> selected;
    for (const auto& service : listing.services) {
        amount(service.name.c_str(), service.price);
        if (number("Add service (1 yes, 0 no): ", 0, 1)) selected.push_back(service);
    }
    // Decorator - Each selected extra wraps the rental charge calculated with the chosen strategy.
    auto quote = RentalQuoteService{}.calculate(window, listing.hourly, listing.daily, listing.deposit, selected);
    quote.lateFeePerHour = state.settlement.rate(listing.owner);
    std::cout << "Pickup: " << formatTime(quote.pickup) << "\nReturn: " << formatTime(quote.ends) << '\n';
    std::cout << "Pickup location: " << state.catalog.pickupLocation(listing) << '\n';
    amount("Base rental charge:", quote.base);
    amount("Rental charge:", quote.rental);
    amount("Security deposit:", quote.deposit);
    amount("Late fee per started hour for the booking:", quote.lateFeePerHour);
    amount("Total payable:", quote.total());
    if (action == QuoteAction::ADD_TO_CART) {
        if (number("Add to cart (1 yes, 0 no): ", 0, 1)) {
            state.orders.add(account, window, listing.id, selected);
            feedback = "Item added to your cart.";
        }
        return;
    }
    if (number("Submit booking (1 yes, 0 no): ", 0, 1)) {
        const auto& saved = state.fulfillment.reserve(account, listing.id, window.quantity, quote,
            state.catalog.pickupLocation(listing), state.catalog.confirmationOverride(listing.owner));
        feedback = "Booking number: " + std::to_string(saved.id);
    }
}

void showCustomerChanges(const RentHubState& state, const Account& customer) {
    const auto now = RentalTimePolicy::instance().now();
    for (const auto& [id, booking] : state.bookings.all()) {
        if (booking.customer != customer.id()) continue;
        const auto request = state.changes.allExtensions().find(id);
        if (request != state.changes.allExtensions().end()) {
            const auto& entry = request->second;
            std::cout << "Booking " << id << " | Extension: ";
            switch (entry.status) {
                case ExtensionStatus::PENDING:
                    std::cout << (state.changes.canExtend(booking, now) ? "Pending review" : "Closed");
                    break;
                case ExtensionStatus::APPROVED: std::cout << "Approved"; break;
                case ExtensionStatus::REJECTED: std::cout << "Declined"; break;
            }
            std::cout << " | " << formatTime(entry.ends) << " | " << bdt(entry.charge) << '\n';
        }
        const auto due = state.billing.refundDue(booking);
        if (due) std::cout << "Booking " << id << " | Refund due: " << bdt(due) << '\n';
    }
}

void showReturnSettlement(const RentHubState& state, const Booking& booking) {
    const auto amounts = state.settlement.amounts(booking);
    amount("Late fee:", amounts.lateFee);
    amount("Deposit to return:", amounts.depositReturn);
    amount("Extra late-fee balance:", amounts.balanceDue);

    const auto dispute = state.settlement.allDisputes().find(booking.id);
    if (dispute != state.settlement.allDisputes().end()) {
        std::cout << "Dispute from " << dispute->second.filedBy << ": " << dispute->second.reason << '\n';
        if (dispute->second.open()) std::cout << "Settlement paused pending administrator review.\n";
        else std::cout << "Administrator decision: " << dispute->second.decision << '\n';
    }

    const auto recorded = state.settlement.allSettlements().find(booking.id);
    if (recorded != state.settlement.allSettlements().end()) {
        std::cout << "Settlement recorded " << formatTime(recorded->second.recordedAt) << " (Bangladesh time).\n";
        if (!recorded->second.reference.empty())
            std::cout << "Settlement reference: " << recorded->second.reference << '\n';
    } else {
        std::cout << "Settlement has not been recorded.\n";
    }
}

void showRentalReceipt(const RentHubState& state, const Account& account, int id) {
    const auto& booking = state.bookings.get(id);
    // Factory Method - Reuse the same receipt creator as the website, writing to the terminal.
    state.billing.printReceipt(account, booking, std::cout);
    if (booking.status == BookingStatus::COMPLETED) showReturnSettlement(state, booking);
}

void showCart(RentHubState& state, const Account& account, std::string& feedback) {
    const auto& cart = state.orders.cart(account.id());
    if (cart.empty()) {
        std::cout << "Your cart is empty. Use Add to order cart to select equipment.\n";
        return;
    }
    for (std::size_t i = 0; i < cart.size(); ++i) {
        const auto& item = cart[i];
        const auto& listing = state.inventory.get(item.listing);
        std::cout << i + 1 << " | " << listing.name << " x " << item.quantity
            << " | Pickup " << formatTime(item.pickup) << " | " << item.periods
            << (item.hoursPerPeriod == 1 ? " hour(s)" : " day(s)") << '\n';
    }
    const auto choice = number("1 Review checkout, 2 Remove item, 0 Back: ", 0, 2);
    if (!choice) return;
    if (choice == 2) {
        const auto index = number("Cart item number: ", 1, static_cast<int>(cart.size()));
        state.orders.remove(account, index - 1);
        feedback = "Item removed.";
        return;
    }

    const auto& clock = RentalTimePolicy::instance();
    const auto quote = state.orders.quote(account, clock.now());
    for (const auto& supplier : quote.suppliers) {
        const auto& first = quote.bookings.at(supplier.bookings.front());
        std::cout << supplier.business << " | " << supplier.pickup << " | " << bookingStatusName(first.status)
            << " | " << formatTime(first.quote.pickup) << " to " << formatTime(first.quote.ends) << '\n';
        Money total = 0;
        for (int index : supplier.bookings) {
            const auto& item = quote.bookings.at(index);
            total += item.quote.total();
            std::cout << "  " << item.equipment << " x " << item.quantity << " | Rental " << bdt(item.quote.rental)
                << " | Deposit " << bdt(item.quote.deposit) << " | Late fee per started hour "
                << bdt(item.quote.lateFeePerHour) << '\n';
        }
        amount("Pay this business directly:", total);
    }
    if (number("Place the full order (1 yes, 0 no): ", 0, 1)) {
        const auto order = state.orders.submit(account, clock.now());
        feedback = "Order #" + std::to_string(order) + " placed.";
    }
}

void showOrders(const RentHubState& state, const Account& account) {
    bool found = false;
    for (const auto& [id, order] : state.orders.allOrders()) {
        if (order.customer != account.id()) continue;
        found = true;
        std::cout << "Order #" << id << " | " << formatTime(order.placedAt) << " (Bangladesh time)\n";
        for (const auto& supplier : order.suppliers) {
            std::cout << "  " << supplier.business << " | " << supplier.pickup << '\n';
            Money due = 0;
            for (int booking : supplier.bookings) {
                const auto& item = state.bookings.get(booking);
                std::cout << "    Booking " << booking << " | " << item.equipment << " x " << item.quantity
                    << " | " << bookingStatusName(item.status) << " | " << formatTime(item.quote.pickup)
                    << " to " << formatTime(item.quote.ends) << '\n';
                if (state.billing.payable(item)) due += state.billing.outstanding(item);
            }
            if (due) amount("  Outstanding with this business:", due);
        }
    }
    if (!found) std::cout << "No customer orders yet.\n";
}

bool customerMenu(RentHubState& state, const Account& account, std::string& feedback) {
    const auto choice = number("\nCustomer\n1. Browse equipment\n2. Check availability\n3. Request rental"
        "\n4. My bookings\n5. Notifications\n6. Open rental receipt"
        "\n7. Cancel booking\n8. Request extension\n9. View return settlement"
        "\n10. Report return dispute\n11. Search equipment catalog\n12. Add to order cart"
        "\n13. View or check out cart\n14. My orders\n0. Back\nChoice: ", 0, 14);
    state.availability.runIfDue(RentalTimePolicy::instance().now());
    switch (choice) {
        case 0: return false;
        case 1: showPublicEquipment(state); break;
        case 2: quoteRental(state, account, QuoteAction::CHECK, feedback); break;
        case 3: quoteRental(state, account, QuoteAction::BOOK, feedback); break;
        case 4:
            showBookings(state.bookings, account.id());
            showCustomerChanges(state, account);
            break;
        case 5: showNotices(state.notifications, account.id()); break;
        case 6:
            showRentalReceipt(state, account, number("Booking number: ", 1));
            break;
        case 7: {
            showBookings(state.bookings, account.id());
            const auto id = number("Booking number: ", 1);
            if (number("Cancel booking (1 yes, 0 no): ", 0, 1)) {
                state.changes.cancel(account, id, RentalTimePolicy::instance().now());
                feedback = "Booking cancelled.";
            }
            break;
        }
        case 8: {
            showBookings(state.bookings, account.id());
            const auto id = number("Booking number: ", 1);
            const auto extra = number("Extra periods in the booking's original hours or days: ", 1, 365);
            const auto& clock = RentalTimePolicy::instance();
            const auto quote = state.changes.quoteExtension(account, id, extra, clock.now());
            std::cout << "Proposed return: " << formatTime(quote.ends) << " (Bangladesh time).\n";
            amount("Extra rental charge:", quote.rental);
            if (number("Send extension request (1 yes, 0 no): ", 0, 1)) {
                state.changes.requestExtension(account, id, extra, clock.now());
                feedback = "Extension sent for owner approval. Your original return time still applies.";
            }
            break;
        }
        case 9: {
            showBookings(state.bookings, account.id());
            const auto& booking = state.settlement.participantBooking(account, number("Booking number: ", 1));
            showReturnSettlement(state, booking);
            break;
        }
        case 10: {
            showBookings(state.bookings, account.id());
            const auto id = number("Booking number: ", 1);
            state.settlement.openDispute(account, id, line("Reason for the dispute: "));
            feedback = "Dispute reported for administrator review.";
            break;
        }
        case 11: searchCatalog(state); break;
        case 12: quoteRental(state, account, QuoteAction::ADD_TO_CART, feedback); break;
        case 13: showCart(state, account, feedback); break;
        case 14: showOrders(state, account); break;
    }
    return true;
}

void showPlatformFee() {
    std::cout << "Platform fee: " << bdt(BusinessSubscriptions::monthlyFee) << " per month.\n";
}

void showBusinessStatus(const BusinessSubscriptions& businesses, const Account& owner) {
    const auto* application = businesses.findApplication(owner.id());
    if (!application) {
        std::cout << "No business application submitted.\n";
        return;
    }
    std::cout << application->name << " | " << application->address << " | "
        << admissionName(application->status) << '\n';
    if (!application->note.empty()) std::cout << application->note << '\n';

    showPlatformFee();
    const auto* paused = businesses.storefrontPause(owner.id());
    if (paused) std::cout << "Storefront paused: " << *paused << '\n';
}

void showBranches(const EquipmentCatalog& catalog, const Account& owner) {
    for (const auto& [id, branch] : catalog.allBranches()) {
        if (branch.owner == owner.id())
            std::cout << id << " | " << branch.name << " | " << branch.address << '\n';
    }
}

void showAvailabilityReview(const RentHubState& state, const Account& account) {
    const auto& last = state.availability.lastCheck();
    if (last)
        std::cout << "Last daily check: " << formatTime(last->at) << " (Bangladesh time)\n";
    const bool admin = account.role() == Role::PLATFORM_ADMINISTRATOR;
    if (admin && last)
        std::cout << last->expiredHolds << " expired holds released | " << last->reservations
            << " reservations checked | " << last->flagged << " flagged at the daily check.\n";

    const auto live = state.availability.review(RentalTimePolicy::instance().now(), admin ? "" : account.id());
    if (live.issues.empty()) {
        std::cout << "No current reservations need an availability review.\n";
        return;
    }
    for (const auto& issue : live.issues) {
        const auto& booking = state.bookings.get(issue.booking);
        std::cout << "Booking " << issue.booking << " | " << booking.equipment << " | " << booking.owner
            << " | Pickup " << formatTime(booking.quote.pickup) << " | ";
        if (issue.unavailableUnits.empty()) {
            std::cout << "No units assigned";
        } else {
            std::cout << "Assigned units unavailable:";
            for (int unit : issue.unavailableUnits) std::cout << ' ' << booking.listing << '-' << unit;
        }
        std::cout << '\n';
    }
    std::cout << "Review the reservation before pickup. Any replacement units are checked at handover.\n";
}

// Proxy - run() supplies ProtectedRentalOperations through this shared interface.
bool ownerMenu(RentHubState& state, RentalOperations& operations, const Account& account, std::string& feedback) {
    if (!state.businesses.approved(account.id())) {
        showBusinessStatus(state.businesses, account);
        const auto* app = state.businesses.findApplication(account.id());
        if (app && app->status == Admission::PENDING) {
            std::cout << "You can list equipment after admin approval.\n";
            return false;
        }
        if (!number("Submit business for review (1 yes, 0 back): ", 0, 1)) return false;
        const auto name = line("Business name: ");
        state.businesses.submitApplication(account, name, line("Business address: "));
        feedback = "Business submitted for review.";
        return false;
    }
    const auto choice = number("\nBusiness Owner\n1. Add equipment\n2. View equipment\n3. Update pricing"
        "\n4. Configure optional services\n5. Review booking requests\n6. Notifications"
        "\n7. Record outstanding rental payment\n8. Open rental receipt"
        "\n9. Subscription invoices\n10. Business status"
        "\n11. Show platform fee\n12. View equipment categories"
        "\n13. Hand over equipment\n14. Record return\n15. Inspect a returned unit"
        "\n16. View Unit Passport\n17. Record completed repair"
        "\n18. Review extension requests\n19. Record cancellation refund"
        "\n20. Set late fee policy\n21. View or record return settlement"
        "\n22. Report return dispute\n23. Add or edit a pickup branch"
        "\n24. Edit equipment catalog details\n25. Edit business storefront"
        "\n26. Record offline rental\n27. Cancel scheduled offline rental"
        "\n28. Add physical stock\n29. Mark a unit unavailable or restore it"
        "\n30. Record return for a supplier booking\n31. Availability review\n0. Back\nChoice: ", 0, 31);
    state.availability.runIfDue(RentalTimePolicy::instance().now());
    switch (choice) {
        case 0: return false;
        case 1: {
            state.businesses.requireListingAccess(account);
            EquipmentListing listing{};
            listing.name = line("Equipment name: ");
            listing.stock = number("Stock quantity: ", 1, 1000);
            applyPricing(listing, pricing());
            const auto id = operations.addEquipment(account, std::move(listing));
            std::cout << "Listing number: " << id << '\n';
            break;
        }
        case 2: showEquipment(state, account.id()); break;
        case 3: {
            const auto id = number("Listing number: ", 1);
            operations.updatePricing(account, id, pricing());
            break;
        }
        case 4: {
            const auto id = number("Listing number: ", 1);
            const auto name = line("Service name: ");
            const auto fee = Money(number("Service fee (BDT): ")) * 100;
            operations.configureService(account, id, {name, fee});
            break;
        }
        case 5: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Booking number (0 back): ");
            if (!id) break;
            const auto& booking = state.bookings.get(id);
            if (booking.owner == account.id() && state.orders.supplierFor(id))
                std::cout << "This decision applies to the supplier booking's pending items.\n";
            // Proxy checks the supplier before the booking service publishes the decision to its observers.
            operations.reviewBooking(account, id, number("1 Approve, 2 Reject: ", 1, 2) == 1);
            break;
        }
        case 6: showNotices(state.notifications, account.id()); break;
        case 7: {
            const auto& booking = state.bookings.get(number("Booking number: ", 1));
            if (booking.owner != account.id()) throw std::invalid_argument("Booking belongs to another business");
            const auto group = state.orders.paymentGroup(booking.id);
            Money due = 0;
            for (const auto* item : group)
                if (state.billing.payable(*item)) due += state.billing.outstanding(*item);
            if (!due) throw std::invalid_argument("This booking has no payable outstanding amount");
            amount("Rental balance to record:", due);
            state.billing.recordRentalGroup(account, group, line("Payment reference: "));
            for (const auto* item : group)
                // Create a receipt for each paid booking in the supplier group.
                if (state.billing.paid(item->id)) state.billing.printReceipt(account, *item, std::cout);
            break;
        }
        case 8:
            showRentalReceipt(state, account, number("Booking number: ", 1));
            break;
        case 9: showInvoices(account, state.billing); break;
        case 10: showBusinessStatus(state.businesses, account); break;
        case 11: showPlatformFee(); break;
        case 12: showCategories(); break;
        case 13: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Booking number: ", 1);
            const auto& booking = state.bookings.get(id);
            if (booking.owner == account.id() && state.orders.supplierFor(id))
                std::cout << "Handover includes the supplier booking's equipment.\n";
            const auto identification = booking.owner == account.id() && booking.offline() ? ""
                : HiddenInput{}.read("Identification reference on the customer's document: ");
            const auto checklist = line("Handover checklist (equipment working, accessories checked): ");
            operations.handOver(account, id, identification, checklist);
            feedback = "Equipment handed over. The actual pickup time is in the Unit Passport.";
            break;
        }
        case 14: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Booking number: ", 1);
            operations.recordReturn(account, id, line("Return checklist (units and accessories received): "));
            feedback = "Return recorded. Inspect each unit before it can be rented again.";
            break;
        }
        case 15: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Booking number: ", 1);
            const auto unit = number("Unit number (after the dash): ", 1);
            const auto passed = number("Inspection result (1 passed, 2 damaged): ", 1, 2) == 1;
            operations.inspect(account, id, unit, passed, line("Inspection notes: "));
            feedback = passed ? "Unit passed inspection and can be rented." : "Unit blocked until its repair is recorded.";
            break;
        }
        case 16: {
            showEquipment(state, account.id());
            const auto listing = number("Listing number: ", 1);
            const auto unit = number("Unit number (1 to the listing's stock quantity): ", 1);
            const auto& passport = operations.viewPassport(account, listing, unit);
            std::cout << "Unit Passport " << listing << '-' << unit << '\n';
            if (passport.empty()) std::cout << "No pickup, return or condition history yet.\n";
            for (const auto& entry : passport) {
                std::cout << formatTime(entry.time) << " | ";
                if (entry.booking) std::cout << "Booking " << entry.booking << " | ";
                std::cout << unitActionName(entry.action) << " | " << entry.actor << " | " << entry.note << '\n';
            }
            break;
        }
        case 17: {
            const auto listing = number("Listing number: ", 1);
            const auto unit = number("Unit number (after the dash): ", 1);
            operations.completeService(account, listing, unit, line("Repair and condition notes: "));
            feedback = "Repair completed. The unit can be rented again.";
            break;
        }
        case 18: {
            bool found = false;
            const auto now = RentalTimePolicy::instance().now();
            for (const auto& [id, request] : state.changes.allExtensions()) {
                const auto& booking = state.bookings.get(id);
                if (booking.owner != account.id() || request.status != ExtensionStatus::PENDING ||
                    !state.changes.canExtend(booking, now)) continue;
                found = true;
                std::cout << "Booking " << id << " | New return " << formatTime(request.ends)
                    << " | Charge " << bdt(request.charge) << '\n';
            }
            if (!found) {
                std::cout << "No extension requests awaiting review.\n";
                break;
            }
            const auto id = number("Booking number (0 back): ");
            if (!id) break;
            const auto approve = number("1 Approve, 2 Decline: ", 1, 2) == 1;
            operations.reviewExtension(account, id, approve);
            feedback = approve ? "Extension approved. The return time and rental charge were updated."
                               : "Extension declined.";
            break;
        }
        case 19: {
            bool found = false;
            for (const auto& [id, booking] : state.bookings.all()) {
                if (booking.owner != account.id() || !state.billing.refundDue(booking)) continue;
                found = true;
                std::cout << "Booking " << id << " | Refund due: " << bdt(state.billing.refundDue(booking)) << '\n';
            }
            if (!found) {
                std::cout << "No cancellation refunds to record.\n";
                break;
            }
            const auto id = number("Booking number (0 back): ");
            if (!id) break;
            const auto reference = line("Reference for the refund already paid to the customer: ");
            operations.recordRefund(account, id, reference);
            feedback = "Cancellation refund recorded.";
            break;
        }
        case 20: {
            amount("Current late fee per started hour:", state.settlement.rate(account.id()));
            const auto rate = Money(number("Late fee per started hour for one booking (BDT, 0 to disable): ")) * 100;
            state.settlement.setRate(account, rate);
            feedback = "Late fee saved for future bookings.";
            break;
        }
        case 21: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Booking number: ", 1);
            const auto& booking = state.settlement.participantBooking(account, id);
            showReturnSettlement(state, booking);
            const auto dispute = state.settlement.allDisputes().find(id);
            if (state.settlement.allSettlements().contains(id) ||
                (dispute != state.settlement.allDisputes().end() && dispute->second.open())) break;
            if (state.billing.outstanding(booking))
                throw std::invalid_argument("Record the remaining rental payment before settling the deposit");
            const auto amounts = state.settlement.amounts(booking);
            if (!number("Record this settlement (1 yes, 0 no): ", 0, 1)) break;
            const auto reference = amounts.balanceDue || amounts.depositReturn
                ? line("Reference for the transfer already completed outside RentHub: ") : "";
            operations.recordSettlement(account, id, reference);
            feedback = "Return settlement recorded.";
            break;
        }
        case 22: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Booking number: ", 1);
            state.settlement.openDispute(account, id, line("Reason for the dispute: "));
            feedback = "Dispute reported for administrator review.";
            break;
        }
        case 23: {
            showBranches(state.catalog, account);
            const auto id = number("Branch number to edit (0 to add): ");
            const auto name = line("Branch name: ");
            const auto saved = state.catalog.saveBranch(account, id, name, line("Pickup address: "),
                RentalTimePolicy::instance().now());
            feedback = "Branch " + std::to_string(saved) + " saved.";
            break;
        }
        case 24: {
            showEquipment(state, account.id());
            const auto id = number("Listing number: ", 1);
            showCategories();
            const auto category = number("Category number (0 uncategorized): ", 0, static_cast<int>(EquipmentCategory::COMPUTER_ACCESSORIES));
            showBranches(state.catalog, account);
            const auto branch = number("Pickup branch number (0 for registered business address): ");
            operations.updateCatalog(account, id,
                {branch, static_cast<EquipmentCategory>(category), line("Equipment description (Enter to clear): ", false)});
            feedback = "Equipment catalog details saved.";
            break;
        }
        case 25: {
            const auto description = line("Public business description (Enter to clear): ", false);
            const auto mode = number("Booking confirmation (0 per listing, 1 manual, 2 instant): ", 0, 2);
            state.catalog.updateProfile(account, {description, static_cast<ConfirmationMode>(mode)});
            feedback = "Business storefront saved.";
            break;
        }
        case 26: {
            showEquipment(state, account.id());
            const auto id = number("Listing number: ", 1);
            const bool scheduled = number("Offline rental (1 hand over now, 2 schedule pickup): ", 1, 2) == 2;
            const auto period = readRentalWindow(scheduled);
            OfflineRentalDraft draft{scheduled ? std::optional<RentalTime>(period.pickup) : std::nullopt,
                std::chrono::hours{period.hours()}, period.quantity,
                line("Walk-in customer name or external reference: "), ""};
            if (!scheduled) draft.checklist = line("Handover checklist: ");
            const auto booking = operations.recordOffline(account, id, std::move(draft));
            feedback = "Offline rental recorded as booking " + std::to_string(booking) + ".";
            break;
        }
        case 27: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Offline booking number (0 back): ");
            if (!id) break;
            operations.cancelOffline(account, id);
            feedback = "Offline rental cancelled. Reserved units released.";
            break;
        }
        case 28: {
            showEquipment(state, account.id());
            const auto id = number("Listing number: ", 1);
            const auto count = number("Units to add (1-1000): ", 1, 1000);
            const auto unit = operations.addStock(account, id, count);
            feedback = "Units added. First new unit: " + std::to_string(id) + "-" + std::to_string(unit) + ".";
            break;
        }
        case 29: {
            showEquipment(state, account.id());
            const auto id = number("Listing number: ", 1);
            const auto unit = number("Unit number (after the dash): ", 1);
            const auto makeAvailable = number("1 Mark unavailable, 2 Restore to stock: ", 1, 2) == 2;
            operations.changeUnitAvailability(account, id, unit, makeAvailable, line("Condition or reason: "));
            feedback = makeAvailable ? "Unit restored to stock." : "Unit marked unavailable.";
            break;
        }
        case 30: {
            showBookings(state.bookings, "", account.id());
            const auto id = number("Any item booking number in the supplier booking: ", 1);
            operations.recordSupplierReturn(account, id, line("Return checklist for all returned items: "));
            feedback = "Supplier return recorded. Inspect each returned unit.";
            break;
        }
        case 31: showAvailabilityReview(state, account); break;
    }
    return true;
}

bool administratorMenu(RentHubState& state, const Account& account, std::string& feedback) {
    const auto choice = number("\nPlatform Administrator\n1. Audit log\n2. All bookings\n3. All equipment"
        "\n4. Registered accounts\n5. Show platform fee\n6. Subscription invoices"
        "\n7. Review business applications\n8. Business status"
        "\n9. Resolve return disputes\n10. Availability review"
        "\n11. Moderate accounts and storefronts\n0. Back\nChoice: ", 0, 11);
    state.availability.runIfDue(RentalTimePolicy::instance().now());
    switch (choice) {
        case 0: return false;
        case 1:
            // Observer - The admin menu reads the audit subscriber's full history, including denied actions.
            for (const auto& event : state.audit.records) {
                std::cout << event.key << " | ";
                if (event.booking) std::cout << "Booking " << event.booking << " | ";
                std::cout << message(event.action);
                if (!event.detail.empty()) std::cout << " (" << event.detail << ')';
                std::cout << " | Actor: " << event.actor << " | UTC: "
                    << formatTime(std::chrono::floor<std::chrono::seconds>(event.timestamp)) << '\n';
            }
            break;
        case 2: showBookings(state.bookings); break;
        case 3: showEquipment(state); break;
        case 4:
            for (const auto& [id, item] : AccountRegistry::instance().all())
                std::cout << id << " | " << roleName(item->role())
                    << (state.moderation.restricted(*item) ? " | Restricted" : "") << '\n';
            break;
        case 5: showPlatformFee(); break;
        case 6: showInvoices(account, state.billing); break;
        case 7: {
            bool found = false;
            for (const auto& [id, entry] : state.businesses.allApplications()) {
                if (entry.status != Admission::PENDING) continue;
                found = true;
                std::cout << id << " | " << entry.name << " | " << entry.address << '\n';
            }
            if (!found) {
                std::cout << "No pending business applications.\n";
                break;
            }
            const auto id = line("Business owner identifier: ");
            const auto decision = static_cast<Admission>(number("1 Approve, 2 Reject: ", 1, 2));
            state.businesses.decideApplication(account, id, decision,
                decision == Admission::APPROVED ? "" : line("Reason: "));
            feedback = "Business application decision saved.";
            break;
        }
        case 8:
            for (const auto& [id, entry] : state.businesses.allApplications())
                std::cout << id << " | " << entry.name << " | " << admissionName(entry.status) << '\n';
            break;
        case 9: {
            bool found = false;
            for (const auto& [id, dispute] : state.settlement.allDisputes()) {
                if (!dispute.open()) continue;
                found = true;
                const auto& booking = state.bookings.get(id);
                std::cout << "Booking " << id << " | Filed by " << dispute.filedBy << " | " << dispute.reason
                    << " | Scheduled late fee " << bdt(state.settlement.scheduledLateFee(booking)) << '\n';
            }
            if (!found) {
                std::cout << "No open return disputes.\n";
                break;
            }
            const auto id = number("Booking number (0 back): ");
            if (!id) break;
            const auto fee = Money(number("Final late fee (BDT, 0 to waive): ", 0, 1000000000)) * 100;
            state.settlement.resolveDispute(account, id, fee, line("Resolution note: "));
            feedback = "Dispute resolved. The recorded fee now applies.";
            break;
        }
        case 10: showAvailabilityReview(state, account); break;
        case 11: {
            for (const auto& [id, target] : AccountRegistry::instance().all()) {
                if (target->role() == Role::PLATFORM_ADMINISTRATOR) continue;
                std::cout << id << " | " << roleName(target->role()) << " | "
                    << (state.moderation.restricted(*target) ? "Restricted" : "Open") << '\n';
            }
            const auto id = line("Customer or business owner identifier (Enter to go back): ", false);
            if (id.empty()) break;
            const auto restriction = number("1 Restrict customer bookings or pause storefront, 2 Restore: ", 1, 2) == 1;
            state.moderation.change(account, id, restriction, line("Reason shown to the account: "));
            feedback = "Moderation change saved. The account has been notified.";
            break;
        }
    }
    return true;
}

int run(const char* databaseName, bool setupAdmin, const char* legacyId) {
    RentHubDatabase database(databaseName);
    // Construct the state to attach both observers, then rebuild registered accounts from saved roles.
    RentHubState state;
    state.restore(database.snapshot());

    if (setupAdmin) {
        state.access.setupAdmin(passwordInput(true));
        database.save(state);
        std::cout << "Administrator ready. Sign in as admin.\n";
        return 0;
    }
    if (legacyId) {
        const auto* account = AccountRegistry::instance().find(legacyId);
        if (!account) throw std::invalid_argument("Legacy account not found");
        const auto password = passwordInput(true);
        auto profile = account->role() == Role::CUSTOMER ? customerProfile() : CustomerProfile{};
        state.access.activateLegacy(*account, password, std::move(profile));
        database.save(state);
        std::cout << "Legacy account activated. Sign in with the same identifier.\n";
        return 0;
    }

    state.availability.runIfDue(RentalTimePolicy::instance().now());
    database.save(state);

    // Proxy - Build the real service first and wrap it. The owner menu receives operations,
    // so calls through RentalOperations reach the permission checks before the real service.
    RentalApplicationService service(state.inventory, state.fulfillment, state.changes, state.settlement, state.catalog, state.orders);
    ProtectedRentalOperations operations(service, state.inventory, state.bookings, state.events);
    while (std::cin) {
        const Account* account = nullptr;
        try {
            const auto choice = number("\nRentHub\n1. Sign in\n2. Register customer"
                "\n3. Register business owner\n0. Exit\nChoice: ", 0, 3);
            if (!choice) break;
            const auto id = line("Identifier: ");
            if (choice == 1) {
                // Singleton - Sign-in looks up an existing role-specific account in the shared registry.
                account = &state.access.login(id, passwordInput());
            } else {
                const auto password = passwordInput(true);
                // Factory Method - The signup choice selects an owner or customer creator inside AccountAccess.
                if (choice == 3) {
                    showPlatformFee();
                    const auto name = line("Business name: ");
                    account = &state.registerBusiness(id, password, name, line("Business address: "));
                } else {
                    account = &state.access.registerAccount(Role::CUSTOMER, id, password, customerProfile());
                }
            }
        } catch (const std::exception& error) {
            if (std::cin) std::cerr << error.what() << '\n';
            continue;
        }
        database.save(state);
        std::cout << "Signed in as " << account->id() << " (" << roleName(account->role()) << ")\n";
        bool stay = true;
        while (std::cin && stay) {
            std::string feedback;
            try {
                // The account product supplies the role used to select the menu. Only the owner menu
                // receives the proxy that protects inventory and supplier booking operations.
                switch (account->role()) {
                    case Role::CUSTOMER: stay = customerMenu(state, *account, feedback); break;
                    case Role::BUSINESS_OWNER: stay = ownerMenu(state, operations, *account, feedback); break;
                    case Role::PLATFORM_ADMINISTRATOR: stay = administratorMenu(state, *account, feedback); break;
                }
            } catch (const std::exception& error) {
                if (std::cin) std::cerr << error.what() << '\n';
            }
            // Persist changes including the audit entries and notices created by the observers.
            database.save(state);
            if (!feedback.empty()) std::cout << feedback << '\n';
        }
    }
    return 0;
}
}


int usage() {
    std::cerr << "Usage: renthub [database-name]\n"
        << "       renthub --setup-admin [database-name]\n"
        << "       renthub --activate-legacy <identifier> [database-name]\n"
        << "       renthub --backup <database-name> <backup-database-name>\n"
        << "       renthub --restore <backup-database-name> <new-database-name>\n"
        << "Databases are in XAMPP MySQL (default name: renthub).\n";
    return 1;
}

// Terminal entry point. Follow normal startup into run() for the shared services and role menus.
// For pricing see readRentalWindow() and quoteRental(). For access checks see ownerMenu().
int main(int argc, char** argv) {
#ifndef _WIN32
    umask(S_IRWXG | S_IRWXO);
#endif
    const std::string_view option = argc > 1 ? argv[1] : "";
    const bool setupAdmin = option == "--setup-admin";
    const bool activateLegacy = option == "--activate-legacy";
    const int databaseArg = setupAdmin ? 2 : activateLegacy ? 3 : 1;
    try {
        if (option == "--backup" || option == "--restore") {
            if (argc != 4) return usage();
            DatabaseRecovery::copy(argv[2], argv[3]);
            std::cout << (option == "--backup" ? "Verified backup saved to " : "Recovered database saved to ")
                << argv[3] << '\n';
            return 0;
        }
        if (argc < databaseArg || argc > databaseArg + 1 ||
            (option.starts_with("--") && !setupAdmin && !activateLegacy))
            return usage();
        return run(argc > databaseArg ? argv[databaseArg] : "renthub",
            setupAdmin, activateLegacy ? argv[2] : nullptr);
    } catch (const std::exception& error) {
        std::cerr << "RentHub stopped: " << error.what() << '\n';
        return 1;
    }
}
