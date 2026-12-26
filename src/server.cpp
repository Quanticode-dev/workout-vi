#include <httplib.h> // first: brings winsock2.h in before windows.h

#include "assets.hpp"
#include "server.hpp"

#include <algorithm>
#include <cstdio>
#include <thread>

namespace wvi {

bool is_lan_ip(const std::string& ip)
{
    unsigned a = 0, b = 0, c = 0, d = 0;
    char tail = 0;
    if (std::sscanf(ip.c_str(), "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 ||
        b > 255 || c > 255 || d > 255)
        return false;
    return a == 127 || a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) ||
           (a == 169 && b == 254) || (a == 100 && b >= 64 && b < 128);
}

bool is_local_host_header(std::string host)
{
    if (const auto colon = host.rfind(':'); colon != std::string::npos)
        host.resize(colon);
    std::transform(host.begin(), host.end(), host.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (host.empty())
        return false;
    if (is_lan_ip(host) || host.find('.') == std::string::npos)
        return true;
    for (const std::string suffix : {".local", ".lan", ".home", ".home.arpa", ".fritz.box"})
        if (host.size() > suffix.size() &&
            host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0)
            return true;
    return false;
}

std::vector<std::string> lan_addresses()
{
    std::vector<std::string> out;
    const auto add = [&out](const sockaddr_in& addr) {
        char buf[INET_ADDRSTRLEN]{};
        if (!inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf)))
            return;
        const std::string ip = buf;
        if (is_lan_ip(ip) && ip.rfind("127.", 0) != 0 &&
            std::find(out.begin(), out.end(), ip) == out.end())
            out.push_back(ip);
    };

    // Connecting a UDP socket sends nothing; it only selects the outgoing interface.
    const auto sock = ::socket(AF_INET, SOCK_DGRAM, 0);
#ifdef _WIN32
    const bool valid = sock != INVALID_SOCKET;
#else
    const bool valid = sock >= 0;
#endif
    if (valid) {
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(9);
        inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);
        sockaddr_in self{};
        socklen_t len = sizeof(self);
        if (::connect(sock, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 0 &&
            ::getsockname(sock, reinterpret_cast<sockaddr*>(&self), &len) == 0)
            add(self);
#ifdef _WIN32
        ::closesocket(sock);
#else
        ::close(sock);
#endif
    }

    char name[256]{};
    if (::gethostname(name, sizeof(name) - 1) == 0) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* list = nullptr;
        if (::getaddrinfo(name, nullptr, &hints, &list) == 0) {
            for (const addrinfo* it = list; it; it = it->ai_next)
                add(*reinterpret_cast<const sockaddr_in*>(it->ai_addr));
            ::freeaddrinfo(list);
        }
    }
    return out;
}

struct Server::Impl {
    httplib::Server http;
    std::thread thread;
};

Server::Server(App& app, bool simulator) : impl_(std::make_unique<Impl>())
{
    auto& http = impl_->http;
    // httplib's defaults would let a second program share the port.
    http.set_socket_options([](socket_t sock) {
        const int on = 1;
#ifdef _WIN32
        const int option = SO_EXCLUSIVEADDRUSE;
#else
        const int option = SO_REUSEADDR;
#endif
        ::setsockopt(sock, SOL_SOCKET, option, reinterpret_cast<const char*>(&on), sizeof(on));
    });
    http.set_payload_max_length(16 * 1024);
    http.set_read_timeout(5);
    http.set_write_timeout(5);
    http.set_keep_alive_max_count(1); // idle phones must not hold the worker threads
    http.set_default_headers({{"X-Content-Type-Options", "nosniff"},
                              {"Cache-Control", "no-store"},
                              {"Content-Security-Policy",
                               "default-src 'self'; frame-ancestors 'none'"}});

    const auto reply = [](httplib::Response& res, const json& value) {
        res.set_content(value.dump(), "application/json");
    };

    http.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
        const bool json_body =
            req.get_header_value("Content-Type").rfind("application/json", 0) == 0;
        // Requiring JSON makes browsers ask first (CORS) before another site may
        // post here, and the server never agrees.
        if (is_lan_ip(req.remote_addr) && is_local_host_header(req.get_header_value("Host")) &&
            (req.method == "GET" || req.method == "HEAD" ||
             (req.method == "POST" && json_body)))
            return httplib::Server::HandlerResponse::Unhandled;
        res.status = 403;
        return httplib::Server::HandlerResponse::Handled;
    });
    http.set_exception_handler(
        [reply](const httplib::Request&, httplib::Response& res, std::exception_ptr error) {
            res.status = 500;
            std::string message = "Interner Fehler";
            try {
                std::rethrow_exception(error);
            } catch (const BadRequest& e) {
                res.status = 400;
                message = e.what();
            } catch (const std::exception& e) {
                message = e.what();
            } catch (...) {
            }
            // Messages from the OS may not be UTF-8.
            res.set_content(json{{"error", message}}.dump(-1, ' ', false,
                                                          json::error_handler_t::replace),
                            "application/json");
        });

    for (const auto& asset : web_assets())
        http.Get(asset.path, [&asset](const httplib::Request&, httplib::Response& res) {
            res.set_content(asset.data, asset.size, asset.type);
        });

    http.Get("/api/state", [&app, reply](const auto&, auto& res) { reply(res, app.state()); });
    http.Get("/api/catalog", [&app, reply](const auto&, auto& res) { reply(res, app.catalog()); });
    http.Get("/api/history", [&app, reply](const auto&, auto& res) { reply(res, app.history()); });
    http.Get("/api/diagnostics",
             [&app, reply](const auto&, auto& res) { reply(res, app.diagnostics()); });

    const auto parse = [](const httplib::Request& req) {
        json body = json::parse(req.body, nullptr, false);
        if (!body.is_object())
            throw BadRequest("Ungültiges JSON");
        return body;
    };
    if (simulator)
        http.Post("/api/sim", [&app, reply, parse](const auto& req, auto& res) {
            const json body = parse(req);
            GameEvent event;
            const int kind = body.value("kind", -1);
            if (kind < 0 || kind > static_cast<int>(GameEvent::Kind::player))
                throw BadRequest("kind ist ungültig");
            event.kind = static_cast<GameEvent::Kind>(kind);
            const json args = body.value("args", json::array());
            for (std::size_t i = 0; i < args.size() && i < event.args.size(); ++i)
                event.args[i] = args[i].is_string() ? joaat(args[i].template get<std::string>())
                                                    : args[i].template get<uint32_t>();
            app.handle(event);
            reply(res, {{"ok", true}});
        });
    http.Post(R"(/api/(.+))", [&app, reply, parse](const auto& req, auto& res) {
        reply(res, app.command(req.matches[1], parse(req)));
    });
}

Server::~Server()
{
    stop();
}

bool Server::start(const std::string& bind, int port)
{
    if (!impl_->http.bind_to_port(bind, port)) {
        impl_->http.stop(); // a failed bind blocks further attempts until then
        return false;
    }
    impl_->thread = std::thread([this] { impl_->http.listen_after_bind(); });
    impl_->http.wait_until_ready();
    return true;
}

void Server::stop()
{
    impl_->http.stop();
    if (impl_->thread.joinable())
        impl_->thread.join();
}

} // namespace wvi
