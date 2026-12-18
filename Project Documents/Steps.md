# Steps

1. Defined the multi-business RentHub project, customer checkout rules, and the administrator role in CSE327.
2. Built the six-pattern C++ terminal implementation with customer and owner accounts, a booking lifecycle, and SQLite persistence.
3. Completed terminal support for subscriptions, multi-supplier orders, fulfillment, settlements, notifications, and recovery.
4. Added the C++ browser entry point and HTML/CSS views while keeping the terminal commands available.
5. Connected the website to existing C++ services and the same database so that listings and bookings are visible across interfaces.
6. Added browser sign-in, separate role dashboards, availability search, cart checkout, returns, and administrative controls.
7. Added an HTTP acceptance workflow to the CMake test suite and packaged both entry points in one source tree.
8. Verified the combined release in CTest and checked the website in Chrome at desktop and mobile widths.

9. Combined owner signup and application submission. Added one admin review and a fixed BDT 1,000 monthly fee. Customers register directly.
10. Enforced approval when creating listings. Added a read-only inventory view for admins and kept existing invoice downloads.
11. Added category pages, business selection and global keyword search. Checked signup through checkout on a separate XAMPP database and tested mobile and desktop layouts in Chrome.
