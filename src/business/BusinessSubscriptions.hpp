#pragma once
#include "../access/AccountRegistry.hpp"
#include "../billing/BillingDocuments.hpp"
#include "EquipmentInventory.hpp"
#include <algorithm>
#include <cctype>

enum class Admission { PENDING, APPROVED, REJECTED, CORRECTION };
enum class PaymentMethod { BKASH = 1, BANK_TRANSFER };
enum class PaymentReview { PENDING, VERIFIED, REJECTED };

inline const char* admissionName(Admission status) {
    switch (status) {
        case Admission::PENDING: return "Pending review";
        case Admission::APPROVED: return "Approved";
        case Admission::REJECTED: return "Rejected";
        case Admission::CORRECTION: return "Correction requested";
    }
    return "";
}

inline const char* paymentMethodName(PaymentMethod method) {
    return method == PaymentMethod::BKASH ? "bKash" : "Bank transfer";
}

struct BusinessApplication {
    std::string name, address, note;
    Admission status = Admission::PENDING;
};

struct SubscriptionPlan {
    int id;
    std::string name;
    Money fee;
    int listingLimit;
    bool optionalServices;
};

struct SubscriptionRequest {
    std::string owner;
    SubscriptionPlan plan;
    PaymentMethod method;
    Payment payment;
    PaymentReview review = PaymentReview::PENDING;
    std::string note;
    int invoice = 0;
    RentalTime starts{}, ends{};
};

class BusinessSubscriptions {
    const EquipmentInventory& inventory;
    BillingRecords& billing;
    ActivityPublisher& events;
    std::map<std::string, BusinessApplication> applications;
    std::map<int, SubscriptionPlan> plans{
        {1, {1, "Basic", 50000, 10, false}},
        {2, {2, "Plus", 100000, 50, true}}
    };
    std::map<std::string, std::string> storefrontPauses;
    std::map<int, SubscriptionRequest> requests;

    static void requireRole(const Account& account, Role role) {
        if (account.role() != role || !AccountRegistry::instance().isRegistered(account))
            throw std::invalid_argument("This operation requires a signed-in " + roleName(role));
    }

    static bool filled(const std::string& value, std::size_t limit) {
        return value.size() <= limit && value.find_first_not_of(" \r\n\t") != std::string::npos;
    }

    static std::string normalizedReference(std::string value) {
        const auto start = value.find_first_not_of(" \r\n\t");
        if (start == std::string::npos) return {};
        value = value.substr(start, value.find_last_not_of(" \r\n\t") - start + 1);
        std::ranges::transform(value, value.begin(), [](unsigned char ch) { return std::toupper(ch); });
        return value;
    }

    int listingCount(const std::string& owner) const {
        return static_cast<int>(std::ranges::count_if(inventory.all(), [&](const auto& entry) {
            return entry.second.owner == owner;
        }));
    }

    void requireApproved(const std::string& owner) const {
        const auto* application = findApplication(owner);
        if (!application || application->status != Admission::APPROVED)
            throw std::invalid_argument("An administrator must approve the business first");
    }

    void requireFits(const std::string& owner, const SubscriptionPlan& plan) const {
        if (listingCount(owner) > plan.listingLimit)
            throw std::invalid_argument("Your existing equipment exceeds this plan's listing limit");
    }

    static RentalTime nextMonth(RentalTime starts) {
        using namespace std::chrono;
        const auto date = floor<days>(starts);
        const year_month_day original{date};
        const auto targetMonth = original.year() / original.month() + months{1};
        const year_month_day sameDay{targetMonth / original.day()};
        const auto target = sameDay.ok() ? sys_days{sameDay} : sys_days{targetMonth / last};
        return target + (starts - date);
    }

    // Observer - Business events use booking 0. The owner is the affected account, while the actor
    // can be the administrator reviewing that application.
    void publish(Action action, const Account& actor, const std::string& owner, std::string detail = {}) {
        ActivityEvent event{0, action, "", owner, actor.id()};
        event.detail = std::move(detail);
        events.publishEvent(std::move(event));
    }

public:
    explicit BusinessSubscriptions(const EquipmentInventory& inventory, BillingRecords& billing, ActivityPublisher& events)
        : inventory(inventory), billing(billing), events(events) {}

    static constexpr Money monthlyFee = 100000; // BDT 1,000 in paisa

    bool approved(const std::string& owner) const {
        const auto* application = findApplication(owner);
        return application && application->status == Admission::APPROVED;
    }

    bool visible(const std::string& owner) const {
        return approved(owner) && !storefrontPause(owner);
    }

    // After the proxy checks equipment permission, the business still needs approval and an open store.
    void requireListingAccess(const Account& owner) const {
        requireRole(owner, Role::BUSINESS_OWNER);
        requireApproved(owner.id());
        requireStorefrontOpen(owner.id());
    }

    const auto& allApplications() const { return applications; }
    const auto& allPlans() const { return plans; }
    const auto& allRequests() const { return requests; }

    const BusinessApplication* findApplication(const std::string& owner) const {
        const auto it = applications.find(owner);
        return it == applications.end() ? nullptr : &it->second;
    }

    static void validateBusiness(const std::string& name, const std::string& address) {
        if (!filled(name, 120) || !filled(address, 240))
            throw std::invalid_argument("Enter a business name and address");
    }

    void submitApplication(const Account& owner, std::string name, std::string address) {
        requireRole(owner, Role::BUSINESS_OWNER);
        const auto* existing = findApplication(owner.id());
        if (existing && (existing->status == Admission::PENDING || existing->status == Admission::APPROVED))
            throw std::invalid_argument("This business already has a pending or approved application");
        validateBusiness(name, address);
        applications.insert_or_assign(owner.id(), BusinessApplication{std::move(name), std::move(address), ""});
        publish(Action::BUSINESS_SUBMITTED, owner, owner.id());
    }

    void decideApplication(const Account& admin, const std::string& owner, Admission decision, std::string note) {
        requireRole(admin, Role::PLATFORM_ADMINISTRATOR);
        const auto it = applications.find(owner);
        if (it == applications.end() || it->second.status != Admission::PENDING)
            throw std::invalid_argument("No pending business application for that owner");
        if (decision < Admission::APPROVED || decision > Admission::CORRECTION || note.size() > 240 ||
            (decision == Admission::CORRECTION && !filled(note, 240)))
            throw std::invalid_argument("Enter a valid decision and a reason when applicable");
        it->second.status = decision;
        it->second.note = std::move(note);
        // The audit entry identifies the reviewer. The owner receives the outcome and any review note.
        publish(Action::BUSINESS_REVIEWED, admin, owner, std::string(admissionName(decision)) + (it->second.note.empty() ? "" : " | " + it->second.note));
    }

    void updatePlan(const Account& admin, int id, Money fee, int listingLimit, bool optionalServices) {
        requireRole(admin, Role::PLATFORM_ADMINISTRATOR);
        const auto it = plans.find(id);
        if (it == plans.end() || fee <= 0 || listingLimit <= 0)
            throw std::invalid_argument("Enter a valid plan, price and listing limit");
        it->second.fee = fee;
        it->second.listingLimit = listingLimit;
        it->second.optionalServices = optionalServices;
        publish(Action::SUBSCRIPTION_PLAN_UPDATED, admin, "", it->second.name);
    }

    int submitPayment(const Account& owner, int planId, PaymentMethod method, Payment payment, RentalTime now) {
        requireRole(owner, Role::BUSINESS_OWNER);
        requireApproved(owner.id());
        requireStorefrontOpen(owner.id());
        const auto plan = plans.find(planId);
        if (plan == plans.end()) throw std::invalid_argument("Subscription plan not found");
        requireFits(owner.id(), plan->second);
        payment.reference = normalizedReference(std::move(payment.reference));
        if (!filled(payment.reference, 80) || payment.amount != plan->second.fee ||
            (method != PaymentMethod::BKASH && method != PaymentMethod::BANK_TRANSFER))
            throw std::invalid_argument("Enter a payment method, reference and the exact plan fee");
        for (const auto& [id, item] : requests) {
            if (item.owner == owner.id() && (item.review == PaymentReview::PENDING ||
                (item.review == PaymentReview::VERIFIED && item.starts > now)))
                throw std::invalid_argument("You already have a pending payment or paid future term");
            if (item.review == PaymentReview::PENDING && item.payment.reference == payment.reference)
                throw std::invalid_argument("Payment reference already submitted");
        }
        for (const auto& [id, item] : billing.subscriptionPayments()) {
            if (normalizedReference(item.payment.reference) == payment.reference)
                throw std::invalid_argument("Subscription payment reference already recorded");
        }
        const int id = requests.empty() ? 1 : requests.rbegin()->first + 1;
        requests.emplace(id, SubscriptionRequest{owner.id(), plan->second, method, std::move(payment)});
        publish(Action::SUBSCRIPTION_SUBMITTED, owner, owner.id(), "Payment #" + std::to_string(id));
        return id;
    }

    int reviewPayment(const Account& admin, int id, bool verify, std::string note, RentalTime now) {
        requireRole(admin, Role::PLATFORM_ADMINISTRATOR);
        const auto it = requests.find(id);
        if (it == requests.end() || it->second.review != PaymentReview::PENDING)
            throw std::invalid_argument("Pending subscription payment not found");
        auto& request = it->second;
        if (!verify) {
            if (!filled(note, 240)) throw std::invalid_argument("Enter a reason for rejecting the payment");
            request.review = PaymentReview::REJECTED;
            request.note = std::move(note);
            publish(Action::SUBSCRIPTION_REJECTED, admin, request.owner, request.note);
            return 0;
        }
        requireApproved(request.owner);
        requireFits(request.owner, request.plan);
        const auto* owner = AccountRegistry::instance().find(request.owner);
        if (!owner) throw std::invalid_argument("Business account not found");
        auto start = now;
        for (const auto& [otherId, item] : requests) {
            if (item.owner == request.owner && item.review == PaymentReview::VERIFIED)
                start = std::max(start, item.ends);
        }
        // Save the verified payment ID. The invoice factory uses it later when the document is requested.
        request.invoice = billing.recordSubscription(admin, *owner, request.payment);
        request.starts = start;
        request.ends = nextMonth(start);
        request.review = PaymentReview::VERIFIED;
        publish(Action::SUBSCRIPTION_VERIFIED, admin, request.owner, "Invoice SI-" + std::to_string(request.invoice));
        return request.invoice;
    }

    const SubscriptionRequest* paidTerm(const std::string& owner, RentalTime now) const {
        const auto* application = findApplication(owner);
        if (!application || application->status != Admission::APPROVED) return nullptr;
        for (const auto& [id, item] : requests) {
            if (item.owner == owner && item.review == PaymentReview::VERIFIED && item.starts <= now && now < item.ends)
                return &item;
        }
        return nullptr;
    }

    const SubscriptionRequest* activeTerm(const std::string& owner, RentalTime now) const {
        return storefrontPause(owner) ? nullptr : paidTerm(owner, now);
    }

    const auto& allStorefrontPauses() const { return storefrontPauses; }

    const std::string* storefrontPause(const std::string& owner) const {
        const auto it = storefrontPauses.find(owner);
        return it == storefrontPauses.end() ? nullptr : &it->second;
    }

    void requireStorefrontOpen(const std::string& owner) const {
        if (storefrontPause(owner))
            throw std::invalid_argument("The storefront is paused by the administrator");
    }

    void restoreStorefrontPause(const std::string& owner, std::string reason) {
        const auto* account = AccountRegistry::instance().find(owner);
        if (!account || account->role() != Role::BUSINESS_OWNER)
            throw std::invalid_argument("Storefront pauses require a registered business owner");
        if (reason.empty()) storefrontPauses.erase(owner);
        else storefrontPauses.insert_or_assign(owner, std::move(reason));
    }

    void requireListingCapacity(const Account& owner, RentalTime now) const {
        const int count = listingCount(owner.id());
        for (const auto& [id, item] : requests) {
            if (item.owner == owner.id() && item.review == PaymentReview::VERIFIED &&
                item.ends > now && count >= item.plan.listingLimit)
                throw std::invalid_argument("Your subscription plan's equipment listing limit has been reached");
        }
    }

    void restoreApplication(std::string owner, BusinessApplication application) {
        if (!applications.emplace(std::move(owner), std::move(application)).second)
            throw std::invalid_argument("Duplicate business application in the database");
    }

    void restorePlan(SubscriptionPlan plan) {
        plans.insert_or_assign(plan.id, std::move(plan));
    }

    void restoreRequest(int id, SubscriptionRequest request) {
        if (!requests.emplace(id, std::move(request)).second)
            throw std::invalid_argument("Duplicate subscription request in the database");
    }
};
