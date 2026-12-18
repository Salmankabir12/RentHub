# RentHub · CSE327 Group 3

RentHub is an equipment rental marketplace with a browser interface and a terminal interface. Both run the same C++20 application code and use the same XAMPP MySQL database, stored in real tables that follow the proposal ER diagram (see [XAMPP Database.md](XAMPP%20Database.md)). The C++ web server renders HTML, and CSS styles the pages.

| Member | Student ID |
| --- | --- |
| Aisha Abedin | 2412011042 |
| Sumaiya Chowdhury Sumo | 2411300642 |
| Salman Kabir | 2412347042 |

## Build and run

Install a C++20 compiler, CMake and OpenSSL 3, and start **MySQL in the XAMPP Control Panel**. No MySQL driver is needed: the project includes a small client in `src/storage/mysql`. Python 3 runs the end-to-end acceptance checks. The project includes [cpp-httplib v0.68.0](https://github.com/yhirose/cpp-httplib/releases/tag/v0.68.0) under `third_party/cpp-httplib`.

On Windows (MSYS2 UCRT64 + XAMPP), run these from this folder after starting MySQL in XAMPP:

```powershell
cmake -S . -B build -G Ninja
cmake --build build
.\build\renthub.exe --setup-admin renthub
.\build\renthub_web.exe renthub 8080
```

Open [RentHub in your browser](http://127.0.0.1:8080). Sign in as **admin** with the password you chose during setup. Customers and business owners can create accounts from the website. The `renthub` database and its tables are created automatically; open phpMyAdmin (http://localhost/phpmyadmin) to see the rows.

XAMPP defaults are used (127.0.0.1, port 3306, user root, no password). To change them, set `RENTHUB_DB_HOST`, `RENTHUB_DB_PORT`, `RENTHUB_DB_USER` or `RENTHUB_DB_PASSWORD` before running.

Run the terminal interface with the same database name.

```powershell
.\build\renthub.exe renthub
```

Both applications share committed data. The terminal loads the database when it starts. If another session saves changes while the terminal is open, restart the terminal when it reports a newer database revision. The website reloads the latest rows on each request and uses optimistic writes (the `renthub_meta.revision` counter) to detect conflicts. The web server binds to localhost for the demo.

## Demonstrate the rental workflow

1. Choose **Create account → Business owner**. Enter the account identifier, password, business name and address. The form shows the fixed BDT 1,000 monthly fee and submits the business for review.
2. As admin, open **Applications**, approve the business and save the decision. The owner can publish immediately. **Listings** gives the admin a read-only inventory view.
3. As owner, open **Inventory → Add an equipment listing**. Enter rates, unit count, pickup branch and category. Choose manual or instant booking confirmation.
4. Register as a customer for immediate access. Choose a category and a business, or search by any word across businesses. Check dates, get a quote and add the rental to the cart before placing the order.
5. Review the booking as the owner. Record the direct payment, verify the customer's identification at pickup, and record the handover.
6. Record the return, inspect the units, and record any deposit return or late settlement. Open the Unit Passport and rental receipt to show the resulting records. The browser also exposes cancellation, extension requests, disputes, audit records, and daily availability review.

The owner records money received directly from the customer. The platform fee is displayed at signup. Collection takes place outside RentHub. Previously issued subscription invoices remain accessible.

## Test and trace the implementation

```sh
ctest --test-dir build --output-on-failure
```

The CTest suite covers the six patterns, booking rules, a terminal rental lifecycle, and a web lifecycle with simultaneous checkout and shared database access. See the [terminal walkthrough](Terminal%20Guide.md), the [six C++ patterns](Project%20Documents/Design%20Pattern.md), and the [proposal architecture update](Project%20Documents/Proposal%20Architecture%20Update.md).

The browser entry point is [src/web/main.cpp](src/web/main.cpp). The terminal entry point is [src/main.cpp](src/main.cpp). Both use the services under `src/access`, `src/business`, `src/activity`, `src/billing`, and `src/storage`.

[Group GitHub repository](https://github.com/nexbytee03/RentHub)
