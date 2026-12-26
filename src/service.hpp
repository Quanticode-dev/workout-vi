#pragma once
// App + event thread + web server, as the plugin and the simulator both run it.

#include "assets.hpp"
#include "server.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace wvi {

struct Config {
    std::string bind = "0.0.0.0";
    int port = 8066;
};

// Reads <dir>/config.json, or writes one with the defaults.
inline Config load_config(const std::filesystem::path& dir)
{
    Config config;
    const auto file = dir / "config.json";
    std::filesystem::create_directories(dir);
    if (std::ifstream in(file, std::ios::binary); in) {
        const json j = json::parse(in, nullptr, false);
        if (j.is_object()) {
            if (j.contains("bind") && j["bind"].is_string())
                config.bind = j["bind"];
            if (j.contains("port") && j["port"].is_number_integer() && j["port"] > 0 &&
                j["port"] < 65536)
                config.port = j["port"];
        }
        return config;
    }
    std::ofstream(file, std::ios::binary)
        << json{{"bind", config.bind}, {"port", config.port}}.dump(2) << '\n';
    return config;
}

class Service {
public:
    using Log = std::function<void(const std::string&)>;

    Service(const std::filesystem::path& dir, bool simulator, Log log)
        : log_(std::move(log)), config_(load_config(dir)),
          app_(exercise_catalog(), dir / "data.json"), server_(app_, simulator)
    {
        const std::string port = ":" + std::to_string(config_.port);
        const auto ips = lan_addresses();
        url_ = "http://" + (ips.empty() ? std::string("127.0.0.1") : ips.front()) + port;
        if (!try_start())
            log_("Port " + std::to_string(config_.port) +
                 " ist belegt, neuer Versuch alle 5 Sekunden. Einen anderen Port kannst du in "
                 "workout-vi/config.json eintragen.");
        for (std::size_t i = 1; i < ips.size(); ++i)
            log_("Alternative Adresse: http://" + ips[i] + port);
        worker_ = std::thread([this] { run(); });
    }

    ~Service()
    {
        stopping_ = true;
        worker_.join();
        server_.stop();
    }

    App& app() { return app_; }
    EventQueue& events() { return events_; }
    const std::string& url() const { return url_; }
    bool running() const { return running_; }

private:
    bool try_start()
    {
        if (!server_.start(config_.bind, config_.port))
            return false;
        running_ = true;
        log_("Web-App: " + url_);
        return true;
    }

    void run()
    {
        std::vector<GameEvent> batch;
        // A port can stay blocked for a minute after the game was restarted.
        auto next_try = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!stopping_) {
            events_.drain(batch, std::chrono::milliseconds(200));
            if (!running_ && std::chrono::steady_clock::now() >= next_try && !try_start())
                next_try = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            for (const auto& event : batch) {
                try {
                    app_.handle(event);
                } catch (const std::exception& e) {
                    log_(std::string("Ereignis nicht verarbeitet: ") + e.what());
                }
            }
        }
    }

    Log log_;
    Config config_;
    App app_;
    Server server_;
    EventQueue events_;
    std::string url_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    std::thread worker_;
};

} // namespace wvi
