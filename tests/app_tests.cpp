#include "assets.hpp"
#include "check.hpp"
#include "server.hpp"

#include <fstream>

using namespace wvi;
using Kind = GameEvent::Kind;

namespace {

int64_t g_now = 1'000'000;
const auto dir = std::filesystem::temp_directory_path() / "workout-vi-tests";

App make() { return App(exercise_catalog(), dir / "data.json", [] { return g_now; }); }

template <typename Fn> bool rejects(Fn fn)
{
    try {
        fn();
    } catch (const BadRequest&) {
        return true;
    }
    return false;
}

void started(App& app, uint32_t a, uint32_t b) { app.handle({Kind::exercise_started, {a, b}}); }

void hashes()
{
    // Values published in VISE's scenario catalogue.
    static_assert(joaat("prop_benchpress_lift") == 0x5536868Du);
    static_assert(joaat("PROP_SQUATRACK_SQUATS") == 0xAAD69EFEu);
    static_assert(joaat("player_jason") == kHashJason);
    static_assert(joaat("player_lucia") == kHashLucia);

    // No alias may name two exercises.
    std::unordered_map<uint32_t, std::string> seen;
    for (const auto& ex : json::parse(exercise_catalog()))
        for (const auto& alias : ex["aliases"])
            CHECK(seen.emplace(joaat(alias.get<std::string>()), ex["id"]).second);
}

void follows_the_game()
{
    std::filesystem::remove_all(dir);
    App app = make();
    const uint32_t gym = joaat("some_gym");
    app.handle({Kind::gym_entered, {gym}});
    CHECK(app.state()["live"]["inGym"] == true);

    // Either argument order; trained before the workout starts.
    started(app, gym, joaat("bench_press"));
    app.handle({Kind::exercise_result, {gym, joaat("bench_press"), 12, 1}});
    started(app, joaat("squat"), gym);
    CHECK(app.state()["live"]["exercise"] == "squat");
    CHECK(app.state()["live"]["recent"] == json({"bench_press", "squat"}));

    app.command("workout/start", json::object());
    CHECK(app.state()["active"]["exercises"].size() == 2);
    CHECK(app.state()["live"]["recent"].empty());
    CHECK(app.state()["active"]["current"] == app.state()["active"]["exercises"][1]["uid"]);

    // Another in-game set selects the exercise instead of adding it twice.
    started(app, gym, joaat("bench_press"));
    const json active = app.state()["active"];
    CHECK(active["exercises"].size() == 2);
    CHECK(active["current"] == active["exercises"][0]["uid"]);

    // An unknown exercise is named once and recognised from then on.
    started(app, gym, 0x12345678u);
    CHECK(app.state()["live"]["unknown"] == "0x12345678");
    CHECK(rejects([&] { app.command("learn", {{"hash", "0x1"}, {"exercise", "dip"}}); }));
    app.command("learn", {{"hash", "0x12345678"}, {"exercise", "dip"}});
    CHECK(app.state()["live"]["unknown"].is_null());
    CHECK(app.state()["live"]["exercise"] == "dip");
    CHECK(app.state()["active"]["exercises"].size() == 3);

    app.handle({Kind::gym_exited, {gym}});
    CHECK(app.state()["live"]["inGym"] == false);
    CHECK(app.state()["live"]["exercise"].is_null());

    // Old exercises are not offered any more.
    app.command("workout/discard", json::object());
    started(app, gym, joaat("squat"));
    g_now += 31 * 60 * 1000;
    CHECK(app.state()["live"]["recent"].empty());
    app.command("workout/start", json::object());
    CHECK(app.state()["active"]["exercises"].empty());
}

void plans_and_levels()
{
    std::filesystem::remove_all(dir);
    App app = make();
    const auto plan = [&](const char* id) {
        app.command("exercise/add", {{"exercise", id}});
        return app.state()["active"]["exercises"].back()["plan"];
    };
    const auto profile = [&](int level, const char* equipment) {
        app.command("profile", {{"level", level}, {"bodyweight", 80}, {"equipment", equipment}});
    };
    app.command("workout/start", json::object());

    profile(1, "gym");
    json p = plan("bench_press");
    CHECK(p["weight"] == 22.5 && p["sets"] == 3 && p["amount"] == 8); // 80 * 0.3 = 24
    profile(4, "gym");
    p = plan("bench_press");
    CHECK(p["weight"] == 80 && p["sets"] == 5 && p["amount"] == 6);
    profile(4, "home");
    p = plan("bench_press");
    CHECK(p["unit"] == "reps" && p["amount"] == 30 && p["weight"] == 0);

    // Level 0 follows the character, per skill; Lucia's fifth level counts as Profi.
    profile(0, "gym");
    CHECK(plan("squat")["level"] == 1); // nothing known yet
    app.handle({Kind::player, {kHashLucia, 5, 2}});
    CHECK(plan("squat")["level"] == 4);
    CHECK(plan("treadmill")["level"] == 2);
    CHECK(app.state()["live"]["character"] == "Lucia");
}

void tracks_and_persists()
{
    std::filesystem::remove_all(dir);
    {
        App app = make();
        app.command("profile", {{"level", 2}, {"bodyweight", 80}, {"equipment", "gym"}});
        app.command("workout/start", json::object());
        CHECK(rejects([&] { app.command("workout/start", json::object()); }));
        CHECK(rejects([&] { app.command("workout/finish", json::object()); }));
        app.command("exercise/add", {{"exercise", "bench_press"}});
        app.command("exercise/add", {{"exercise", "squat"}});
        const json uid = app.state()["active"]["exercises"][0]["uid"];
        app.command("set/add", {{"uid", uid}, {"amount", 9}, {"weight", 47.5}});
        app.command("set/add", {{"uid", uid}, {"amount", 1}, {"weight", 47.5}});
        app.command("set/undo", {{"uid", uid}});
        CHECK(rejects([&] { app.command("set/add", {{"uid", uid}, {"amount", -1}, {"weight", 1}}); }));
        CHECK(rejects([&] { app.command("set/add", {{"uid", 999}, {"amount", 1}, {"weight", 1}}); }));
        CHECK(rejects([&] { app.command("nope", json::object()); }));
    }
    {
        App app = make(); // the game was restarted in the middle of the workout
        CHECK(app.state()["active"]["exercises"][0]["sets"].size() == 1);
        app.command("workout/finish", json::object());
        CHECK(app.state()["active"].is_null());
        const json h = app.history();
        CHECK(h.size() == 1 && h[0]["exercises"].size() == 1); // squat had no sets
        app.command("workout/start", json::object());
        app.command("exercise/add", {{"exercise", "bench_press"}});
        CHECK(app.state()["active"]["exercises"][0]["plan"]["weight"] == 47.5);
        app.command("history/delete", {{"id", h[0]["id"]}});
        CHECK(app.history().empty());
    }
    // A damaged file is kept, not overwritten.
    std::ofstream(dir / "data.json") << "{kaputt";
    App app = make();
    CHECK(app.history().empty());
    int kept = 0;
    for (const auto& f : std::filesystem::directory_iterator(dir))
        kept += f.path().string().find(".defekt-") != std::string::npos;
    CHECK(kept == 1);
}

void access_rules()
{
    for (const char* ip : {"127.0.0.1", "192.168.1.20", "10.0.0.1", "172.31.0.1"})
        CHECK(is_lan_ip(ip));
    for (const char* ip : {"8.8.8.8", "172.32.0.1", "192.169.0.1", "", "1.2.3", "10.0.0.1x"})
        CHECK(!is_lan_ip(ip));
    for (const char* host : {"192.168.1.20:8066", "localhost:8066", "gaming-pc", "PC.fritz.box:8066"})
        CHECK(is_local_host_header(host));
    for (const char* host : {"", "evil.com:8066", "192.168.1.20.evil.com", "8.8.8.8"})
        CHECK(!is_local_host_header(host));
}

} // namespace

int main()
{
    hashes();
    follows_the_game();
    plans_and_levels();
    tracks_and_persists();
    access_rules();
    std::filesystem::remove_all(dir);
    std::puts("app tests passed");
}
