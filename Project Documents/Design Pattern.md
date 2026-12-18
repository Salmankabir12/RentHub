# Design Pattern · RentHub C++

Both the browser and terminal use these six implementations.

| Pattern | What it does | C++ files |
| --- | --- | --- |
| Strategy | Selects hourly or 24-hour rates and rental duration | [RentalWindow.hpp](../src/business/RentalWindow.hpp) |
| Decorator | Adds optional service fees to the rental charge | [RentalQuoteService.hpp](../src/business/RentalQuoteService.hpp) |
| Observer | Delivers rental events to the audit and notification subscribers | [ActivityPublisher.hpp](../src/activity/ActivityPublisher.hpp), [Observer.hpp](../src/activity/Observer.hpp), [NotificationSubscriber.hpp](../src/activity/NotificationSubscriber.hpp), [AuditSubscriber.hpp](../src/activity/AuditSubscriber.hpp) |
| Proxy | Checks role and ownership before calling a business operation | [ProtectedRentalOperations.hpp](../src/access/ProtectedRentalOperations.hpp), [RentalOperations.hpp](../src/access/RentalOperations.hpp) |
| Singleton | Shares the account directory and Bangladesh time policy within the process | [AccountRegistry.hpp](../src/access/AccountRegistry.hpp), [RentalWindow.hpp](../src/business/RentalWindow.hpp) |
| Factory Method | Creates role-specific accounts, rental receipts, and subscription invoices | [AccountCreator.hpp](../src/access/AccountCreator.hpp), [BillingDocuments.hpp](../src/billing/BillingDocuments.hpp) |

## 1. Strategy

`RentalWindow → Billing → HourlyBilling / DailyBilling`

The selected billing object determines how many hours a period covers and which rate to use.

```cpp
class Billing {
public:
    virtual ~Billing() = default;
    virtual int hours(int periods) const = 0;
    virtual Money rate(Money hourly, Money daily) const = 0;
};
```

**Demo.** Quote two hourly periods and two daily periods with the same pickup time. The daily quote uses two 24-hour periods.

## 2. Decorator

`RentalCharge → BaseCharge → WithOptionalService`

The quote starts with the base rental charge. Each added service wraps the current charge and adds its own fee. The deposit is calculated separately.

```cpp
std::unique_ptr<RentalCharge> charge = std::make_unique<BaseCharge>(base);
for (const auto& service : services) {
    // The implementation validates the service price before wrapping the charge.
    charge = std::make_unique<WithOptionalService>(std::move(charge), service.price);
}
```

**Demo.** Open `RentalQuoteService.hpp` and show `WithOptionalService::total()`. Produce a quote with and without an optional battery kit.

## 3. Observer

`ActivityPublisher → Observer → NotificationSubscriber / AuditSubscriber`

The rental service publishes an activity event. Attached observers decide whether to notify an account or record the event for the administrator.

```cpp
void publishEvent(ActivityEvent event) {
    event.key = next++;
    event.timestamp = std::chrono::system_clock::now();
    for (auto* observer : observers) observer->update(event);
}
```

**Demo.** Approve a pending booking. Show the customer's notification and the administrator's audit entry for the approval.

## 4. Proxy

`Browser or CLI → RentalOperations → ProtectedRentalOperations → RentalApplicationService`

The proxy and real service implement the same interface. The proxy validates the caller and checks ownership before delegating.

```cpp
void requireListingOwner(const Account& actor, int listing) {
    requirePermission(actor, Permission::MANAGE_EQUIPMENT);
    const auto& equipment = inventory.get(listing);
    if (equipment.owner != actor.id())
        deny(actor, 0, equipment.owner,
             "listing " + std::to_string(listing) + " belongs to another business");
}
```

**Demo.** Open the proxy's `requireListingOwner`. A business owner can update their listing. A second owner cannot change that same listing.

## 5. Singleton

`AccountRegistry::instance() → account directory`  
`RentalTimePolicy::instance() → Bangladesh time and rental rules`

```cpp
static AccountRegistry& instance() {
    static AccountRegistry registry;
    return registry;
}
```

**Demo.** Register a customer, sign in, then look at the registration and authorization code that share the registry. Show that the browser and terminal use the same pickup-time policy through the same class.

## 6. Factory Method

`AccountCreator → CustomerAccountCreator / BusinessOwnerAccountCreator / PlatformAdministratorAccountCreator`  
`BillingDocumentCreator → RentalReceiptCreator / SubscriptionInvoiceCreator`

Creator subclasses produce the concrete account or billing document. Callers use the shared creator or document contract.

```cpp
std::unique_ptr<Account> createAccount(const std::string& id) const override {
    return std::make_unique<CustomerAccount>(id);
}
```

**Demo.** Register one customer and one owner, approve the owner and complete a rental payment to download a receipt. Previously verified subscription invoices also use the document factory. Open the concrete creators in `AccountCreator.hpp` and `BillingDocuments.hpp`.
