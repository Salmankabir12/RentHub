# RentHub proposal architecture update

The submitted proposal PDF records the original architecture. The implementation now uses C++20 for the application and HTTP server, HTML and CSS for the browser interface, and SQLite for persistence. CMake builds the browser server and terminal executable from the same project.

## Replacement wording for the proposed system architecture

RentHub is an equipment rental marketplace with a browser interface and a terminal interface. The C++20 application provides authentication, business approval, equipment management, rental pricing, booking, subscription verification, fulfillment, and notifications. The HTTP server renders HTML pages styled with CSS. The terminal uses the same application services. Both interfaces store shared booking, account, inventory, payment, and activity records in SQLite.

The application uses Strategy for hourly and daily pricing, Decorator for optional services, Observer for notifications and audits, Proxy for role and ownership checks, Singleton for the account registry and rental time policy, and Factory Method for role-specific accounts and billing documents.
