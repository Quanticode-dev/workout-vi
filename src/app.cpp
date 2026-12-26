#include "app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace wvi {
namespace {

constexpr int kLevels = 4;
constexpr int kWeightSets[kLevels] = {3, 3, 4, 5};
constexpr int kWeightReps[kLevels] = {8, 10, 8, 6};
constexpr int kRepSets[kLevels] = {3, 3, 4, 4};
constexpr int64_t kRecentMs = 30 * 60 * 1000;
constexpr std::size_t kMaxRaw = 100;
constexpr std::size_t kMaxExercises = 40;
constexpr std::size_t kMaxSets = 50;

std::string hex(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(v));
    return buf;
}

double number(const json& body, const char* key, double lo, double hi)
{
    const auto it = body.find(key);
    if (it == body.end() || !it->is_number())
        throw BadRequest(std::string(key) + " fehlt");
    const double v = it->get<double>();
    if (!std::isfinite(v) || v < lo || v > hi)
        throw BadRequest(std::string(key) + " ist außerhalb des erlaubten Bereichs");
    return v;
}

std::string text(const json& body, const char* key)
{
    const auto it = body.find(key);
    if (it == body.end() || !it->is_string())
        throw BadRequest(std::string(key) + " fehlt");
    return it->get<std::string>();
}

json fresh_store()
{
    return {{"version", 1},
            {"nextId", 1},
            {"profile", {{"level", 0}, {"bodyweight", 75}, {"equipment", "home"}}},
            {"weights", json::object()},
            {"learned", json::object()},
            {"active", nullptr},
            {"history", json::array()}};
}

bool usable(const json& s)
{
    if (!s.is_object() || s.value("version", 0) != 1)
        return false;
    const json shape = fresh_store();
    for (const auto& [key, value] : shape.items()) {
        if (!s.contains(key))
            return false;
        if (key == "active" ? !(s[key].is_null() || s[key].is_object())
            : value.is_number() ? !s[key].is_number()
                                : s[key].type() != value.type())
            return false;
    }
    const json& p = s["profile"];
    return p.contains("level") && p["level"].is_number_integer() && p["level"] >= 0 &&
           p["level"] <= kLevels && p.contains("bodyweight") && p["bodyweight"].is_number() &&
           p.contains("equipment") && p["equipment"].is_string();
}

} // namespace

App::App(const std::string& catalog_json, std::filesystem::path data_file, Clock clock)
    : catalog_(json::parse(catalog_json)), file_(std::move(data_file)), clock_(std::move(clock))
{
    if (!clock_)
        clock_ = [] {
            return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::system_clock::now().time_since_epoch())
                                            .count());
        };
    for (const auto& ex : catalog_)
        for (const auto& alias : ex["aliases"])
            known_.emplace(joaat(alias.get<std::string>()), ex["id"].get<std::string>());
    boot_ = std::to_string(now());
    load();
}

void App::load()
{
    store_ = fresh_store();
    std::error_code ec;
    if (!std::filesystem::exists(file_, ec))
        return;
    {
        std::ifstream in(file_, std::ios::binary);
        json loaded = json::parse(in, nullptr, false);
        if (usable(loaded)) {
            store_ = std::move(loaded);
            return;
        }
    }
    // Never write over a history we could not read.
    auto aside = file_;
    aside += ".defekt-" + boot_;
    std::filesystem::rename(file_, aside, ec);
    if (ec)
        throw std::runtime_error("data.json ist nicht lesbar und lässt sich nicht sichern");
}

void App::save() const
{
    std::filesystem::create_directories(file_.parent_path());
    auto tmp = file_;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << store_.dump(1);
        out.flush();
        if (!out)
            throw std::runtime_error("Speichern fehlgeschlagen");
    }
    std::filesystem::rename(tmp, file_);
}

const json* App::find_exercise(const std::string& id) const
{
    for (const auto& ex : catalog_)
        if (ex["id"] == id)
            return &ex;
    return nullptr;
}

std::string App::resolve(uint32_t hash) const
{
    if (const auto it = store_["learned"].find(hex(hash));
        it != store_["learned"].end() && it->is_string())
        return it->get<std::string>();
    const auto it = known_.find(hash);
    return it == known_.end() ? std::string{} : it->second;
}

// EXERCISE_STARTED carries two hashes whose order is not documented. A hash we can
// name wins; otherwise take the one that is not the gym we are in.
uint32_t App::pick_exercise_hash(const GameEvent& event) const
{
    const uint32_t a = event.args[0];
    const uint32_t b = event.args[1];
    for (const uint32_t h : {b, a})
        if (h != 0 && h != gym_ && !resolve(h).empty())
            return h;
    if (gym_ != 0 && a != gym_ && a != 0)
        return a;
    return b != 0 ? b : a;
}

int App::effective_level(const std::string& skill) const
{
    const int chosen = store_["profile"]["level"].get<int>();
    if (chosen > 0)
        return chosen;
    return std::clamp(skill == "cardio" ? cardio_ : strength_, 1, kLevels);
}

json App::plan(const json& exercise) const
{
    const int level = effective_level(exercise["skill"]);
    const auto i = static_cast<std::size_t>(level - 1);
    const bool home = store_["profile"]["equipment"] == "home";
    const json& variant = home ? exercise["home"] : exercise;
    const std::string unit = variant["unit"];

    json p = {{"name", variant["name"]}, {"unit", unit}, {"level", level}, {"weight", 0}};
    if (unit == "weight") {
        const double step = exercise["step"];
        const double raw = store_["profile"]["bodyweight"].get<double>() *
                           exercise["factor"][i].get<double>();
        double weight = std::max(exercise["min"].get<double>(), std::floor(raw / step) * step);
        // What the player really lifted at this level beats the suggestion.
        const auto key = exercise["id"].get<std::string>() + "@" + std::to_string(level);
        if (const auto it = store_["weights"].find(key); it != store_["weights"].end())
            weight = it->get<double>();
        p["weight"] = weight;
        p["step"] = step;
        p["perHand"] = exercise.value("perHand", false);
        p["sets"] = kWeightSets[i];
        p["amount"] = kWeightReps[i];
    } else {
        p["sets"] = unit == "time" ? 1 : kRepSets[i];
        p["amount"] = variant["amount"][i];
    }
    return p;
}

json& App::require_active()
{
    if (store_["active"].is_null())
        throw BadRequest("Es läuft kein Workout");
    return store_["active"];
}

json& App::require_entry(const json& body)
{
    const auto uid = static_cast<int64_t>(number(body, "uid", 1, 1e15));
    for (auto& entry : require_active()["exercises"])
        if (entry["uid"] == uid)
            return entry;
    throw BadRequest("Übung nicht gefunden");
}

void App::add_exercise(const std::string& id, const char* source)
{
    const json* ex = find_exercise(id);
    if (!ex)
        throw BadRequest("Unbekannte Übung");
    json& active = require_active();
    if (active["exercises"].size() >= kMaxExercises)
        throw BadRequest("Zu viele Übungen in diesem Workout");
    const int64_t uid = store_["nextId"].get<int64_t>();
    store_["nextId"] = uid + 1;
    active["exercises"].push_back({{"uid", uid},
                                   {"exercise", id},
                                   {"source", source},
                                   {"plan", plan(*ex)},
                                   {"sets", json::array()}});
    active["current"] = uid;
}

void App::prune_recent()
{
    json kept = json::array();
    for (const auto& r : recent_)
        if (now() - r["at"].get<int64_t>() <= kRecentMs)
            kept.push_back(r);
    recent_ = std::move(kept);
}

// The game trains `id`: queue it in the running workout, or remember it for one
// that starts within half an hour (nobody holds a controller and a barbell at once).
void App::game_exercise(const std::string& id)
{
    json& active = store_["active"];
    if (!active.is_null()) {
        for (const auto& entry : active["exercises"])
            if (entry["exercise"] == id) { // another in-game set of the same exercise
                active["current"] = entry["uid"];
                return;
            }
        if (active["exercises"].size() < kMaxExercises)
            add_exercise(id, "game");
        return;
    }
    prune_recent();
    json next = json::array();
    for (const auto& r : recent_)
        if (r["exercise"] != id)
            next.push_back(r);
    next.push_back({{"exercise", id}, {"at", now()}});
    recent_ = std::move(next);
}

void App::handle(const GameEvent& event)
{
    using Kind = GameEvent::Kind;
    const std::lock_guard lock(mutex_);

    if (event.kind == Kind::player) {
        const int strength = static_cast<int>(event.args[1]);
        const int cardio = static_cast<int>(event.args[2]);
        if (event.args[0] == character_ && strength == strength_ && cardio == cardio_)
            return;
        character_ = event.args[0];
        strength_ = strength;
        cardio_ = cardio;
        touch();
        return;
    }

    static constexpr const char* names[] = {"gym_entered", "exercise_started", "exercise_result",
                                            "gym_exited"};
    static constexpr std::size_t counts[] = {1, 2, 4, 1};
    const auto k = static_cast<std::size_t>(event.kind);
    json args = json::array();
    for (std::size_t i = 0; i < counts[k]; ++i)
        args.push_back(i < 2 ? json(hex(event.args[i]))
                             : json(static_cast<int32_t>(event.args[i])));
    raw_.push_back({{"at", now()}, {"event", names[k]}, {"args", args}});
    if (raw_.size() > kMaxRaw)
        raw_.erase(raw_.begin());

    switch (event.kind) {
    case Kind::gym_entered:
        gym_ = event.args[0];
        in_gym_ = true;
        break;
    case Kind::exercise_started: {
        live_hash_ = pick_exercise_hash(event);
        const std::string id = resolve(live_hash_);
        if (id.empty()) {
            unknown_hash_ = live_hash_;
        } else {
            unknown_hash_ = 0;
            game_exercise(id);
            if (!store_["active"].is_null())
                save();
        }
        break;
    }
    case Kind::exercise_result:
        live_hash_ = 0;
        break;
    case Kind::gym_exited:
        live_hash_ = 0;
        gym_ = 0;
        in_gym_ = false;
        break;
    case Kind::player:
        break;
    }
    touch();
}

void App::set_mode(const std::string& mode)
{
    const std::lock_guard lock(mutex_);
    mode_ = mode;
    touch();
}

json App::state() const
{
    const std::lock_guard lock(mutex_);
    json live = {{"mode", mode_},
                 {"character", character_ == kHashJason   ? json("Jason")
                               : character_ == kHashLucia ? json("Lucia")
                                                          : json(nullptr)},
                 {"strength", strength_},
                 {"cardio", cardio_},
                 {"inGym", in_gym_},
                 {"exercise", nullptr},
                 {"unknown", unknown_hash_ ? json(hex(unknown_hash_)) : json(nullptr)},
                 {"recent", json::array()}};
    if (live_hash_ != 0)
        if (const auto id = resolve(live_hash_); !id.empty())
            live["exercise"] = id;
    for (const auto& r : recent_)
        if (now() - r["at"].get<int64_t>() <= kRecentMs)
            live["recent"].push_back(r["exercise"]);
    return {{"rev", boot_ + "-" + std::to_string(rev_)},
            {"now", now()},
            {"live", live},
            {"profile", store_["profile"]},
            {"active", store_["active"]}};
}

json App::catalog() const
{
    json out = json::array();
    for (const auto& ex : catalog_)
        out.push_back({{"id", ex["id"]},
                       {"name", ex["name"]},
                       {"home", ex["home"]["name"]},
                       {"skill", ex["skill"]}});
    return out;
}

json App::history() const
{
    const std::lock_guard lock(mutex_);
    return store_["history"];
}

json App::diagnostics() const
{
    const std::lock_guard lock(mutex_);
    return {{"events", raw_}, {"learned", store_["learned"]}, {"mode", mode_}};
}

json App::command(const std::string& name, const json& body)
{
    if (!body.is_object())
        throw BadRequest("JSON-Objekt erwartet");
    const std::lock_guard lock(mutex_);
    const json before = store_;
    try {
        if (name == "profile") {
            const auto level = static_cast<int>(number(body, "level", 0, kLevels));
            const double weight = number(body, "bodyweight", 30, 300);
            const std::string equipment = text(body, "equipment");
            if (equipment != "gym" && equipment != "home")
                throw BadRequest("equipment ist ungültig");
            store_["profile"] = {
                {"level", level}, {"bodyweight", weight}, {"equipment", equipment}};
        } else if (name == "workout/start") {
            if (!store_["active"].is_null())
                throw BadRequest("Es läuft schon ein Workout");
            const int64_t id = store_["nextId"].get<int64_t>();
            store_["nextId"] = id + 1;
            store_["active"] = {{"id", id},
                                {"startedAt", now()},
                                {"current", nullptr},
                                {"exercises", json::array()}};
            prune_recent();
            for (const auto& r : recent_)
                add_exercise(r["exercise"], "game");
            // Along with the game: its current exercise. Afterwards: from the top.
            if (live_hash_ == 0 && !recent_.empty())
                store_["active"]["current"] = store_["active"]["exercises"][0]["uid"];
        } else if (name == "workout/finish") {
            json done = require_active();
            json trained = json::array();
            for (auto& entry : done["exercises"])
                if (!entry["sets"].empty())
                    trained.push_back(entry);
            if (trained.empty())
                throw BadRequest("Noch kein Satz geschafft");
            done["exercises"] = trained;
            done["endedAt"] = now();
            done.erase("current");
            store_["history"].push_back(done);
            store_["active"] = nullptr;
        } else if (name == "workout/discard") {
            require_active();
            store_["active"] = nullptr;
        } else if (name == "exercise/add") {
            add_exercise(text(body, "exercise"), "manual");
        } else if (name == "exercise/select") {
            const json uid = require_entry(body)["uid"];
            require_active()["current"] = uid;
        } else if (name == "exercise/remove") {
            const json uid = require_entry(body)["uid"];
            json& active = require_active();
            json rest = json::array();
            for (auto& entry : active["exercises"])
                if (entry["uid"] != uid)
                    rest.push_back(entry);
            active["exercises"] = rest;
            if (active["current"] == uid)
                active["current"] = rest.empty() ? json(nullptr) : rest.back()["uid"];
        } else if (name == "set/add") {
            json& entry = require_entry(body);
            if (entry["sets"].size() >= kMaxSets)
                throw BadRequest("Zu viele Sätze");
            const json& p = entry["plan"];
            const auto amount = static_cast<int>(number(body, "amount", 1, 36000));
            const double weight =
                p["unit"] == "weight" ? number(body, "weight", 0, 1000) : 0.0;
            if (p["unit"] == "weight") {
                const auto key = entry["exercise"].get<std::string>() + "@" +
                                 std::to_string(p["level"].get<int>());
                store_["weights"][key] = weight;
            }
            entry["sets"].push_back({{"amount", amount}, {"weight", weight}, {"at", now()}});
        } else if (name == "set/undo") {
            json& entry = require_entry(body);
            if (entry["sets"].empty())
                throw BadRequest("Kein Satz vorhanden");
            entry["sets"].erase(entry["sets"].size() - 1);
        } else if (name == "history/delete") {
            const auto id = static_cast<int64_t>(number(body, "id", 1, 1e15));
            json rest = json::array();
            for (auto& w : store_["history"])
                if (w["id"] != id)
                    rest.push_back(w);
            store_["history"] = rest;
        } else if (name == "learn") {
            // Names the exercise the game is on right now.
            const std::string id = text(body, "exercise");
            if (!find_exercise(id))
                throw BadRequest("Unbekannte Übung");
            if (unknown_hash_ == 0 || text(body, "hash") != hex(unknown_hash_))
                throw BadRequest("Diese Übung ist nicht mehr aktuell");
            store_["learned"][hex(unknown_hash_)] = id;
            game_exercise(id);
        } else if (name == "learn/reset") {
            store_["learned"] = json::object();
        } else {
            throw BadRequest("Unbekannter Befehl");
        }
        save();
    } catch (...) {
        store_ = before;
        throw;
    }
    if (name == "learn")
        unknown_hash_ = 0;
    if (name == "workout/start")
        recent_ = json::array();
    touch();
    return {{"ok", true}};
}

} // namespace wvi
