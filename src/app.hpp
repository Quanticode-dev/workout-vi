#pragma once
// Workout state: profile, running workout, history, and what the game is doing.
// Independent of VISE and HTTP. Every public function is thread-safe.

#include "game_events.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace wvi {

using json = nlohmann::json;

// A request the client got wrong (HTTP 400).
struct BadRequest : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class App {
public:
    using Clock = std::function<int64_t()>; // milliseconds since the Unix epoch

    App(const std::string& catalog_json, std::filesystem::path data_file, Clock clock = {});

    void handle(const GameEvent& event);

    // How the plugin is attached: "live", "manual" (no gym hooks) or "simulator".
    void set_mode(const std::string& mode);

    json state() const;
    json catalog() const;
    json history() const;
    json diagnostics() const;

    // Runs one client command, e.g. ("workout/start", {}). Throws BadRequest.
    json command(const std::string& name, const json& body);

private:
    int64_t now() const { return clock_(); }
    void load();
    void save() const;
    void touch() { ++rev_; }

    const json* find_exercise(const std::string& id) const;
    std::string resolve(uint32_t hash) const;
    uint32_t pick_exercise_hash(const GameEvent& event) const;
    int effective_level(const std::string& skill) const;
    json plan(const json& exercise) const;
    json& require_active();
    json& require_entry(const json& body);
    void add_exercise(const std::string& id, const char* source);
    void game_exercise(const std::string& id);
    void prune_recent();

    mutable std::mutex mutex_;
    json catalog_;
    std::unordered_map<uint32_t, std::string> known_;
    std::filesystem::path file_;
    Clock clock_;
    std::string boot_;
    uint64_t rev_ = 1;

    json store_; // persisted: profile, weights, learned, active, history, nextId

    std::string mode_ = "manual";
    uint32_t character_ = 0;
    int strength_ = 0;
    int cardio_ = 0;
    uint32_t gym_ = 0;
    bool in_gym_ = false;
    uint32_t live_hash_ = 0;    // exercise running in the game, 0 = none
    uint32_t unknown_hash_ = 0; // last exercise the player still has to name
    json recent_ = json::array();
    json raw_ = json::array();
};

} // namespace wvi
