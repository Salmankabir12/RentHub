#pragma once
#include "../access/Account.hpp"
#include "../business/BookingService.hpp"
#include <iomanip>
#include <sstream>

// Display integer paisa as taka with two decimal digits on both kinds of document.
inline std::string bdt(Money amount) {
    std::ostringstream out;
    out << "BDT " << amount / 100 << '.' << std::setfill('0') << std::setw(2) << amount % 100;
    return out.str();
}

// A payment couples an amount to the business's payment reference.
struct Payment {
    std::string reference;
    Money amount;
};

// Subscription records identify the business paying the platform.
struct SubscriptionPayment {
    std::string owner;
    Payment payment;
};

// Factory Method - Both products provide a title and a way to write their own fields.
// The creator can print either product through this common interface.
class BillingDocument {
public:
    virtual ~BillingDocument() = default;
    virtual std::string title() const = 0;
    virtual void writeFields(std::ostream& out) const = 0;
};

// The base creator controls the printing sequence. Subclasses choose the document type.
class BillingDocumentCreator {
protected:
    // This is the factory method. Each override returns ownership of a new concrete product.
    virtual std::unique_ptr<BillingDocument> createDocument() const = 0;

public:
    virtual ~BillingDocumentCreator() = default;
    // Calling print() on either creator invokes its createDocument() override. The same output
    // stream can point to the terminal or the text buffer used for a browser download.
    void print(std::ostream& out) const {
        auto document = createDocument();
        out << '\n' << document->title() << '\n';
        document->writeFields(out);
    }
};

// Receipt product. It borrows the booking and payments for printing. A null refund pointer
// means that no cancellation refund has been recorded for this booking.
class RentalReceipt final : public BillingDocument {
    const Booking& booking;
    const std::vector<Payment>& payments;
    const Payment* refund;

public:
    RentalReceipt(const Booking& booking, const std::vector<Payment>& payments, const Payment* refund)
        : booking(booking), payments(payments), refund(refund) {}
    // Use the booking ID to identify the rental receipt.
    std::string title() const override { return "Rental payment receipt RR-" + std::to_string(booking.id); }
    // Show what the business received, followed by the recorded refund, refund due or unpaid balance.
    void writeFields(std::ostream& out) const override {
        Money paid = 0;
        for (const auto& payment : payments) paid += payment.amount;
        out << "Business: " << booking.owner << "\nCustomer: " << booking.customer
            << "\nEquipment: " << booking.equipment << "\nRental charge: " << bdt(booking.quote.rental)
            << "\nDeposit: " << bdt(booking.quote.deposit) << "\nAmount received: " << bdt(paid) << '\n';
        for (const auto& payment : payments)
            out << "Reference: " << payment.reference << " | " << bdt(payment.amount) << '\n';
        if (refund)
            out << "Refund recorded: " << bdt(refund->amount) << " | " << refund->reference << '\n';
        else if (booking.status == BookingStatus::CANCELLED)
            out << "Refund due: " << bdt(paid) << '\n';
        else
            out << "Outstanding: " << bdt(std::max<Money>(0, booking.quote.total() - paid)) << '\n';
    }
};

// The receipt creator keeps references to the data selected by printReceipt().
class RentalReceiptCreator final : public BillingDocumentCreator {
    const Booking& booking;
    const std::vector<Payment>& payments;
    const Payment* refund;

protected:
    // Build a RentalReceipt only when the inherited print() operation needs one.
    std::unique_ptr<BillingDocument> createDocument() const override {
        return std::make_unique<RentalReceipt>(booking, payments, refund);
    }

public:
    RentalReceiptCreator(const Booking& booking, const std::vector<Payment>& payments, const Payment* refund)
        : booking(booking), payments(payments), refund(refund) {}
};

// Invoice product. A verified platform payment is separate from the customer's equipment rental.
class SubscriptionInvoice final : public BillingDocument {
    int id;
    const SubscriptionPayment& record;

public:
    SubscriptionInvoice(int id, const SubscriptionPayment& record) : id(id), record(record) {}
    // The invoice number comes from the subscription payment record.
    std::string title() const override { return "Subscription invoice SI-" + std::to_string(id); }
    // Include the issuer, business, verified amount and reference for reconciliation.
    void writeFields(std::ostream& out) const override {
        out << "Issuer: RentHub\nBusiness: " << record.owner
            << "\nVerified amount: " << bdt(record.payment.amount)
            << "\nReference: " << record.payment.reference << '\n';
    }
};

// The invoice creator receives a verified payment record and its invoice ID.
class SubscriptionInvoiceCreator final : public BillingDocumentCreator {
    int id;
    const SubscriptionPayment& record;

protected:
    // Return the subscription-specific product through the same BillingDocument interface.
    std::unique_ptr<BillingDocument> createDocument() const override {
        return std::make_unique<SubscriptionInvoice>(id, record);
    }

public:
    SubscriptionInvoiceCreator(int id, const SubscriptionPayment& record) : id(id), record(record) {}
};

// Factory client. BillingRecords checks access and finds payment data before choosing a creator.
class BillingRecords {
    std::map<int, std::vector<Payment>> rentals;
    std::map<int, Payment> refunds;
    std::map<int, SubscriptionPayment> subscriptions;

public:
    // These read-only views supply payment history for saving and displaying records.
    const auto& rentalPayments() const { return rentals; }
    const auto& rentalRefunds() const { return refunds; }
    const auto& subscriptionPayments() const { return subscriptions; }

    // A booking can have multiple payments, for example after an extension. Sum all of them.
    Money paid(int booking) const {
        const auto it = rentals.find(booking);
        if (it == rentals.end()) return 0;
        Money total = 0;
        for (const auto& payment : it->second) total += payment.amount;
        return total;
    }

    // A cancelled rental owes no more rent. Any money to return is handled by refundDue().
    Money outstanding(const Booking& booking) const {
        return booking.status == BookingStatus::CANCELLED ? 0 : std::max<Money>(0, booking.quote.total() - paid(booking.id));
    }

    // Rebuild a booking's payment history without accepting a repeated reference on that booking.
    void restoreRental(int booking, Payment payment) {
        auto& entries = rentals[booking];
        if (std::ranges::any_of(entries, [&](const Payment& entry) { return entry.reference == payment.reference; }))
            throw std::invalid_argument("Rental payment reference already recorded");
        entries.push_back(std::move(payment));
    }

    // Keep one cancellation refund per booking to avoid recording the same refund twice.
    void restoreRefund(int booking, Payment payment) {
        if (!refunds.emplace(booking, std::move(payment)).second)
            throw std::invalid_argument("Cancellation refund already recorded");
    }

    // Restore the verified record under the positive ID used to retrieve its invoice.
    void restoreSubscription(int id, SubscriptionPayment record) {
        if (id < 1 || !subscriptions.emplace(id, std::move(record)).second)
            throw std::invalid_argument("Invalid subscription payment");
    }

    // Only these booking states allow the business to collect an outstanding payment.
    bool payable(const Booking& booking) const {
        return booking.status == BookingStatus::CONFIRMED || booking.status == BookingStatus::CHECKED_OUT ||
            booking.status == BookingStatus::RETURNED || booking.status == BookingStatus::COMPLETED;
    }

    // Route single payments through the same validation used for grouped orders.
    void recordRental(const Account& actor, const Booking& booking, std::string reference) {
        recordRentalGroup(actor, {&booking}, reference);
    }

    // Validate ownership and references for the entire group before adding any payments.
    // Skip fully paid items so an existing balance is never charged twice.
    void recordRentalGroup(const Account& actor, const std::vector<const Booking*>& group, const std::string& reference) {
        if (reference.find_first_not_of(" \t\r\n") == std::string::npos)
            throw std::invalid_argument("Payment reference required");
        std::vector<std::pair<int, Money>> pending;
        for (const auto* booking : group) {
            if (actor.role() != Role::BUSINESS_OWNER || actor.id() != booking->owner)
                throw std::invalid_argument("Only the supplying business can record this payment");
            if (!payable(*booking)) continue;
            const auto amount = outstanding(*booking);
            if (!amount) continue;
            const auto existing = rentals.find(booking->id);
            if (existing != rentals.end() && std::ranges::any_of(existing->second,
                [&](const Payment& payment) { return payment.reference == reference; }))
                throw std::invalid_argument("Rental payment reference already recorded");
            pending.emplace_back(booking->id, amount);
        }
        if (pending.empty()) throw std::invalid_argument("This booking has no payable outstanding amount");
        for (const auto& [id, amount] : pending) restoreRental(id, {reference, amount});
    }

    // A cancelled booking with payments needs a refund until that refund has been recorded.
    Money refundDue(const Booking& booking) const {
        if (booking.status != BookingStatus::CANCELLED || refunds.contains(booking.id)) return 0;
        return paid(booking.id);
    }

    // Confirm the supplier and a positive refund due before saving a reference for the receipt.
    void recordRefund(const Account& actor, const Booking& booking, std::string reference) {
        if (actor.role() != Role::BUSINESS_OWNER || actor.id() != booking.owner)
            throw std::invalid_argument("Only the supplying business can record this refund");
        const auto amount = refundDue(booking);
        if (!amount) throw std::invalid_argument("No cancellation refund is due on this booking");
        if (reference.find_first_not_of(" \t\r\n") == std::string::npos)
            throw std::invalid_argument("Refund reference required");
        restoreRefund(booking.id, {std::move(reference), amount});
    }

    // Receipt creation starts here. Only the booking's customer or supplier can request this document.
    void printReceipt(const Account& actor, const Booking& booking, std::ostream& out) const {
        if ((actor.role() != Role::CUSTOMER || actor.id() != booking.customer)
            && (actor.role() != Role::BUSINESS_OWNER || actor.id() != booking.owner))
            throw std::invalid_argument("This receipt belongs to another account");
        const auto entry = rentals.find(booking.id);
        if (entry == rentals.end()) throw std::invalid_argument("No payment recorded for this booking");
        const auto refund = refunds.find(booking.id);
        // Hand the receipt creator the payments and any refund. print() calls its factory method.
        RentalReceiptCreator(booking, entry->second, refund == refunds.end() ? nullptr : &refund->second).print(out);
    }

    // Allocate an invoice ID for a verified subscription payment. This path supports subscription
    // records separately from the current owner signup and approval flow.
    int recordSubscription(const Account& actor, const Account& owner, Payment payment) {
        if (actor.role() != Role::PLATFORM_ADMINISTRATOR || owner.role() != Role::BUSINESS_OWNER)
            throw std::invalid_argument("An administrator must verify a business owner payment");
        if (payment.amount <= 0 || payment.reference.empty())
            throw std::invalid_argument("A positive amount and payment reference are required");
        for (const auto& [id, entry] : subscriptions) {
            if (entry.payment.reference == payment.reference)
                throw std::invalid_argument("Subscription payment reference already recorded");
        }
        const int id = subscriptions.empty() ? 1 : subscriptions.rbegin()->first + 1;
        restoreSubscription(id, {owner.id(), std::move(payment)});
        return id;
    }

    // Only the paying business or an administrator may retrieve this invoice.
    void printInvoice(const Account& actor, int id, std::ostream& out) const {
        const auto entry = subscriptions.find(id);
        if (entry == subscriptions.end()) throw std::invalid_argument("Subscription invoice not found");
        if (actor.role() != Role::PLATFORM_ADMINISTRATOR
            && (actor.role() != Role::BUSINESS_OWNER || actor.id() != entry->second.owner))
            throw std::invalid_argument("This invoice belongs to another business");
        // The caller selects the invoice creator. Its inherited print() does the rest.
        SubscriptionInvoiceCreator(id, entry->second).print(out);
    }
};
