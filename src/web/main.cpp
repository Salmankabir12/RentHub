#include "Admin.hpp"
#include <openssl/crypto.h>
#include <filesystem>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <thread>
#include <utility>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace renthub::web {

using Moment = std::chrono::steady_clock::time_point;

struct Session {
    std::string account, csrf, flash;
    Moment active;
};

class WebServer {
    static constexpr auto timeout = std::chrono::minutes{30};
    std::string databasePath;
    std::mutex access;
    std::map<std::string, Session> sessions;

    static std::string sessionId(const httplib::Request& request) {
        const auto header = request.get_header_value("Cookie");
        std::string_view rest = header;
        while (!rest.empty()) {
            const auto boundary = rest.find(';');
            auto entry = rest.substr(0, boundary);
            const auto start = entry.find_first_not_of(" \t");
            if (start != std::string_view::npos) {
                entry.remove_prefix(start);
                if (entry.starts_with("renthub_session=")) {
                    const auto value = entry.substr(16);
                    if (value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos)
                        return std::string(value);
                }
            }
            if (boundary == std::string_view::npos) break;
            rest.remove_prefix(boundary + 1);
        }
        return {};
    }

    Session& newSession(std::string& id, httplib::Response& response, std::string account = {}) {
        if (sessions.size() >= 2000) throw WebError(503, "Too many open sessions. Try again shortly.");
        do { id = token(); } while (sessions.contains(id));
        auto& session = sessions.emplace(id, Session{std::move(account), token(), {}, std::chrono::steady_clock::now()})
            .first->second;
        response.set_header("Set-Cookie", "renthub_session=" + id + "; Path=/; Secure; HttpOnly; SameSite=Lax");
        return session;
    }

    Session& session(std::string& id, httplib::Response& response) {
        const auto now = std::chrono::steady_clock::now();
        std::erase_if(sessions, [&](const auto& item) { return now - item.second.active > timeout; });
        auto it = sessions.find(id);
        if (it == sessions.end()) return newSession(id, response);
        it->second.active = now;
        return it->second;
    }

    static void requireCsrf(const Session& session, const Fields& form) {
        const auto offered = form.text("csrf", false, 64);
        if (offered.size() != session.csrf.size() ||
            CRYPTO_memcmp(offered.data(), session.csrf.data(), session.csrf.size()) != 0)
            throw WebError(403, "Reload the page before submitting the form.");
    }

    static Role publicRole(const Fields& form) {
        const auto selected = form.text("role");
        if (selected == "customer") return Role::CUSTOMER;
        if (selected == "owner") return Role::BUSINESS_OWNER;
        throw std::invalid_argument("Choose Customer or Business owner");
    }

    void post(Project& project, const Account* actor, Session& current, std::string& id, const Fields& form,
              httplib::Response& response) {
        requireCsrf(current, form);
        const auto action = form.text("action", true, 40);
        if (action == "login" || action == "register") {
            if (actor) throw WebError(409, "Sign out before switching accounts.");
            const auto name = form.text("id", true, 64);
            const auto password = form.text("password", true, 256);
            // Factory Method - Owner signup creates a business application. Only customer signup builds
            // a renter profile. AccountAccess selects the account creator for each role.
            if (action == "register") {
                const auto role = publicRole(form);
                if (role == Role::BUSINESS_OWNER) {
                    project.state.registerBusiness(name, password, form.text("business", true, 120),
                        form.text("address", true, 240));
                } else {
                    CustomerProfile profile{form.text("name", true, 120), form.text("phone", true, 32),
                        form.text("address"), form.text("identification", true, 80)};
                    project.state.access.registerAccount(role, name, password, std::move(profile));
                }
                project.save();
            } else {
                project.state.access.login(name, password);
            }
            const auto previous = id;
            newSession(id, response, name);
            sessions.erase(previous);
            response.set_redirect("/dashboard", 303);
            return;
        }
        if (!actor) throw WebError(401, "Sign in to continue.");
        if (action == "logout") {
            sessions.erase(id);
            response.set_header("Set-Cookie", "renthub_session=; Path=/; Secure; HttpOnly; SameSite=Lax; Max-Age=0");
            response.set_redirect("/", 303);
            return;
        }
        std::string result;
        if (action == "read-notice" && actor->role() != Role::PLATFORM_ADMINISTRATOR) {
            const auto value = form.text("notice", true, 20);
            std::uint64_t key = 0;
            const auto [last, error] = std::from_chars(value.data(), value.data() + value.size(), key);
            if (error != std::errc{} || last != value.data() + value.size())
                throw std::invalid_argument("Invalid notification identifier");
            // Observer - Use the signed-in account to mark only its copy of this event as read.
            project.state.notifications.markRead(key, actor->id());
            result = "Notification marked as read.";
        } else {
            switch (actor->role()) {
                case Role::CUSTOMER: result = customerAction(project, *actor, action, form); break;
                case Role::BUSINESS_OWNER: result = ownerAction(project, *actor, action, form); break;
                case Role::PLATFORM_ADMINISTRATOR: result = adminAction(project, *actor, action, form); break;
            }
        }
        project.save();
        current.flash = std::move(result);
        response.set_redirect(action == "add-cart" || action == "remove-cart" ? "/dashboard#cart" : "/dashboard", 303);
    }

    static std::string dashboard(Project& project, const Account& actor, const std::string& csrf) {
        switch (actor.role()) {
            case Role::CUSTOMER: return customerDashboard(project, actor, csrf);
            case Role::BUSINESS_OWNER: return ownerDashboard(project, actor, csrf);
            case Role::PLATFORM_ADMINISTRATOR: return adminDashboard(project, actor, csrf);
        }
        throw WebError(403, "This account has no dashboard.");
    }

    // Factory Method - Both document creators print into a string stream here. The terminal
    // uses the same printing logic with its console stream.
    static void download(Project& project, const Account& actor, const Fields& form, httplib::Response& response,
                         bool receipt) {
        const auto id = form.number("id");
        std::ostringstream out;
        if (receipt) {
            const auto& booking = project.state.bookings.get(id);
            if (booking.owner != actor.id() && booking.customer != actor.id())
                throw WebError(404, "Receipt not found.");
            project.state.billing.printReceipt(actor, booking, out);
        } else {
            project.state.billing.printInvoice(actor, id, out);
        }
        response.set_header("Content-Disposition", "attachment; filename=\"renthub-" +
            std::string(receipt ? "receipt-" : "invoice-") + std::to_string(id) + ".txt\"");
        response.set_content(out.str(), "text/plain; charset=utf-8");
    }

    void handle(const httplib::Request& request, httplib::Response& response) {
        std::lock_guard lock(access);
        response.set_header("Cache-Control", "no-store");
        auto id = sessionId(request);
        auto& current = session(id, response);
        const Account* actor = nullptr;
        const Fields form{request};
        std::string body;
        std::string title;
        try {
            // Building Project restores account objects and connects the proxy and event subscribers.
            // The session stores an ID, so resolve it against the current Singleton after restoration.
            Project project(databasePath);
            project.refresh();
            actor = AccountRegistry::instance().find(current.account);
            if (request.method == "POST") {
                post(project, actor, current, id, form, response);
                return;
            }
            if (request.path == "/") {
                title = "Equipment rental marketplace";
                body = marketplace(project.state, form);
            } else if (request.path == "/account") {
                if (actor) {
                    response.set_redirect("/dashboard", 303);
                    return;
                }
                title = "Account access";
                body = accountContent(current.csrf, form.text("mode", false) == "register",
                    form.text("role", false) == "owner");
            } else if (request.path == "/quote") {
                title = "Rental quote";
                body = quoteContent(project, actor, current.csrf, form);
            } else {
                if (!actor) {
                    response.set_redirect("/account", 303);
                    return;
                }
                if (request.path == "/dashboard") {
                    title = "Dashboard";
                    body = dashboard(project, *actor, current.csrf);
                } else if (request.path == "/receipt" || request.path == "/invoice") {
                    download(project, *actor, form, response, request.path == "/receipt");
                    return;
                } else if (request.path == "/passport") {
                    const auto listing = form.number("listing");
                    const auto unit = form.number("unit");
                    const auto& passport = project.operations.viewPassport(*actor, listing, unit);
                    std::string entries;
                    for (const auto& entry : passport)
                        entries += "<p>" + escape(formatTime(entry.time)) + " · " + escape(unitActionName(entry.action)) +
                            " · " + escape(entry.note) + "</p>";
                    title = "Unit Passport";
                    body = section("Unit Passport " + std::to_string(listing) + "-" + std::to_string(unit),
                        entries.empty() ? "<p>No equipment history yet.</p>" : entries);
                }
            }
            response.set_content(shell(title, body, actor, current.csrf, std::exchange(current.flash, {})),
                "text/html; charset=utf-8");
            return;
        } catch (const WebError& error) {
            response.status = error.status;
            title = error.what();
        } catch (const AccessDenied& error) {
            response.status = 403;
            title = error.what();
        } catch (const std::invalid_argument& error) {
            response.status = 400;
            title = error.what();
        } catch (const std::exception& error) {
            std::cerr << "RentHub: " << error.what() << '\n';
            response.status = 503;
            title = "RentHub could not save the request. Reload the page and try again.";
        }
        const auto back = actor ? "/dashboard" : (request.path == "/act" ? "/account" : "/");
        body = section("Could not complete the request", "<p role=\"alert\">" + escape(title) +
            "</p><p>" + link(back, "Go back") + "</p>");
        response.set_content(shell("Request error", body, actor, current.csrf), "text/html; charset=utf-8");
    }

public:
    explicit WebServer(std::string database) : databasePath(std::move(database)) {}

    void refresh() {
        std::lock_guard lock(access);
        Project(databasePath).refresh();
    }

    void routes(httplib::Server& server) {
        const auto dispatch = [this](const httplib::Request& request, httplib::Response& response) {
            handle(request, response);
        };
        for (const auto path : {"/", "/account", "/quote", "/dashboard", "/receipt", "/invoice", "/passport"})
            server.Get(path, dispatch);
        server.Post("/act", dispatch);
    }
};

} // namespace renthub::web

// Browser entry point. Follow WebServer::handle() to Project in WebCommon.hpp for wiring,
// then quoteContent() for pricing, ownerAction() for the proxy, or download() for documents.
int main(int argc, char** argv) {
    using namespace std::chrono_literals;
    namespace rw = renthub::web;
    try {
        const auto required = [](const char* name) -> std::string {
            const auto* value = std::getenv(name);
            if (!value || !*value) throw std::runtime_error(std::string("Missing variable ") + name);
            return value;
        };
        const auto hostName = required("RENDER_EXTERNAL_HOSTNAME");
        if (hostName != "renthub327.onrender.com" && hostName != "localhost")
            throw std::runtime_error("Unexpected hostname. Verify the assigned Render address before publishing.");
        const auto database = std::string("renthub");
        required("RENTHUB_DB_HOST");
        required("RENTHUB_DB_USER");
        required("RENTHUB_DB_PASSWORD");
        const auto portText = required("PORT");
        int port = 0;
        const auto [end, error] = std::from_chars(portText.data(), portText.data() + portText.size(), port);
        if (error != std::errc{} || end != portText.data() + portText.size() || port < 1024 || port > 65535)
            throw std::invalid_argument("Invalid PORT.");
#ifndef _WIN32
        ::umask(0077);
#endif
        {
            rw::Project initial(database);
            if (!AccountRegistry::instance().find("admin")) {
                initial.state.access.setupAdmin(required("RENTHUB_INITIAL_ADMIN_PASSWORD"));
                initial.save();
            }
        }
        rw::WebServer app(database);
        app.refresh();
        httplib::Server server;
        auto executable = std::filesystem::absolute(argv[0]).lexically_normal();
        auto publicFiles = executable.parent_path() / "public";
        if (!server.set_mount_point("/assets", publicFiles.string()))
            throw std::runtime_error("The public folder must be beside the renthub_web executable.");
        server.set_default_headers({
            {"Content-Security-Policy", "default-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'"},
            {"X-Content-Type-Options", "nosniff"},
            {"Referrer-Policy", "same-origin"},
        });
        server.set_payload_max_length(16384);
        server.Get("/healthz", [](const httplib::Request&, httplib::Response& response) {
            response.set_content("ok", "text/plain");
        });
        const bool localTest = hostName == "localhost";
        const auto suffix = ":" + std::to_string(port);
        server.set_pre_routing_handler([&](const httplib::Request& request, httplib::Response& response) {
            const auto host = request.get_header_value("Host");
            if (request.path == "/healthz" || host == hostName || host == hostName + ":443" ||
                (localTest && (host == "127.0.0.1" + suffix || host == "localhost" + suffix)))
                return httplib::Server::HandlerResponse::Unhandled;
            response.status = 403;
            response.set_content("Unexpected host.", "text/plain");
            return httplib::Server::HandlerResponse::Handled;
        });
        app.routes(server);
        if (!server.bind_to_port(localTest ? "127.0.0.1" : "0.0.0.0", port))
            throw std::runtime_error("Could not open the requested port.");
        std::jthread daily([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                for (int elapsed = 0; elapsed < 60 && !stop.stop_requested(); ++elapsed)
                    std::this_thread::sleep_for(1s);
                if (!stop.stop_requested()) {
                    try { app.refresh(); }
                    catch (const std::exception& e) { std::cerr << "Availability check: " << e.what() << '\n'; }
                }
            }
        });
        std::cout << "RentHub listening on port " << port << std::endl;
        return server.listen_after_bind() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "RentHub: " << error.what() << '\n';
        return 1;
    }
}
