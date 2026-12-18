# XAMPP database (MySQL / MariaDB)

RentHub stores its data in real tables in XAMPP's MySQL. Table names follow the entities in the proposal's ER diagram. The database (default name `renthub`) and all tables are created automatically the first time the terminal or website runs.

## Run on Windows

1. Open the XAMPP Control Panel and click **Start** next to **MySQL**.
2. In the MSYS2 UCRT64 terminal (or PowerShell with the same tools), go to this folder and run:

```powershell
pacman -S --needed mingw-w64-ucrt-x86_64-openssl     # once, in MSYS2 UCRT64
cmake -S . -B build -G Ninja
cmake --build build
.\build\renthub.exe --setup-admin renthub
.\build\renthub_web.exe renthub 8080
```

3. Open http://127.0.0.1:8080 and sign in as **admin**.
4. Open http://localhost/phpmyadmin and select the `renthub` database to see the tables fill up as you use the site.

Settings default to XAMPP: host 127.0.0.1, port 3306, user `root`, empty password. To use other values, set `RENTHUB_DB_HOST`, `RENTHUB_DB_PORT`, `RENTHUB_DB_USER` or `RENTHUB_DB_PASSWORD`.

## ER diagram → tables

| ER entity | Table | Notes |
| --- | --- | --- |
| USER_ACCOUNT | `user_account` | role, password salt/hash, account_status |
| CUSTOMER_PROFILE | `customer_profile` | full name, phone, address, identification_ref |
| BUSINESS / BUSINESS_APPLICATION | `business` | one per owner; `approval_status` is the admin's application decision |
| BRANCH | `branch` | pickup branches of a business |
| EQUIPMENT_LISTING | `equipment_listing`, `listing_optional_service` | rates in taka, category, branch, optional services |
| BOOKING (+ BOOKING_ITEM) | `booking` | one listing and quantity per booking, start/end, status |
| QUOTE | `quote` | base, rental, deposit, accepted rate, late fee |
| UNIT_ALLOCATION | `unit_allocation` | which physical units a booking holds |
| EQUIPMENT_UNIT / UNIT_INSPECTION | `unit_inspection` | Unit Passport history: handover, return, inspection, repair, stock changes |
| CUSTOMER_ORDER | `customer_order`, `order_supplier_group`, `order_booking` | one checkout split per business |
| RENTAL_PAYMENT | `rental_payment`, `rental_refund` | payments and cancellation refunds |
| PLAN_VERSION | `plan_version` | fee, listing limit, optional-services feature |
| SUBSCRIPTION / SUBSCRIPTION_INVOICE | `subscription` | requested plan, payment method/reference, review, invoice number, dates |
| SUBSCRIPTION_PAYMENT | `subscription_payment` | verified subscription payments |
| Notifications / audit | `notification`, `audit_entry` | Observer pattern output |

Supporting tables: `late_fee_policy`, `booking_extension`, `return_dispute`, `return_settlement`, `storefront_profile`, `storefront_pause`, `customer_booking_restriction`, `cart_item`, `cart_item_service`, `daily_availability_check`, and `renthub_meta` (a revision number that stops one session from overwriting newer data saved by another).

Foreign keys connect the tables as in the ER diagram (for example `booking.listing_id → equipment_listing`, `quote.booking_id → booking`, `customer_profile.user_id → user_account`). Money is `DECIMAL` taka and times are `DATETIME` in Dhaka time.

## Where the code is

| File | Purpose |
| --- | --- |
| `src/storage/mysql/MySqlConnection.hpp/.cpp` | Small built-in MySQL client (talks to XAMPP over TCP, no driver needed) |
| `src/storage/RentHubTables.hpp` | `CREATE TABLE` statements and money/date conversions |
| `src/storage/RentHubDatabase.hpp` | Loads the tables when a session starts and saves them in one transaction |
| `src/storage/DatabaseRecovery.hpp` | `--backup` / `--restore` between databases |
| `tests/sql_helper.cpp` | Test-only helper that runs SQL for the acceptance tests |

The business logic and all six design patterns are unchanged. The Singleton `AccountRegistry` is still filled when the data is loaded, and the Proxy `ProtectedRentalOperations` still guards owner actions before anything is saved.
