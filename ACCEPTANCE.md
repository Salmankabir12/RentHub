# RentHub terminal acceptance

**Checked 17 December 2026 on macOS.** The reference is the submitted `CSE327-project-proposal.pdf`, particularly the functional and nonfunctional requirements on pages 3 to 5 and the proposed architecture on pages 5 and 6. This build uses a C++20 terminal interface and a local XAMPP MariaDB database.

## Proposal cross-check

| Proposal requirement | Terminal implementation and evidence |
|---|---|
| Account access, customer verification and administrator controls | Password-based sign-in uses salted hashes. Customer details are required to place rentals, and the owner verifies the saved reference at handover. The menu provides customer, owner and administrator roles. Protected operations check the listing or booking owner. The terminal models one owner account per business. |
| Business admission, profiles and branches | Owner registration submits the business for approval. Only approved owners can list equipment. Admins can review listings. Customers register directly. |
| Platform fee and payments | The monthly fee is BDT 1,000 for every owner. Platform fee collection is external. Rental payments go directly to the supplier. |
| Catalog and quotes | Choose a category and business or search across listings. Check pickup time and quantity, hourly or daily pricing, optional services and deposits. |
| Orders and rent fulfillment | One checkout can create an order with multiple supplier groups. Each supplier handles its own approval, payment, pickup and return. Unit Passports retain actual handover and return times, inspection results and repairs. |
| Changes, disputes, fees and refunds | Pre-pickup cancellations release units. The owner rechecks availability for extensions. RentHub tracks late fees, disputes, direct settlement references and deposit returns. |
| Notifications and audits | Booking and administrative actions generate in-app notifications or audit records. Owners and the admin can review availability flags. The daily check runs on the first use of the terminal that Bangladesh day. |
| Recovery and maintainability | SQLite holds the saved application state. Backup and recovery were verified through the terminal, including an order and settlement receipt. Three CTest suites cover pricing, roles, inventory and booking workflows. The [pattern map](README.md#pattern-map) points to all six implemented design patterns. |

## Response time

| Terminal action | Median | Slowest |
|---|---:|---:|
| Browse listings | 0.076 s | 0.079 s |
| Search the catalog | 0.075 s | 0.075 s |
| Check requested availability | 0.075 s | 0.078 s |

The fixture used 50 listings across two businesses. Each action ran seven times, including process startup and customer sign-in. The recorded results are within the proposal's 2–3 second target for this local terminal workload.

## Rehearsal

The automated rehearsal creates fictional accounts and a temporary XAMPP MariaDB database. It checks a two-business order, manual approval and owner isolation, separate payments, inspected returns, deposit settlements, and recovery of an order and receipt. It shifts two reservations into the current pickup window inside the fixture so the checks can finish without waiting for real pickups.

```sh
ctest --test-dir build-macos --output-on-failure
python3 tests/terminal_acceptance.py ./build-macos/renthub
```

Use the [demo walkthrough](README.md#demo) for the presentation.

## Architecture update and browser verification

The [architecture update](Project%20Documents/Proposal%20Architecture%20Update.md) records the move to a C++ HTTP server with HTML, CSS, and XAMPP MariaDB. The browser runs the same domain services as the terminal, provides date and time controls, and checks availability periodically while the server is running. The web acceptance test covers account registration, business approval, equipment filtering, concurrent checkout, payment receipts, fulfillment, and terminal access to the same data. Chrome checks covered the storefront at desktop and mobile widths and a checkout from the browser UI. The terminal response-time results above describe the terminal. They do not measure a production web deployment.
