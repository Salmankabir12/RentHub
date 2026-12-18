#pragma once
#include "../access/AccountAccess.hpp"
#include "../access/PlatformModeration.hpp"
#include "../business/EquipmentCatalog.hpp"
#include "../business/CustomerOrders.hpp"
#include "../business/DailyAvailabilityCheck.hpp"
#include "../business/BookingChanges.hpp"
#include "../business/RentalSettlement.hpp"
#include <iomanip>
#include <sstream>

class RentHubState {
    static constexpr int formatVersion = 11;

    template<typename... Fields>
    static void read(std::istream& in, Fields&&... fields) {
        if (!(in >> ... >> fields)) throw std::invalid_argument("Invalid saved RentHub data");
    }

    static RentalTime time(std::int64_t seconds) {
        return RentalTime{std::chrono::seconds{seconds}};
    }

public:
    // Observer - One publisher serves all the services in this state. The state also owns both
    // subscribers, so their addresses stay valid while those services publish events.
    ActivityPublisher events;
    AuditSubscriber audit;
    NotificationSubscriber notifications;
    BookingService bookings{events};
    EquipmentInventory inventory;
    BillingRecords billing;
    AccountAccess access;
    BusinessSubscriptions businesses{inventory, billing, events};
    RentalFulfillment fulfillment{inventory, bookings, access, billing, events};
    BookingChanges changes{bookings, fulfillment, billing, events};
    RentalSettlement settlement{bookings, fulfillment, billing, events};
    EquipmentCatalog catalog{inventory, businesses, fulfillment, bookings, events};
    CustomerOrders orders{access, inventory, businesses, catalog, fulfillment, settlement, bookings};
    DailyAvailabilityCheck availability{bookings, fulfillment, events};
    PlatformModeration moderation{access, businesses, events};

    // Register each observer once when building this state. Every event reaches the audit log first,
    // then the notification subscriber decides whether anyone needs an inbox message.
    RentHubState() {
        events.attach(audit);
        events.attach(notifications);
    }

    // Factory Method - Create an owner without a renter profile, then submit the business for review.
    // The owner can sign in while the application is pending.
    const Account& registerBusiness(const std::string& id, std::string_view password,
                                    const std::string& name, const std::string& address) {
        BusinessSubscriptions::validateBusiness(name, address);
        const auto& owner = access.registerAccount(Role::BUSINESS_OWNER, id, password, {});
        businesses.submitApplication(owner, name, address);
        return owner;
    }

    std::string snapshot() const {
        std::ostringstream out;
        out << formatVersion << '\n';
        const auto& accounts = AccountRegistry::instance().all();
        out << accounts.size() << '\n';
        const AccountDetails empty;
        for (const auto& [id, account] : accounts) {
            const auto* saved = access.findDetails(id);
            const auto& record = saved ? *saved : empty;
            const auto& profile = record.profile;
            out << std::quoted(id) << ' ' << static_cast<int>(account->role()) << ' '
                << std::quoted(record.password.salt) << ' ' << std::quoted(record.password.hash) << ' '
                << std::quoted(profile.fullName) << ' ' << std::quoted(profile.phone) << ' '
                << std::quoted(profile.address) << ' ' << std::quoted(profile.identificationReference) << '\n';
        }

        out << inventory.all().size() << '\n';
        for (const auto& [id, listing] : inventory.all()) {
            out << id << ' ' << std::quoted(listing.owner) << ' ' << std::quoted(listing.name) << ' '
                << listing.stock << ' ' << listing.hourly << ' ' << listing.daily << ' ' << listing.deposit
                << ' ' << listing.instant << ' ' << listing.services.size() << ' ' << listing.catalog.branch << ' '
                << static_cast<int>(listing.catalog.category) << ' ' << std::quoted(listing.catalog.description) << '\n';
            for (const auto& service : listing.services)
                out << std::quoted(service.name) << ' ' << service.price << '\n';
        }

        out << bookings.all().size() << '\n';
        for (const auto& [id, booking] : bookings.all()) {
            const auto& quote = booking.quote;
            out << id << ' ' << std::quoted(booking.customer) << ' ' << std::quoted(booking.owner)
                << ' ' << std::quoted(booking.equipment) << ' ' << static_cast<int>(booking.status)
                << ' ' << booking.listing << ' ' << booking.quantity << ' ' << quote.base
                << ' ' << quote.rental << ' ' << quote.deposit << ' ' << quote.pickup.time_since_epoch().count()
                << ' ' << quote.ends.time_since_epoch().count() << ' ' << booking.units.size();
            for (const int unit : booking.units) out << ' ' << unit;
            // Strategy - Save the accepted rate and duration per period for later extensions.
            out << ' ' << quote.hoursPerPeriod << ' ' << quote.acceptedRate << ' ' << quote.lateFeePerHour << ' ' << std::quoted(booking.pickupLocation) << ' ' << std::quoted(booking.offlineCustomer) << '\n';
        }

        // Observer - Save the audit history and inboxes separately. One event can create zero, one
        // or two messages, and each recipient has an independent read flag.
        out << audit.records.size() << '\n';
        for (const auto& event : audit.records)
            out << event.key << ' ' << event.booking << ' ' << static_cast<int>(event.action) << ' '
                << std::chrono::floor<std::chrono::seconds>(event.timestamp).time_since_epoch().count()
                << ' ' << std::quoted(event.customer) << ' ' << std::quoted(event.owner)
                << ' ' << std::quoted(event.actor) << ' ' << std::quoted(event.detail) << '\n';

        out << notifications.records.size() << '\n';
        for (const auto& notice : notifications.records)
            out << notice.key << ' ' << notice.booking << ' ' << std::quoted(notice.recipient)
                << ' ' << std::quoted(notice.text) << ' ' << notice.read << '\n';

        std::size_t rentalPaymentCount = 0;
        for (const auto& [id, payments] : billing.rentalPayments()) rentalPaymentCount += payments.size();
        out << rentalPaymentCount << '\n';
        for (const auto& [id, payments] : billing.rentalPayments())
            for (const auto& payment : payments)
                out << id << ' ' << std::quoted(payment.reference) << ' ' << payment.amount << '\n';

        out << billing.subscriptionPayments().size() << '\n';
        for (const auto& [id, record] : billing.subscriptionPayments())
            out << id << ' ' << std::quoted(record.owner) << ' ' << std::quoted(record.payment.reference)
                << ' ' << record.payment.amount << '\n';

        out << businesses.allApplications().size() << '\n';
        for (const auto& [owner, entry] : businesses.allApplications())
            out << std::quoted(owner) << ' ' << std::quoted(entry.name) << ' ' << std::quoted(entry.address) << ' '
                << static_cast<int>(entry.status) << ' ' << std::quoted(entry.note) << '\n';

        out << businesses.allPlans().size() << '\n';
        for (const auto& [id, plan] : businesses.allPlans())
            out << id << ' ' << std::quoted(plan.name) << ' ' << plan.fee << ' '
                << plan.listingLimit << ' ' << plan.optionalServices << '\n';

        out << businesses.allRequests().size() << '\n';
        for (const auto& [id, entry] : businesses.allRequests())
            out << id << ' ' << std::quoted(entry.owner) << ' ' << entry.plan.id << ' ' << std::quoted(entry.plan.name)
                << ' ' << entry.plan.fee << ' ' << entry.plan.listingLimit << ' ' << entry.plan.optionalServices
                << ' ' << static_cast<int>(entry.method) << ' ' << std::quoted(entry.payment.reference)
                << ' ' << entry.payment.amount << ' ' << static_cast<int>(entry.review) << ' ' << std::quoted(entry.note)
                << ' ' << entry.invoice << ' ' << entry.starts.time_since_epoch().count()
                << ' ' << entry.ends.time_since_epoch().count() << '\n';

        out << fulfillment.allPassports().size() << '\n';
        for (const auto& [key, entries] : fulfillment.allPassports()) {
            out << key.first << ' ' << key.second << ' ' << entries.size() << '\n';
            for (const auto& entry : entries)
                out << entry.booking << ' ' << static_cast<int>(entry.action) << ' ' << entry.time.time_since_epoch().count()
                    << ' ' << std::quoted(entry.actor) << ' ' << std::quoted(entry.note) << '\n';
        }
        out << changes.allExtensions().size() << '\n';
        for (const auto& [id, request] : changes.allExtensions())
            out << id << ' ' << request.ends.time_since_epoch().count() << ' ' << request.charge
                << ' ' << static_cast<int>(request.status) << '\n';

        out << billing.rentalRefunds().size() << '\n';
        for (const auto& [id, refund] : billing.rentalRefunds())
            out << id << ' ' << std::quoted(refund.reference) << ' ' << refund.amount << '\n';

        out << settlement.allRates().size() << '\n';
        for (const auto& [owner, rate] : settlement.allRates())
            out << std::quoted(owner) << ' ' << rate << '\n';

        out << settlement.allDisputes().size() << '\n';
        for (const auto& [id, dispute] : settlement.allDisputes())
            out << id << ' ' << std::quoted(dispute.filedBy) << ' ' << std::quoted(dispute.reason) << ' '
                << std::quoted(dispute.decision) << ' ' << dispute.resolvedFee << '\n';

        out << settlement.allSettlements().size() << '\n';
        for (const auto& [id, record] : settlement.allSettlements())
            out << id << ' ' << record.amounts.lateFee << ' ' << record.amounts.depositReturn << ' ' << record.amounts.balanceDue
                << ' ' << std::quoted(record.reference) << ' ' << record.recordedAt.time_since_epoch().count() << '\n';

        out << catalog.allBranches().size() << '\n';
        for (const auto& [id, branch] : catalog.allBranches())
            out << id << ' ' << std::quoted(branch.owner) << ' ' << std::quoted(branch.name)
                << ' ' << std::quoted(branch.address) << '\n';

        out << catalog.allProfiles().size() << '\n';
        for (const auto& [owner, profile] : catalog.allProfiles())
            out << std::quoted(owner) << ' ' << std::quoted(profile.description) << ' '
                << static_cast<int>(profile.mode) << '\n';

        out << orders.allCarts().size() << '\n';
        for (const auto& [customer, cart] : orders.allCarts()) {
            out << std::quoted(customer) << ' ' << cart.size() << '\n';
            for (const auto& item : cart) {
                out << item.listing << ' ' << item.quantity << ' ' << item.periods << ' ' << item.hoursPerPeriod
                    << ' ' << item.pickup.time_since_epoch().count() << ' ' << item.services.size();
                for (const auto& service : item.services) out << ' ' << std::quoted(service);
                out << '\n';
            }
        }

        out << orders.allOrders().size() << '\n';
        for (const auto& [id, order] : orders.allOrders()) {
            out << id << ' ' << std::quoted(order.customer) << ' ' << order.placedAt.time_since_epoch().count()
                << ' ' << order.suppliers.size() << '\n';
            for (const auto& group : order.suppliers) {
                out << std::quoted(group.owner) << ' ' << std::quoted(group.business) << ' ' << std::quoted(group.pickup)
                    << ' ' << group.branch << ' ' << group.bookings.size();
                for (int booking : group.bookings) out << ' ' << booking;
                out << '\n';
            }
        }
        const auto& check = availability.lastCheck();
        out << check.has_value() << '\n';
        if (check)
            out << check->at.time_since_epoch().count() << ' ' << check->expiredHolds << ' '
                << check->reservations << ' ' << check->flagged << '\n';
        out << access.allBookingRestrictions().size() << '\n';
        for (const auto& [id, reason] : access.allBookingRestrictions())
            out << std::quoted(id) << ' ' << std::quoted(reason) << '\n';

        out << businesses.allStorefrontPauses().size() << '\n';
        for (const auto& [id, reason] : businesses.allStorefrontPauses())
            out << std::quoted(id) << ' ' << std::quoted(reason) << '\n';
        return out.str();
    }

    void restore(const std::string& text) {
        // Singleton - Reuse the directory object but remove accounts from the previous load.
        AccountRegistry::instance().clear();
        if (text.empty()) return;
        std::istringstream in(text);
        int version;
        read(in, version);
        if (version < 1 || version > formatVersion) throw std::invalid_argument("Unsupported saved RentHub data version");

        std::size_t count;
        read(in, count);
        for (std::size_t i = 0; i < count; ++i) {
            std::string id;
            int role;
            read(in, std::quoted(id), role);
            AccountDetails record;
            if (version >= 2) {
                auto& profile = record.profile;
                read(in, std::quoted(record.password.salt), std::quoted(record.password.hash),
                    std::quoted(profile.fullName), std::quoted(profile.phone), std::quoted(profile.address),
                    std::quoted(profile.identificationReference));
            }
            // Factory Method - The saved role tells AccountAccess which account subclass to rebuild.
            access.restore(static_cast<Role>(role), id, std::move(record));
        }

        read(in, count);
        for (std::size_t i = 0; i < count; ++i) {
            EquipmentListing listing{};
            std::size_t services;
            read(in, listing.id, std::quoted(listing.owner), std::quoted(listing.name), listing.stock,
                listing.hourly, listing.daily, listing.deposit, listing.instant, services);
            if (version >= 7) {
                int category;
                read(in, listing.catalog.branch, category, std::quoted(listing.catalog.description));
                if (category < 0 || category > static_cast<int>(EquipmentCategory::COMPUTER_ACCESSORIES))
                    throw std::invalid_argument("Invalid saved equipment category");
                listing.catalog.category = static_cast<EquipmentCategory>(category);
            }
            for (std::size_t j = 0; j < services; ++j) {
                OptionalService service{};
                read(in, std::quoted(service.name), service.price);
                listing.services.push_back(std::move(service));
            }
            inventory.restore(std::move(listing));
        }

        read(in, count);
        for (std::size_t i = 0; i < count; ++i) {
            Booking booking{};
            int status;
            std::int64_t pickup, end;
            auto& quote = booking.quote;
            read(in, booking.id, std::quoted(booking.customer), std::quoted(booking.owner),
                std::quoted(booking.equipment), status, booking.listing, booking.quantity, quote.base,
                quote.rental, quote.deposit, pickup, end);
            if (status < 0 || status > static_cast<int>(BookingStatus::CANCELLED))
                throw std::invalid_argument("Unknown saved booking status");
            booking.status = static_cast<BookingStatus>(status);
            quote.pickup = time(pickup);
            quote.ends = time(end);
            if (version >= 4) {
                std::size_t units;
                read(in, units);
                if (units && (booking.quantity < 1 || units != static_cast<std::size_t>(booking.quantity)))
                    throw std::invalid_argument("Invalid saved unit assignment");
                for (std::size_t unitIndex = 0; unitIndex < units; ++unitIndex) {
                    int unit;
                    read(in, unit);
                    fulfillment.requireUnit(booking.listing, unit);
                    if (std::ranges::find(booking.units, unit) != booking.units.end())
                        throw std::invalid_argument("Duplicate unit in saved booking");
                    booking.units.push_back(unit);
                }
                if (booking.status >= BookingStatus::CHECKED_OUT && booking.status <= BookingStatus::COMPLETED && booking.units.empty())
                    throw std::invalid_argument("Missing units in fulfilled booking");
            }
            if (version >= 5) {
                read(in, quote.hoursPerPeriod, quote.acceptedRate);
                if ((quote.hoursPerPeriod != 0 && quote.hoursPerPeriod != 1 && quote.hoursPerPeriod != 24) ||
                    quote.acceptedRate < 0 || quote.acceptedRate > 100000000)
                    throw std::invalid_argument("Invalid saved billing terms");
            }
            if (version >= 6) {
                read(in, quote.lateFeePerHour);
                if (quote.lateFeePerHour < 0 || quote.lateFeePerHour > 100000000)
                    throw std::invalid_argument("Invalid saved late fee rate");
            }
            if (version >= 7) read(in, std::quoted(booking.pickupLocation));
            if (version >= 8) {
                read(in, std::quoted(booking.offlineCustomer));
                if (booking.offline() && !booking.customer.empty())
                    throw std::invalid_argument("Invalid customer on saved offline rental");
            }
            bookings.restore(booking);
        }

        read(in, count);
        std::uint64_t lastEvent = 0;
        for (std::size_t i = 0; i < count; ++i) {
            ActivityEvent event{};
            int action;
            std::int64_t timestamp;
            read(in, event.key, event.booking, action, timestamp, std::quoted(event.customer),
                std::quoted(event.owner), std::quoted(event.actor), std::quoted(event.detail));
            if (action < 0 || action > static_cast<int>(Action::STOREFRONT_RESTORED))
                throw std::invalid_argument("Unknown saved audit action");
            event.action = static_cast<Action>(action);
            event.timestamp = time(timestamp);
            lastEvent = std::max(lastEvent, event.key);
            // Restore the audit entry directly. Publishing it again would duplicate inbox messages.
            audit.record(event);
        }
        // Continue after the last saved key so new events cannot reuse old notification IDs.
        events.resumeAfter(lastEvent);

        read(in, count);
        for (std::size_t i = 0; i < count; ++i) {
            Notification notice{};
            read(in, notice.key, notice.booking, std::quoted(notice.recipient), std::quoted(notice.text), notice.read);
            notifications.records.push_back(std::move(notice));
        }

        read(in, count);
        for (std::size_t i = 0; i < count; ++i) {
            int id;
            Payment payment{};
            read(in, id, std::quoted(payment.reference), payment.amount);
            billing.restoreRental(id, std::move(payment));
        }

        read(in, count);
        for (std::size_t i = 0; i < count; ++i) {
            int id;
            SubscriptionPayment record{};
            read(in, id, std::quoted(record.owner), std::quoted(record.payment.reference), record.payment.amount);
            billing.restoreSubscription(id, std::move(record));
        }
        if (version >= 3) {
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                std::string owner;
                BusinessApplication record;
                int status;
                read(in, std::quoted(owner), std::quoted(record.name), std::quoted(record.address), status,
                    std::quoted(record.note));
                if (status < 0 || status > static_cast<int>(Admission::CORRECTION))
                    throw std::invalid_argument("Unknown saved business application status");
                record.status = static_cast<Admission>(status);
                businesses.restoreApplication(std::move(owner), std::move(record));
            }

            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                SubscriptionPlan plan{};
                read(in, plan.id, std::quoted(plan.name), plan.fee, plan.listingLimit, plan.optionalServices);
                businesses.restorePlan(std::move(plan));
            }

            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int id, method, review;
                std::int64_t starts, ends;
                SubscriptionRequest entry{};
                auto& plan = entry.plan;
                read(in, id, std::quoted(entry.owner), plan.id, std::quoted(plan.name), plan.fee, plan.listingLimit,
                    plan.optionalServices, method, std::quoted(entry.payment.reference), entry.payment.amount,
                    review, std::quoted(entry.note), entry.invoice, starts, ends);
                if (method < static_cast<int>(PaymentMethod::BKASH) || method > static_cast<int>(PaymentMethod::BANK_TRANSFER)
                    || review < 0 || review > static_cast<int>(PaymentReview::REJECTED))
                    throw std::invalid_argument("Unknown saved subscription payment method or status");
                entry.method = static_cast<PaymentMethod>(method);
                entry.review = static_cast<PaymentReview>(review);
                entry.starts = time(starts);
                entry.ends = time(ends);
                businesses.restoreRequest(id, std::move(entry));
            }
        }
        if (version >= 4) {
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int listing, unit;
                std::size_t entries;
                read(in, listing, unit, entries);
                for (std::size_t index = 0; index < entries; ++index) {
                    UnitEntry entry{};
                    int action;
                    std::int64_t timestamp;
                    read(in, entry.booking, action, timestamp, std::quoted(entry.actor), std::quoted(entry.note));
                    if (action < 0 || action > static_cast<int>(UnitAction::STOCK_RESTORED))
                        throw std::invalid_argument("Unknown saved Unit Passport action");
                    entry.action = static_cast<UnitAction>(action);
                    entry.time = time(timestamp);
                    fulfillment.restoreEntry(listing, unit, std::move(entry));
                }
            }
        } else {
            fulfillment.allocateLegacy(RentalTimePolicy::instance().now());
        }
        if (version >= 5) {
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int booking, status;
                std::int64_t ends;
                ExtensionRequest request{};
                read(in, booking, ends, request.charge, status);
                if (status < 0 || status > static_cast<int>(ExtensionStatus::REJECTED) || request.charge < 0)
                    throw std::invalid_argument("Invalid saved extension request");
                request.ends = time(ends);
                request.status = static_cast<ExtensionStatus>(status);
                changes.restoreExtension(booking, request);
            }
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int booking;
                Payment refund{};
                read(in, booking, std::quoted(refund.reference), refund.amount);
                if (refund.amount != billing.refundDue(bookings.get(booking)) || refund.amount <= 0)
                    throw std::invalid_argument("Invalid saved cancellation refund");
                billing.restoreRefund(booking, std::move(refund));
            }
        }
        if (version >= 6) {
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                std::string owner;
                Money rate;
                read(in, std::quoted(owner), rate);
                settlement.restoreRate(std::move(owner), rate);
            }
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int booking;
                ReturnDispute dispute;
                read(in, booking, std::quoted(dispute.filedBy), std::quoted(dispute.reason),
                    std::quoted(dispute.decision), dispute.resolvedFee);
                settlement.restoreDispute(booking, std::move(dispute));
            }
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int booking;
                std::int64_t timestamp;
                ReturnSettlement record;
                read(in, booking, record.amounts.lateFee, record.amounts.depositReturn, record.amounts.balanceDue,
                    std::quoted(record.reference), timestamp);
                record.recordedAt = time(timestamp);
                settlement.restoreSettlement(booking, std::move(record));
            }
        }
        if (version >= 7) {
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int id;
                Branch branch;
                read(in, id, std::quoted(branch.owner), std::quoted(branch.name), std::quoted(branch.address));
                catalog.restoreBranch(id, std::move(branch));
            }

            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int mode;
                std::string owner;
                Storefront profile;
                read(in, std::quoted(owner), std::quoted(profile.description), mode);
                if (mode < 0 || mode > static_cast<int>(ConfirmationMode::INSTANT))
                    throw std::invalid_argument("Invalid saved business confirmation mode");
                profile.mode = static_cast<ConfirmationMode>(mode);
                catalog.restoreProfile(std::move(owner), std::move(profile));
            }

            for (const auto& [id, listing] : inventory.all())
                catalog.requireBranch(listing.owner, listing.catalog.branch);
        }
        if (version >= 9) {
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                std::string customer;
                std::size_t size;
                read(in, std::quoted(customer), size);
                std::vector<CartLine> cart;
                for (std::size_t j = 0; j < size; ++j) {
                    CartLine item{};
                    std::int64_t pickup;
                    std::size_t services;
                    read(in, item.listing, item.quantity, item.periods, item.hoursPerPeriod, pickup, services);
                    if (item.hoursPerPeriod != 1 && item.hoursPerPeriod != 24)
                        throw std::invalid_argument("Invalid saved cart billing mode");
                    item.pickup = time(pickup);
                    for (std::size_t k = 0; k < services; ++k) {
                        std::string name;
                        read(in, std::quoted(name));
                        item.services.push_back(std::move(name));
                    }
                    cart.push_back(std::move(item));
                }
                orders.restoreCart(std::move(customer), std::move(cart));
            }
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                int id;
                std::int64_t placed;
                std::size_t groups;
                CustomerOrder order;
                read(in, id, std::quoted(order.customer), placed, groups);
                order.placedAt = time(placed);
                for (std::size_t j = 0; j < groups; ++j) {
                    SupplierBooking group;
                    std::size_t size;
                    read(in, std::quoted(group.owner), std::quoted(group.business), std::quoted(group.pickup), group.branch, size);
                    for (std::size_t k = 0; k < size; ++k) {
                        int booking;
                        read(in, booking);
                        group.bookings.push_back(booking);
                    }
                    order.suppliers.push_back(std::move(group));
                }
                orders.restoreOrder(id, std::move(order));
            }
        }
        if (version >= 10) {
            bool checked;
            read(in, checked);
            if (checked) {
                std::int64_t seconds;
                AvailabilityCheckRecord record{};
                read(in, seconds, record.expiredHolds, record.reservations, record.flagged);
                record.at = time(seconds);
                availability.restore(record);
            }
        }
        if (version >= 11) {
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                std::string id, reason;
                read(in, std::quoted(id), std::quoted(reason));
                access.restoreBookingRestriction(id, std::move(reason));
            }
            read(in, count);
            for (std::size_t i = 0; i < count; ++i) {
                std::string id, reason;
                read(in, std::quoted(id), std::quoted(reason));
                businesses.restoreStorefrontPause(id, std::move(reason));
            }
        }
        in >> std::ws;
        if (!in.eof()) throw std::invalid_argument("Unexpected data in the local RentHub database");
    }
};
