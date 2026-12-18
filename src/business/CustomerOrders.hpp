#pragma once
#include "EquipmentCatalog.hpp"
#include "RentalSettlement.hpp"
#include <set>
#include <tuple>

struct CartLine {
    int listing, quantity, periods, hoursPerPeriod;
    RentalTime pickup;
    std::vector<std::string> services;
};

struct SupplierBooking {
    std::string owner, business, pickup;
    int branch;
    std::vector<int> bookings;
};

struct CustomerOrder {
    std::string customer;
    RentalTime placedAt;
    std::vector<SupplierBooking> suppliers;
};

struct OrderQuote {
    std::vector<Booking> bookings;
    std::vector<SupplierBooking> suppliers;
};

class CustomerOrders {
    const AccountAccess& access;
    const EquipmentInventory& inventory;
    const BusinessSubscriptions& businesses;
    const EquipmentCatalog& catalog;
    RentalFulfillment& fulfillment;
    const RentalSettlement& settlement;
    BookingService& bookings;
    std::map<std::string, std::vector<CartLine>> carts;
    std::map<int, CustomerOrder> orders;

    void requireCustomer(const Account& customer) const {
        const auto* details = access.findDetails(customer.id());
        // Singleton - Confirm that the customer is the exact account known to this process.
        if (customer.role() != Role::CUSTOMER || !AccountRegistry::instance().isRegistered(customer) ||
            !details || !details->profile.complete())
            throw std::invalid_argument("Complete your customer details before renting");
    }

public:
    CustomerOrders(const AccountAccess& access, const EquipmentInventory& inventory,
            const BusinessSubscriptions& businesses, const EquipmentCatalog& catalog,
            RentalFulfillment& fulfillment, const RentalSettlement& settlement, BookingService& bookings)
        : access(access), inventory(inventory), businesses(businesses), catalog(catalog), fulfillment(fulfillment),
          settlement(settlement), bookings(bookings) {}

    const auto& allCarts() const { return carts; }
    const auto& allOrders() const { return orders; }

    const std::vector<CartLine>& cart(const std::string& customer) const {
        const auto it = carts.find(customer);
        static const std::vector<CartLine> empty;
        return it == carts.end() ? empty : it->second;
    }

    void add(const Account& customer, const RentalWindow& window, int listing, const std::vector<OptionalService>& services) {
        requireCustomer(customer);
        access.requireNewBooking(customer.id());
        window.validate();
        auto& selected = carts[customer.id()];
        // Strategy - Save the length of one period (1 or 24 hours) and the names of extras.
        // The cart can then survive a restart without storing pointers to strategy or decorator objects.
        CartLine item{listing, window.quantity, window.periods, window.billing.hours(1), window.pickup, {}};
        for (const auto& service : services) item.services.push_back(service.name);
        selected.push_back(std::move(item));
    }

    void remove(const Account& customer, std::size_t index) {
        requireCustomer(customer);
        auto it = carts.find(customer.id());
        if (it == carts.end() || index >= it->second.size())
            throw std::invalid_argument("Cart item not found");
        it->second.erase(it->second.begin() + index);
        if (it->second.empty()) carts.erase(it);
    }

    OrderQuote quote(const Account& customer, RentalTime now) const {
        requireCustomer(customer);
        access.requireNewBooking(customer.id());
        const auto& selected = cart(customer.id());
        if (selected.empty()) throw std::invalid_argument("Your cart is empty");

        using SupplierKey = std::tuple<std::string, int, RentalTime, RentalTime>;
        std::map<SupplierKey, std::size_t> groups;
        OrderQuote order;
        const HourlyBilling hourly;
        const DailyBilling daily;
        for (const auto& item : selected) {
            const auto& listing = inventory.get(item.listing);
            if (!businesses.visible(listing.owner))
                throw std::invalid_argument(listing.name + ": this business is unavailable");
            RentalTimePolicy::instance().requireFuture(item.pickup, now);
            // Recreate each item's billing rule so an order can mix hourly and daily items.
            const Billing& rule = item.hoursPerPeriod == 1 ? static_cast<const Billing&>(hourly)
                                                          : static_cast<const Billing&>(daily);
            const RentalWindow window{item.periods, item.quantity, rule, item.pickup};
            std::vector<OptionalService> services;
            // Decorator - Resolve each selected service by name so the quote uses current listing fees.
            for (const auto& name : item.services) {
                const auto choice = std::ranges::find(listing.services, name, &OptionalService::name);
                if (choice == listing.services.end())
                    throw std::invalid_argument(listing.name + ": remove and re-add this item to update optional services");
                services.push_back(*choice);
            }
            // Calculate the current base rate, apply optional fees, and use the resulting end time for stock checks.
            auto price = RentalQuoteService{}.calculate(window, listing.hourly, listing.daily, listing.deposit, services);
            price.lateFeePerHour = settlement.rate(listing.owner);
            const auto pickup = catalog.pickupLocation(listing);
            const auto branch = listing.catalog.branch;
            const auto [group, added] = groups.try_emplace({listing.owner, branch, price.pickup, price.ends}, order.suppliers.size());
            if (added)
                order.suppliers.push_back({listing.owner, businesses.findApplication(listing.owner)->name, pickup, branch, {}});
            auto units = fulfillment.planOrderUnits(listing.id, item.quantity, price, order.bookings);
            const bool instant = catalog.confirmationOverride(listing.owner).value_or(listing.instant);
            order.suppliers[group->second].bookings.push_back(static_cast<int>(order.bookings.size()));
            order.bookings.push_back({0, customer.id(), listing.owner, listing.name, price,
                instant ? BookingStatus::CONFIRMED : BookingStatus::PENDING_APPROVAL, listing.id, item.quantity,
                std::move(units), pickup, ""});
        }

        for (const auto& group : order.suppliers) {
            if (std::ranges::any_of(group.bookings, [&](int index) {
                    return order.bookings[index].status == BookingStatus::PENDING_APPROVAL;
                }))
                for (int index : group.bookings) order.bookings[index].status = BookingStatus::PENDING_APPROVAL;
        }
        return order;
    }

    int submit(const Account& customer, RentalTime now) {
        auto order = quote(customer, now);
        // Observer - Placing the order publishes booking events. Previewing the cart only calculates a quote.
        const auto ids = bookings.placeOrder(std::move(order.bookings));
        for (auto& group : order.suppliers)
            for (int& index : group.bookings) index = ids.at(index);
        const auto id = orders.empty() ? 1 : orders.rbegin()->first + 1;
        orders.emplace(id, CustomerOrder{customer.id(), now, std::move(order.suppliers)});
        carts.erase(customer.id());
        return id;
    }

    const SupplierBooking* supplierFor(int booking) const {
        for (const auto& [orderId, order] : orders)
            for (const auto& supplier : order.suppliers)
                if (std::ranges::find(supplier.bookings, booking) != supplier.bookings.end()) return &supplier;
        return nullptr;
    }

    void review(const Account& owner, int booking, bool approve) {
        const auto* group = supplierFor(booking);
        if (group) fulfillment.reviewGroup(owner, group->bookings, approve);
        else fulfillment.review(owner, booking, approve);
    }

    void handOver(const Account& owner, int booking, const std::string& identification, const std::string& checklist, RentalTime now) {
        const auto* group = supplierFor(booking);
        if (group) fulfillment.handOverGroup(owner, group->bookings, identification, checklist, now);
        else fulfillment.handOver(owner, booking, identification, checklist, now);
    }

    void recordReturn(const Account& owner, int booking, const std::string& checklist, RentalTime now) {
        const auto* group = supplierFor(booking);
        if (group) fulfillment.returnGroup(owner, group->bookings, checklist, now);
        else fulfillment.recordReturn(owner, booking, checklist, now);
    }

    std::vector<const Booking*> paymentGroup(int id) const {
        const auto* group = supplierFor(id);
        if (!group) return {&bookings.get(id)};
        std::vector<const Booking*> items;
        for (const int booking : group->bookings) items.push_back(&bookings.get(booking));
        return items;
    }

    void restoreCart(std::string customer, std::vector<CartLine> entries) {
        if (!carts.emplace(std::move(customer), std::move(entries)).second)
            throw std::invalid_argument("Duplicate saved cart");
    }

    void restoreOrder(int id, CustomerOrder order) {
        std::set<int> seen;
        for (const auto& group : order.suppliers) {
            if (group.bookings.empty()) throw std::invalid_argument("Saved supplier booking is empty");
            for (int booking : group.bookings) {
                const auto& record = bookings.get(booking);
                if (record.owner != group.owner || record.customer != order.customer || supplierFor(booking) || !seen.insert(booking).second)
                    throw std::invalid_argument("Invalid booking in saved customer order");
            }
        }
        if (id < 1 || !orders.emplace(id, std::move(order)).second)
            throw std::invalid_argument("Invalid saved customer order");
    }
};
