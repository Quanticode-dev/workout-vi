#pragma once
#include "app.hpp"

#include <memory>
#include <string>
#include <vector>

namespace wvi {

class Server {
public:
    // `simulator` adds POST /api/sim, which injects game events.
    Server(App& app, bool simulator);
    ~Server();
    bool start(const std::string& bind, int port); // false: the port is taken
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// This PC's private IPv4 addresses, the one on the default route first.
std::vector<std::string> lan_addresses();

// Whether a request may be served: LAN clients only, and no foreign Host name
// (a website could otherwise point its own domain at this server).
bool is_lan_ip(const std::string& ip);
bool is_local_host_header(std::string host);

} // namespace wvi
