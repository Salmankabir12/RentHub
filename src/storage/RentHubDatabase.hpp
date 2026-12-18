#pragma once
#include "RentHubState.hpp"
#include "RentHubTables.hpp"
#include <cstdlib>
#include <iomanip>
#include <map>
#include <memory>
#include <sstream>

// Stores RentHub in MySQL-compatible tables on TiDB Cloud.
//
// - The constructor connects, creates the database and tables on first use, and reads every table.
// - snapshot() hands those rows to RentHubState::restore() in the format it already validates,
//   so none of the business classes had to change.
// - save() rewrites the tables from the in-memory objects inside one transaction. renthub_meta.revision
//   keeps the same optimistic locking as before: if another terminal or web request saved first,
//   this session gets the same "saved newer data" error instead of overwriting it.
//
// The deployment uses a verified TLS connection configured
// with the environment variables RENTHUB_DB_HOST, RENTHUB_DB_PORT, RENTHUB_DB_USER, RENTHUB_DB_PASSWORD.
class RentHubDatabase {
    db::ConnectionConfig config;
    std::unique_ptr<db::MySqlConnection> connection;
    std::int64_t revision = 0;
    std::string saved;

    static std::string setting(const char* name, const char* fallback) {
        const char* value = std::getenv(name);
        return value ? value : fallback;
    }

    db::MySqlConnection& link() {
        if (!connection || connection->broken()) connection = std::make_unique<db::MySqlConnection>(config);
        return *connection;
    }

    void createTables() {
        {
            db::MySqlConnection server(config, false);
            server.query("CREATE DATABASE IF NOT EXISTS `" + config.database +
                "` CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci");
        }
        connection.reset();
        auto& c = link();
        for (const char* statement : tables::schema) c.query(std::string(statement) + tables::tableOptions);
        c.query("INSERT IGNORE INTO renthub_meta (id, revision) VALUES (1, 0)");
    }

    void writeTables(const RentHubState& state);
    std::string readTables();

public:
    static db::ConnectionConfig settings(const std::string& name) {
        if (name.empty() || name.size() > 64 || name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
            throw std::invalid_argument("Database name must use 1-64 letters, digits or underscores");
        db::ConnectionConfig result;
        result.host = setting("RENTHUB_DB_HOST", "127.0.0.1");
        const auto port = setting("RENTHUB_DB_PORT", "4000");
        if (port.empty() || port.size()>5 || port.find_first_not_of("0123456789")!=std::string::npos ||
            std::stoi(port)<1 || std::stoi(port)>65535) throw std::invalid_argument("Invalid database port");
        result.port = std::stoi(port);
        result.user = setting("RENTHUB_DB_USER", "root");
        result.password = setting("RENTHUB_DB_PASSWORD", "");
        result.database = name;
        return result;
    }

    static bool exists(const std::string& name) {
        db::MySqlConnection server(settings(name), false);
        return !server.query("SELECT SCHEMA_NAME FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = ?", {name}).empty();
    }

    // Creates an empty database; fails if the name is already taken (used for backups).
    static void createNew(const std::string& name) {
        db::MySqlConnection server(settings(name), false);
        server.query("CREATE DATABASE `" + name + "` CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci");
    }

    static void drop(const std::string& name) {
        db::MySqlConnection server(settings(name), false);
        server.query("DROP DATABASE IF EXISTS `" + name + "`");
    }

    explicit RentHubDatabase(const std::string& name, bool createIfMissing = true) : config(settings(name)) {
        try {
            saved = readTables();
        } catch (const db::DbError& error) {
            // 1049: unknown database, 1146: table missing. Anything else is a real error.
            if (!createIfMissing || (error.code != 1049 && error.code != 1146)) throw;
            createTables();
            saved = readTables();
        }
    }

    std::string snapshot() const { return saved; }

    void save(const RentHubState& state) {
        auto text = state.snapshot();
        if (text == saved) return;
        auto& c = link();
        c.query("START TRANSACTION");
        try {
            const auto meta = c.query("SELECT revision FROM renthub_meta WHERE id = 1 FOR UPDATE");
            if (meta.empty() || meta.first().i64("revision") != revision)
                throw std::runtime_error("Another RentHub session saved newer data. Restart this session to reload it.");
            writeTables(state);
            c.query("UPDATE renthub_meta SET revision = revision + 1 WHERE id = 1");
            c.query("COMMIT");
        } catch (...) {
            try { if (!c.broken()) c.query("ROLLBACK"); } catch (...) {}
            throw;
        }
        ++revision;
        saved = std::move(text);
    }
};

// ---------- objects -> rows ----------
inline void RentHubDatabase::writeTables(const RentHubState& state) {
    using tables::Insert;
    using tables::taka;
    using tables::datetime;
    using tables::utf8;
    using tables::label;
    auto& c = link();
    for (const char* table : tables::clearOrder) c.query(std::string("DELETE FROM ") + table);
    const auto when = [](RentalTime time) { return datetime(time.time_since_epoch().count()); };
    const auto optionalId = [](int id) -> db::Param { if (id) return id; return nullptr; };
    const auto optionalUser = [](const std::string& id) -> db::Param { if (id.empty()) return nullptr; return utf8(id); };

    Insert accounts(c, "user_account", "user_id, role, password_salt, password_hash, account_status");
    Insert profiles(c, "customer_profile", "user_id, full_name, phone, address, identification_ref");
    const AccountDetails empty;
    // Singleton - Save the accounts owned by this process so another launch can rebuild them.
    for (const auto& [id, account] : AccountRegistry::instance().all()) {
        const auto* found = state.access.findDetails(id);
        const auto& record = found ? *found : empty;
        const auto& p = record.profile;
        const char* status = state.access.allBookingRestrictions().contains(id) ? "BOOKING_RESTRICTED"
            : record.password.hash.empty() ? "PENDING_ACTIVATION" : "ACTIVE";
        accounts.row({utf8(id), label(tables::roles, static_cast<int>(account->role())),
            utf8(record.password.salt), utf8(record.password.hash), status});
        if (!p.fullName.empty() || !p.phone.empty() || !p.address.empty() || !p.identificationReference.empty())
            profiles.row({utf8(id), utf8(p.fullName), utf8(p.phone), utf8(p.address), utf8(p.identificationReference)});
    }
    accounts.flush();
    profiles.flush();

    Insert restrictions(c, "customer_booking_restriction", "user_id, reason");
    for (const auto& [id, reason] : state.access.allBookingRestrictions()) restrictions.row({utf8(id), utf8(reason)});
    restrictions.flush();

    Insert businesses(c, "business", "business_owner_id, name, address, approval_status, review_notes");
    for (const auto& [owner, entry] : state.businesses.allApplications())
        businesses.row({utf8(owner), utf8(entry.name), utf8(entry.address),
            label(tables::admissions, static_cast<int>(entry.status)), utf8(entry.note)});
    businesses.flush();

    Insert storefronts(c, "storefront_profile", "business_owner_id, description, confirmation_mode");
    for (const auto& [owner, profile] : state.catalog.allProfiles())
        storefronts.row({utf8(owner), utf8(profile.description),
            label(tables::confirmationModes, static_cast<int>(profile.mode))});
    storefronts.flush();

    Insert pauses(c, "storefront_pause", "business_owner_id, reason");
    for (const auto& [id, reason] : state.businesses.allStorefrontPauses()) pauses.row({utf8(id), utf8(reason)});
    pauses.flush();

    Insert rates(c, "late_fee_policy", "business_owner_id, late_fee_per_hour");
    for (const auto& [owner, rate] : state.settlement.allRates()) rates.row({utf8(owner), taka(rate)});
    rates.flush();

    Insert plans(c, "plan_version", "plan_version_id, plan_name, monthly_fee, listing_limit, optional_services");
    for (const auto& [id, plan] : state.businesses.allPlans())
        plans.row({id, utf8(plan.name), taka(plan.fee), plan.listingLimit, plan.optionalServices});
    plans.flush();

    Insert subscriptions(c, "subscription", "subscription_id, business_owner_id, plan_version_id, plan_name, "
        "monthly_fee, listing_limit, optional_services, payment_method, payment_reference, payment_amount, "
        "review_status, review_note, invoice_number, starts_at, ends_at");
    for (const auto& [id, entry] : state.businesses.allRequests())
        subscriptions.row({id, utf8(entry.owner), entry.plan.id, utf8(entry.plan.name), taka(entry.plan.fee),
            entry.plan.listingLimit, entry.plan.optionalServices,
            label(tables::paymentMethods, static_cast<int>(entry.method)), utf8(entry.payment.reference),
            taka(entry.payment.amount), label(tables::reviews, static_cast<int>(entry.review)), utf8(entry.note),
            entry.invoice, when(entry.starts), when(entry.ends)});
    subscriptions.flush();

    Insert subscriptionPayments(c, "subscription_payment", "subscription_id, business_owner_id, reference, amount");
    for (const auto& [id, record] : state.billing.subscriptionPayments())
        subscriptionPayments.row({id, utf8(record.owner), utf8(record.payment.reference), taka(record.payment.amount)});
    subscriptionPayments.flush();

    Insert branches(c, "branch", "branch_id, business_owner_id, name, address");
    for (const auto& [id, branch] : state.catalog.allBranches())
        branches.row({id, utf8(branch.owner), utf8(branch.name), utf8(branch.address)});
    branches.flush();

    Insert listings(c, "equipment_listing", "listing_id, business_owner_id, branch_id, category, title, description, "
        "stock_quantity, hourly_rate, daily_rate, deposit, instant_confirmation");
    Insert services(c, "listing_optional_service", "listing_id, position, service_name, price");
    for (const auto& [id, listing] : state.inventory.all()) {
        listings.row({id, utf8(listing.owner), optionalId(listing.catalog.branch),
            label(tables::categories, static_cast<int>(listing.catalog.category)), utf8(listing.name),
            utf8(listing.catalog.description), listing.stock, taka(listing.hourly), taka(listing.daily),
            taka(listing.deposit), listing.instant});
        int position = 0;
        for (const auto& service : listing.services) services.row({id, position++, utf8(service.name), taka(service.price)});
    }
    listings.flush();
    services.flush();

    Insert bookings(c, "booking", "booking_id, customer_user_id, business_owner_id, listing_id, equipment_title, "
        "quantity, status, start_at, end_at, pickup_location, offline_customer");
    Insert quotes(c, "quote", "booking_id, base_amount, rental_amount, deposit, hours_per_period, accepted_rate, late_fee_per_hour");
    Insert units(c, "unit_allocation", "booking_id, position, unit_number");
    for (const auto& [id, booking] : state.bookings.all()) {
        const auto& q = booking.quote;
        bookings.row({id, optionalUser(booking.customer), utf8(booking.owner), optionalId(booking.listing),
            utf8(booking.equipment), booking.quantity, label(tables::bookingStatuses, static_cast<int>(booking.status)),
            when(q.pickup), when(q.ends), utf8(booking.pickupLocation), utf8(booking.offlineCustomer)});
        quotes.row({id, taka(q.base), taka(q.rental), taka(q.deposit), q.hoursPerPeriod, taka(q.acceptedRate),
            taka(q.lateFeePerHour)});
        int position = 0;
        for (const int unit : booking.units) units.row({id, position++, unit});
    }
    bookings.flush();
    quotes.flush();
    units.flush();

    Insert inspections(c, "unit_inspection", "listing_id, unit_number, position, booking_id, stage, recorded_at, recorded_by, checklist");
    for (const auto& [key, entries] : state.fulfillment.allPassports()) {
        int position = 0;
        for (const auto& entry : entries)
            inspections.row({key.first, key.second, position++, optionalId(entry.booking),
                label(tables::unitStages, static_cast<int>(entry.action)), when(entry.time), utf8(entry.actor), utf8(entry.note)});
    }
    inspections.flush();

    Insert payments(c, "rental_payment", "booking_id, position, reference, amount");
    for (const auto& [id, list] : state.billing.rentalPayments()) {
        int position = 0;
        for (const auto& payment : list) payments.row({id, position++, utf8(payment.reference), taka(payment.amount)});
    }
    payments.flush();

    Insert refunds(c, "rental_refund", "booking_id, reference, amount");
    for (const auto& [id, refund] : state.billing.rentalRefunds()) refunds.row({id, utf8(refund.reference), taka(refund.amount)});
    refunds.flush();

    Insert extensions(c, "booking_extension", "booking_id, requested_end_at, charge, status");
    for (const auto& [id, request] : state.changes.allExtensions())
        extensions.row({id, when(request.ends), taka(request.charge),
            label(tables::extensionStatuses, static_cast<int>(request.status))});
    extensions.flush();

    Insert disputes(c, "return_dispute", "booking_id, filed_by, reason, decision, resolved_fee");
    for (const auto& [id, dispute] : state.settlement.allDisputes())
        disputes.row({id, utf8(dispute.filedBy), utf8(dispute.reason), utf8(dispute.decision), taka(dispute.resolvedFee)});
    disputes.flush();

    Insert settlements(c, "return_settlement", "booking_id, late_fee, deposit_return, balance_due, reference, recorded_at");
    for (const auto& [id, record] : state.settlement.allSettlements())
        settlements.row({id, taka(record.amounts.lateFee), taka(record.amounts.depositReturn),
            taka(record.amounts.balanceDue), utf8(record.reference), when(record.recordedAt)});
    settlements.flush();

    Insert orders(c, "customer_order", "order_id, customer_user_id, created_at");
    Insert groups(c, "order_supplier_group", "order_id, position, business_owner_id, business_name, pickup_location, branch_id");
    Insert orderBookings(c, "order_booking", "order_id, group_position, position, booking_id");
    for (const auto& [id, order] : state.orders.allOrders()) {
        orders.row({id, utf8(order.customer), when(order.placedAt)});
        int groupPosition = 0;
        for (const auto& group : order.suppliers) {
            groups.row({id, groupPosition, utf8(group.owner), utf8(group.business), utf8(group.pickup), group.branch});
            int position = 0;
            for (const int booking : group.bookings) orderBookings.row({id, groupPosition, position++, booking});
            ++groupPosition;
        }
    }
    orders.flush();
    groups.flush();
    orderBookings.flush();

    Insert carts(c, "cart_item", "customer_user_id, position, listing_id, quantity, periods, hours_per_period, pickup_at");
    Insert cartServices(c, "cart_item_service", "customer_user_id, item_position, position, service_name");
    for (const auto& [customer, cart] : state.orders.allCarts()) {
        int itemPosition = 0;
        for (const auto& item : cart) {
            carts.row({utf8(customer), itemPosition, item.listing, item.quantity, item.periods, item.hoursPerPeriod, when(item.pickup)});
            int position = 0;
            for (const auto& service : item.services) cartServices.row({utf8(customer), itemPosition, position++, utf8(service)});
            ++itemPosition;
        }
    }
    carts.flush();
    cartServices.flush();

    Insert audit(c, "audit_entry", "entry_number, event_key, booking_id, action, occurred_at, customer_user_id, "
        "owner_user_id, actor_user_id, detail");
    int entry = 0;
    // Observer - Store every audit event, including ones that produced no inbox entry.
    for (const auto& event : state.audit.records)
        audit.row({++entry, event.key, event.booking, label(tables::actions, static_cast<int>(event.action)),
            datetime(std::chrono::floor<std::chrono::seconds>(event.timestamp).time_since_epoch().count()),
            utf8(event.customer), utf8(event.owner), utf8(event.actor), utf8(event.detail)});
    audit.flush();

    Insert notices(c, "notification", "notification_number, event_key, booking_id, recipient_user_id, message, is_read");
    int number = 0;
    // Save notices separately to preserve each recipient's read status across sign-ins.
    for (const auto& notice : state.notifications.records)
        notices.row({++number, notice.key, notice.booking, utf8(notice.recipient), utf8(notice.text), notice.read});
    notices.flush();

    if (const auto& check = state.availability.lastCheck())
        c.query("INSERT INTO daily_availability_check (id, checked_at, expired_holds, reservations, flagged) "
            "VALUES (1, ?, ?, ?, ?)", {when(check->at), check->expiredHolds, check->reservations, check->flagged});
}

// ---------- rows -> the text format RentHubState::restore() reads ----------
inline std::string RentHubDatabase::readTables() {
    using tables::paisa;
    using tables::seconds;
    using tables::value;
    auto& c = link();
    c.query("START TRANSACTION"); // every SELECT sees the same saved moment
    struct Finish {
        db::MySqlConnection& c;
        ~Finish() { try { if (!c.broken()) c.query("COMMIT"); } catch (...) {} }
    } finish{c};

    const auto meta = c.query("SELECT revision FROM renthub_meta WHERE id = 1");
    if (meta.empty()) throw db::DbError(1146, "RentHub tables are missing");
    revision = meta.first().i64("revision");
    if (revision == 0) return ""; // nothing saved yet: same as an empty SQLite file before

    std::ostringstream out;
    const auto q = [](const db::Row& row, const char* column) {
        std::ostringstream text;
        text << std::quoted(row.str(column));
        return text.str();
    };
    const auto money = [](const db::Row& row, const char* column) { return paisa(row.str(column)); };
    const auto time = [](const db::Row& row, const char* column) { return seconds(row.str(column)); };
    const auto id = [](const db::Row& row, const char* column) { return row.isNull(column) ? 0 : row.i64(column); };
    out << 11 << '\n'; // RentHubState format version

    auto rows = c.query("SELECT a.user_id, a.role, a.password_salt, a.password_hash, p.full_name, p.phone, p.address, "
        "p.identification_ref FROM user_account a LEFT JOIN customer_profile p ON p.user_id = a.user_id ORDER BY a.user_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << q(r, "user_id") << ' ' << value(tables::roles, r.str("role")) << ' ' << q(r, "password_salt") << ' '
            << q(r, "password_hash") << ' ' << q(r, "full_name") << ' ' << q(r, "phone") << ' ' << q(r, "address") << ' '
            << q(r, "identification_ref") << '\n';

    std::map<std::int64_t, std::vector<db::Row>> serviceRows;
    for (auto& r : c.query("SELECT * FROM listing_optional_service ORDER BY listing_id, position").rows)
        serviceRows[r.i64("listing_id")].push_back(r);
    rows = c.query("SELECT * FROM equipment_listing ORDER BY listing_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows) {
        const auto& list = serviceRows[r.i64("listing_id")];
        out << r.i64("listing_id") << ' ' << q(r, "business_owner_id") << ' ' << q(r, "title") << ' '
            << r.i64("stock_quantity") << ' ' << money(r, "hourly_rate") << ' ' << money(r, "daily_rate") << ' '
            << money(r, "deposit") << ' ' << r.i64("instant_confirmation") << ' ' << list.size() << ' '
            << id(r, "branch_id") << ' ' << value(tables::categories, r.str("category")) << ' ' << q(r, "description") << '\n';
        for (const auto& s : list) out << q(s, "service_name") << ' ' << money(s, "price") << '\n';
    }

    std::map<std::int64_t, std::vector<std::int64_t>> unitRows;
    for (auto& r : c.query("SELECT * FROM unit_allocation ORDER BY booking_id, position").rows)
        unitRows[r.i64("booking_id")].push_back(r.i64("unit_number"));
    rows = c.query("SELECT b.*, q.base_amount, q.rental_amount, q.deposit, q.hours_per_period, q.accepted_rate, "
        "q.late_fee_per_hour FROM booking b JOIN quote q ON q.booking_id = b.booking_id ORDER BY b.booking_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows) {
        const auto& units = unitRows[r.i64("booking_id")];
        out << r.i64("booking_id") << ' ' << q(r, "customer_user_id") << ' ' << q(r, "business_owner_id") << ' '
            << q(r, "equipment_title") << ' ' << value(tables::bookingStatuses, r.str("status")) << ' '
            << id(r, "listing_id") << ' ' << r.i64("quantity") << ' ' << money(r, "base_amount") << ' '
            << money(r, "rental_amount") << ' ' << money(r, "deposit") << ' ' << time(r, "start_at") << ' '
            << time(r, "end_at") << ' ' << units.size();
        for (const auto unit : units) out << ' ' << unit;
        out << ' ' << r.i64("hours_per_period") << ' ' << money(r, "accepted_rate") << ' ' << money(r, "late_fee_per_hour")
            << ' ' << q(r, "pickup_location") << ' ' << q(r, "offline_customer") << '\n';
    }

    rows = c.query("SELECT * FROM audit_entry ORDER BY entry_number");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << static_cast<std::uint64_t>(r.i64("event_key")) << ' ' << r.i64("booking_id") << ' '
            << value(tables::actions, r.str("action")) << ' ' << time(r, "occurred_at") << ' ' << q(r, "customer_user_id")
            << ' ' << q(r, "owner_user_id") << ' ' << q(r, "actor_user_id") << ' ' << q(r, "detail") << '\n';

    rows = c.query("SELECT * FROM notification ORDER BY notification_number");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << static_cast<std::uint64_t>(r.i64("event_key")) << ' ' << r.i64("booking_id") << ' '
            << q(r, "recipient_user_id") << ' ' << q(r, "message") << ' ' << r.i64("is_read") << '\n';

    rows = c.query("SELECT * FROM rental_payment ORDER BY booking_id, position");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("booking_id") << ' ' << q(r, "reference") << ' ' << money(r, "amount") << '\n';

    rows = c.query("SELECT * FROM subscription_payment ORDER BY subscription_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("subscription_id") << ' ' << q(r, "business_owner_id") << ' ' << q(r, "reference") << ' '
            << money(r, "amount") << '\n';

    rows = c.query("SELECT * FROM business ORDER BY business_owner_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << q(r, "business_owner_id") << ' ' << q(r, "name") << ' ' << q(r, "address") << ' '
            << value(tables::admissions, r.str("approval_status")) << ' ' << q(r, "review_notes") << '\n';

    rows = c.query("SELECT * FROM plan_version ORDER BY plan_version_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("plan_version_id") << ' ' << q(r, "plan_name") << ' ' << money(r, "monthly_fee") << ' '
            << r.i64("listing_limit") << ' ' << r.i64("optional_services") << '\n';

    rows = c.query("SELECT * FROM subscription ORDER BY subscription_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("subscription_id") << ' ' << q(r, "business_owner_id") << ' ' << r.i64("plan_version_id") << ' '
            << q(r, "plan_name") << ' ' << money(r, "monthly_fee") << ' ' << r.i64("listing_limit") << ' '
            << r.i64("optional_services") << ' ' << value(tables::paymentMethods, r.str("payment_method")) << ' '
            << q(r, "payment_reference") << ' ' << money(r, "payment_amount") << ' '
            << value(tables::reviews, r.str("review_status")) << ' ' << q(r, "review_note") << ' '
            << r.i64("invoice_number") << ' ' << time(r, "starts_at") << ' ' << time(r, "ends_at") << '\n';

    rows = c.query("SELECT * FROM unit_inspection ORDER BY listing_id, unit_number, position");
    std::map<std::pair<std::int64_t, std::int64_t>, std::vector<const db::Row*>> passports;
    for (const auto& r : rows.rows) passports[{r.i64("listing_id"), r.i64("unit_number")}].push_back(&r);
    out << passports.size() << '\n';
    for (const auto& [key, entries] : passports) {
        out << key.first << ' ' << key.second << ' ' << entries.size() << '\n';
        for (const auto* r : entries)
            out << id(*r, "booking_id") << ' ' << value(tables::unitStages, r->str("stage")) << ' '
                << time(*r, "recorded_at") << ' ' << q(*r, "recorded_by") << ' ' << q(*r, "checklist") << '\n';
    }

    rows = c.query("SELECT * FROM booking_extension ORDER BY booking_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("booking_id") << ' ' << time(r, "requested_end_at") << ' ' << money(r, "charge") << ' '
            << value(tables::extensionStatuses, r.str("status")) << '\n';

    rows = c.query("SELECT * FROM rental_refund ORDER BY booking_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("booking_id") << ' ' << q(r, "reference") << ' ' << money(r, "amount") << '\n';

    rows = c.query("SELECT * FROM late_fee_policy ORDER BY business_owner_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows) out << q(r, "business_owner_id") << ' ' << money(r, "late_fee_per_hour") << '\n';

    rows = c.query("SELECT * FROM return_dispute ORDER BY booking_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("booking_id") << ' ' << q(r, "filed_by") << ' ' << q(r, "reason") << ' ' << q(r, "decision") << ' '
            << money(r, "resolved_fee") << '\n';

    rows = c.query("SELECT * FROM return_settlement ORDER BY booking_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("booking_id") << ' ' << money(r, "late_fee") << ' ' << money(r, "deposit_return") << ' '
            << money(r, "balance_due") << ' ' << q(r, "reference") << ' ' << time(r, "recorded_at") << '\n';

    rows = c.query("SELECT * FROM branch ORDER BY branch_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << r.i64("branch_id") << ' ' << q(r, "business_owner_id") << ' ' << q(r, "name") << ' ' << q(r, "address") << '\n';

    rows = c.query("SELECT * FROM storefront_profile ORDER BY business_owner_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows)
        out << q(r, "business_owner_id") << ' ' << q(r, "description") << ' '
            << value(tables::confirmationModes, r.str("confirmation_mode")) << '\n';

    std::map<std::pair<std::string, std::int64_t>, std::vector<std::string>> cartServices;
    for (auto& r : c.query("SELECT * FROM cart_item_service ORDER BY customer_user_id, item_position, position").rows)
        cartServices[{r.str("customer_user_id"), r.i64("item_position")}].push_back(r.str("service_name"));
    rows = c.query("SELECT * FROM cart_item ORDER BY customer_user_id, position");
    std::map<std::string, std::vector<const db::Row*>> carts;
    for (const auto& r : rows.rows) carts[r.str("customer_user_id")].push_back(&r);
    out << carts.size() << '\n';
    for (const auto& [customer, items] : carts) {
        out << std::quoted(customer) << ' ' << items.size() << '\n';
        for (const auto* r : items) {
            const auto& chosen = cartServices[{customer, r->i64("position")}];
            out << r->i64("listing_id") << ' ' << r->i64("quantity") << ' ' << r->i64("periods") << ' '
                << r->i64("hours_per_period") << ' ' << time(*r, "pickup_at") << ' ' << chosen.size();
            for (const auto& service : chosen) out << ' ' << std::quoted(service);
            out << '\n';
        }
    }

    std::map<std::pair<std::int64_t, std::int64_t>, std::vector<std::int64_t>> groupBookings;
    for (auto& r : c.query("SELECT * FROM order_booking ORDER BY order_id, group_position, position").rows)
        groupBookings[{r.i64("order_id"), r.i64("group_position")}].push_back(r.i64("booking_id"));
    std::map<std::int64_t, std::vector<db::Row>> groups;
    for (auto& r : c.query("SELECT * FROM order_supplier_group ORDER BY order_id, position").rows)
        groups[r.i64("order_id")].push_back(r);
    rows = c.query("SELECT * FROM customer_order ORDER BY order_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows) {
        const auto& list = groups[r.i64("order_id")];
        out << r.i64("order_id") << ' ' << q(r, "customer_user_id") << ' ' << time(r, "created_at") << ' '
            << list.size() << '\n';
        for (const auto& g : list) {
            const auto& booked = groupBookings[{g.i64("order_id"), g.i64("position")}];
            out << q(g, "business_owner_id") << ' ' << q(g, "business_name") << ' ' << q(g, "pickup_location") << ' '
                << g.i64("branch_id") << ' ' << booked.size();
            for (const auto booking : booked) out << ' ' << booking;
            out << '\n';
        }
    }

    rows = c.query("SELECT * FROM daily_availability_check WHERE id = 1");
    out << !rows.empty() << '\n';
    if (!rows.empty()) {
        const auto& r = rows.first();
        out << time(r, "checked_at") << ' ' << r.i64("expired_holds") << ' ' << r.i64("reservations") << ' '
            << r.i64("flagged") << '\n';
    }

    rows = c.query("SELECT * FROM customer_booking_restriction ORDER BY user_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows) out << q(r, "user_id") << ' ' << q(r, "reason") << '\n';

    rows = c.query("SELECT * FROM storefront_pause ORDER BY business_owner_id");
    out << rows.rows.size() << '\n';
    for (const auto& r : rows.rows) out << q(r, "business_owner_id") << ' ' << q(r, "reason") << '\n';
    return out.str();
}
