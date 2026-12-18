# Update

## December 18, 2026 · Owner registration and equipment discovery

- The website and terminal share the XAMPP MariaDB database. Both submit business details during registration. Customers have immediate access.
- The monthly platform fee is fixed at BDT 1,000. Once an admin approves the account, the owner can publish listings directly. Admins see inventory and historical invoices.
- Customers can choose a category, filter by business, check dates and search across approved storefronts using any matching word.
- All five CTest suites passed. Chrome checks covered approval, two businesses in one category, keyword matching, a quote and checkout.

## December 17, 2026 · Unified C++ release

- Kept the six-pattern C++20 terminal implementation and added a C++20 HTTP server with HTML and CSS pages.
- Connected browser routes to the same account, catalog, pricing, booking, billing, inventory, and fulfillment services the terminal uses.
- Added browser dashboards for customers, business owners, and administrators. The browser supports the lifecycle from business admission and inventory through checkout, settlement, and audit review.
- Both interfaces use the same SQLite database format. The old Java architecture is documented in the submitted proposal. The replacement wording is in [Proposal Architecture Update.md](Proposal%20Architecture%20Update.md).
- Added an HTTP acceptance test that verifies concurrent booking behavior and reopens the same records from the terminal.

### Verification

- Passed all five CTest checks against temporary data, including the terminal lifecycle, C++ HTTP lifecycle, concurrent checkout, and terminal access to browser records.
- Verified sign-in, calendar quoting, and checkout in Chrome. Checked the storefront at a 390px mobile viewport.
