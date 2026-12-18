# RentHub

C++20 terminal application demonstrating Strategy, Decorator, Observer, Factory Method, Singleton and Proxy.

## Build and run

A C++20 compiler, CMake 3.16 or newer and OpenSSL 3 (Crypto) are required, plus MySQL running in XAMPP. Use a fresh build directory for your platform.

```sh
cmake -S . -B build-macos -DCMAKE_OSX_SYSROOT="$(xcrun --sdk macosx --show-sdk-path)"
cmake --build build-macos
ctest --test-dir build-macos --output-on-failure
./build-macos/renthub
```

On Windows, start MySQL in the XAMPP Control Panel, configure a fresh build directory (for example `cmake -S . -B build -G Ninja` in MSYS2 UCRT64), then run the resulting `renthub.exe`.

The program opens the XAMPP database named `renthub` by default; it and its tables are created automatically. To keep a rehearsal separate from other data, pass another database name, for example `./build-macos/renthub rehearsal`.

Accounts, customer profiles, business applications, subscriptions, equipment, Unit Passports, optional services, bookings, audit entries, notifications and payments are saved in separate MySQL tables in one transaction (see [XAMPP Database.md](XAMPP%20Database.md)). A stale session refuses to overwrite newer data saved by another instance.

## Backup and recovery

Run these commands as the local database operator. Use new filenames for the backup and for the recovered database.

```sh
./build-macos/renthub --backup renthub renthub_backup
./build-macos/renthub --restore renthub_backup renthub_recovered
./build-macos/renthub renthub_recovered
```

RentHub reads and validates the source database, copies it into a new database (the name must not exist yet), then reads the copy back and compares it before keeping it. Open the recovered database to verify the accounts, bookings and receipts it contains. Keep backups private because they contain the same customer and payment records as the live database.

## Registration and login

Use **Register customer** or **Register business owner** and choose a unique identifier and a password of 12 to 128 bytes. Customer registration also asks for a name, phone, address and identification reference. Use fictional profile details for the class demo. The app saves a salted password hash and hides password entry in an interactive terminal.

The local database operator sets up the administrator once. Run the command with the same database path used to launch RentHub, then sign in as `admin` using the password you chose.

```sh
./build-macos/renthub --setup-admin
```

Legacy accounts saved without a password open in the new version. To activate a legacy customer or owner, run the following locally with the original case-sensitive identifier and set a password. Customer activation also collects the required profile. This step stays with the local database operator because the older app never verified who owned an identifier.

```sh
./build-macos/renthub --activate-legacy 'existing-identifier'
```

Append the database name to either setup command if using a separate demo database. Keep the live database with the local operator because it holds account and customer records.

## Business approval and fees

**Register business owner** collects a business name and address and submits an application. The fixed platform fee is BDT 1,000 per month. Customers can rent immediately after registration.

In **Review business applications**, the administrator approves or rejects the business. An owner can resubmit after rejection. Approval lets the owner create listings immediately. **All equipment** shows inventory to the administrator. Owners manage their own listings.

## Platform moderation

The administrator uses **Moderate accounts and storefronts** to apply or lift a restriction and record a reason. RentHub notifies the affected account and records who made the change in the audit log.

A customer restriction blocks new rentals and cart checkout. The customer can still sign in and manage existing bookings. A storefront pause hides the business and blocks new listings and online bookings. The supplier can handle existing bookings, returns and refunds. Lifting the pause restores marketplace access for approved businesses.

## Demo

Use a separate rehearsal database. Choose a password for the demo administrator when prompted.

```sh
./build-macos/renthub --setup-admin rehearsal
./build-macos/renthub rehearsal
```

1. Register two business owners and one customer with fictional details. Enter the business name and address for each owner during registration.
2. As admin, approve each business. As the first owner, create a camera with manual confirmation and add a paid optional service. As the second, create a projector with instant confirmation.
3. As the customer, add both rentals to the cart and confirm one order. Use a future whole-hour pickup in Bangladesh time. In **My orders**, the projector should be confirmed and the camera should be pending. Approve the camera as its supplying owner.
4. Record the customer's payment once per supplying business using a fictional reference. The customer opens each receipt separately. During the chosen pickup window, each owner checks the customer's demo ID reference and records handover.
5. Have each owner record the actual return and inspect the equipment. Open a Unit Passport to show the pickup, return and inspection history. Record the deposit return with a fictional reference and open the customer's updated receipt.
6. Restart with the same rehearsal database. Open **My orders** again to verify that booking and payment records were saved. Use the admin **Availability review** and **Audit log** to show that the day's check was recorded. To demonstrate Proxy, try to change the camera's price while signed in as the projector owner.

For a live demo, schedule the rentals before the session and demonstrate handover during their pickup windows. To demonstrate a handover immediately, use **Record offline rental** with **hand over now** on a spare unit.

## Picking up and returning equipment

Stock quantity creates that many individually numbered units. For example, listing 3 with two cameras has units `3-1` and `3-2`. The booking screen assigns units for the requested period and shows their IDs under **My bookings**. Existing pending and confirmed reservations are assigned units when an older database opens.

1. Confirm the booking and record the rental payment and deposit. During the scheduled pickup window, the owner uses **Hand over equipment**. Compare the customer's document with the registration reference and enter the checklist notes. RentHub records the actual handover time for each unit.
2. Use **Record return** when the equipment physically comes back. The app records the actual time and the return checklist. Checked-out units stay unavailable, including after the expected return, and returned units stay unavailable until inspected.
3. Use **Inspect a returned unit** for each unit. A passed unit becomes eligible for new rentals, subject to existing reservations. A damaged unit remains unavailable until the owner uses **Record completed repair**.
4. Open **View Unit Passport** to see the unit's handovers, returns, condition notes and repairs. Only the supplying owner can access that listing's passports.

## Cancelling or extending a booking

Customers can cancel a pending or confirmed booking before its scheduled pickup. RentHub releases the reserved units immediately. If the customer already paid, the supplying business sends the full refund directly and uses **Record cancellation refund** to enter the reference. The app records each refund once and shows it on the receipt.

Customers can request extra time on confirmed and checked-out bookings before the return deadline. Enter extra hours or 24-hour days according to the original billing choice. The request shows the proposed return and extra charge. The original return time stays in effect until the owner approves. Approval rechecks the assigned units and uses the accepted rate. The existing deposit and optional service charges are charged once. The owner can record any extension balance as a separate payment on the same receipt.

Bookings from older builds can still be cancelled when eligible. Their original hourly or daily pricing terms were not stored, so the extension option applies to bookings made with this build.

## Late fees, deposits and disputes

An owner sets a late fee in **Set late fee policy**. The customer sees the fee before confirming and the booking keeps that rate. A rate of zero disables the fee. Older bookings retain a zero rate. The fee applies once per booking for each started hour after its agreed return time, using the actual return recorded in the Unit Passport.

After inspection, both parties can view the settlement. The deposit covers the late fee first. The business returns any remainder directly or collects the excess from the customer. Use **View or record return settlement** to record the completed transfer and its reference. An owner can record the settlement once the normal rental balance is paid. Inspection damage is recorded in the Unit Passport. The deposit calculation in this version covers late fees.

The customer or supplying owner can file one dispute before recording the settlement. The administrator can uphold, reduce or waive the calculated late fee and records a decision that both parties can see. An open dispute pauses settlement until that decision is saved.

## Branches and equipment search

From the owner menu, use **Add or edit a pickup branch** to save a name and address. **Edit equipment catalog details** assigns a listing to one of those branches and sets its category and description. All physical units under a listing share its pickup branch. For the same equipment at another branch, create a separate listing.

Existing listings start uncategorized and use the registered business address as their pickup location until configured. A new booking saves the customer-facing pickup location. Finish open rentals before changing a listing's pickup branch or moving that branch to a new address.

**Edit business storefront** sets the public description and manual or instant confirmation for new bookings. Choose **per listing** to use the existing listing settings.

Customers use **Search equipment catalog** to combine keyword, business, category and pickup location. They can also enter a rental window and quantity to see only listings with enough available units.

## Offline rentals and stock changes

Use **Record offline rental** for a walk-in handover or a scheduled booking taken outside RentHub. Enter a customer reference and select the duration and quantity. Both offline and online rentals reserve from the same units. Scheduled offline rentals use **Hand over equipment** at pickup. Use **Record return** and **Inspect a returned unit** for either type of rental to release the units. Collect and track offline rental payments outside RentHub. An unused offline reservation can be cancelled from the owner menu.

**Add physical stock** increases the available quantity and assigns new unit numbers. **Mark a unit unavailable or restore it** records a reason, such as a missing item or maintenance. These updates apply to availability immediately. Unit Passport entries retain the change history, and taking a unit out of stock preserves its ID. If a future booking already holds that unit, the supplying owner can hand over a replacement when another unit is available.

## Multi-business checkout

Use **Add to order cart** to select each rental. Cart items stay saved under the customer account. **View or check out cart** lets the customer remove an item or review current prices and available stock before confirming. Checkout reserves all items together. If an item is unavailable, the order stays in the cart and no booking is created.

RentHub groups items by business, pickup branch and rental window. Each group has its own confirmation, payment and pickup. If a group contains a listing that requires manual approval, the whole group waits for that supplying owner's decision. A business can use any item booking number from its group to review it, record the payment sent directly to that business, or hand over the group. **Record return for a supplier booking** logs a combined return. **Record return** still supports individual items, and inspections and receipts remain itemized.

**My orders** shows each supplier group, item booking status, pickup location and outstanding balances. Individual bookings still appear in **My bookings**, with their existing cancellation and extension options.

## Daily availability review

RentHub records one daily stock check per Bangladesh calendar day when the terminal app first runs that day or is used after midnight. Expired pending holds are still released whenever the relevant workflow runs. The daily check flags reservations with unavailable assigned units for review. It keeps the reservations in place so the owner can arrange a replacement or follow up with the customer.

Use **Availability review** in the owner or admin menu to see current flags. Owners see their own bookings and the administrator also sees the saved daily totals. Blocking or restoring a unit updates this live list immediately. The terminal app performs the daily check while it is running.

## Pattern map

| Pattern | Where to open the code | What to show during the demo |
|---|---|---|
| Strategy | [RentalWindow.hpp](src/business/RentalWindow.hpp) | Switch between `HourlyBilling` and `DailyBilling` and show how the same quote uses the selected duration and rate. |
| Decorator | [RentalQuoteService.hpp](src/business/RentalQuoteService.hpp) | Add a service to the Plus business's camera. `WithOptionalService` wraps the base charge and adds the selected fee. |
| Observer | [ActivityPublisher.hpp](src/activity/ActivityPublisher.hpp), [NotificationSubscriber.hpp](src/activity/NotificationSubscriber.hpp), [AuditSubscriber.hpp](src/activity/AuditSubscriber.hpp) | Approve a booking and show the customer's notification and the admin audit entry. The daily check also publishes an audit event. |
| Factory Method | [AccountCreator.hpp](src/access/AccountCreator.hpp), [BillingDocuments.hpp](src/billing/BillingDocuments.hpp) | Register the two roles and open a rental receipt. The creator subclasses supply the specific account or document type. |
| Singleton | [AccountRegistry.hpp](src/access/AccountRegistry.hpp), [RentalWindow.hpp](src/business/RentalWindow.hpp) | Show `AccountRegistry::instance()` and `RentalTimePolicy::instance()`. Account operations share the registry, while booking and the daily check share the Bangladesh clock rules. |
| Proxy | [ProtectedRentalOperations.hpp](src/access/ProtectedRentalOperations.hpp) | Try to change a different owner's listing. The proxy checks role and ownership before forwarding operations to `RentalApplicationService`. |

## Acceptance checks

The [proposal cross-check](ACCEPTANCE.md) records the terminal workflows, timing results and remaining web scope. After building, run the terminal rehearsal with Python 3. It creates its own temporary database with fictional accounts and payments.

```sh
ctest --test-dir build-macos --output-on-failure
python3 tests/terminal_acceptance.py ./build-macos/renthub
```

## Current scope

The payment actions record money received outside the app. The rental demo records the full outstanding balance each time, including any extension charge.
