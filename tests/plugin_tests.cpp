// Loads the built plugin into a fake VISE host, plays the game's part (native
// handlers, character stats) and watches the result over HTTP, like a phone would.

#include <httplib.h>

#include "check.hpp"
#include "service.hpp"

#include <vise.hpp>

#include <map>
#include <thread>

#ifndef _WIN32
#include <dlfcn.h>
#endif

using namespace wvi;

namespace {

struct Call {
    const uint64_t* args;
    uint64_t* result;
    int32_t arg_count;
    int32_t reserved;
};
using Handler = void(Call*);

std::map<uint64_t, void*> g_hooks;
vise_tick_fn g_tick = nullptr;
int g_original_calls = 0;
bool g_busy = true; // the first attempt on one hook fails with "try again"
uint32_t g_character = kHashJason;

void original(Call*) { ++g_original_calls; }

void VISE_CALL host_log(void*, vise_log_level_t, vise_str_view_t m)
{
    std::printf("%.*s\n", static_cast<int>(m.len), m.data);
}
vise_status_t VISE_CALL host_register_tick(void*, vise_tick_fn fn, void*, vise_handle_t* out)
{
    g_tick = fn;
    *out = {1, 1};
    return VISE_OK;
}
vise_status_t VISE_CALL host_unregister_tick(void*, vise_handle_t)
{
    g_tick = nullptr;
    return VISE_OK;
}
vise_status_t VISE_CALL host_capability(void*, vise_str_view_t name, int32_t* out)
{
    const auto n = vise::view(name);
    *out = n == "hooks" || n == "natives";
    return VISE_OK;
}
vise_status_t VISE_CALL host_image(void*, vise_target_image_info_v1* out)
{
    out->coff_timestamp = 0x6AF783D4u;
    out->build = vise::view("1.0.2.1");
    return VISE_OK;
}
vise_status_t VISE_CALL host_hook(void*, const vise_hook_desc_v1* d, vise_handle_t* out)
{
    if (d->target_rva == 0x04463B00u && std::exchange(g_busy, false))
        return VISE_ERR_UNAVAILABLE;
    CHECK(!g_hooks.contains(d->target_rva));
    *d->original = reinterpret_cast<void*>(&original);
    g_hooks[d->target_rva] = d->detour;
    *out = {static_cast<uint32_t>(g_hooks.size()), 1};
    return VISE_OK;
}
vise_status_t VISE_CALL host_native(void*, uint64_t hash, vise_native_ctx_v1* c)
{
    c->return_count = 1;
    if (hash == 0x6BB683FC651CCE47u) {
        c->returns[0] = g_character;
    } else if (hash == 0xE368BC003B701E68u) {
        c->returns[0] = 1;
    } else if (hash == 0x37FD10C1898043D5u) {
        const auto* id = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(c->args[0]));
        *reinterpret_cast<int64_t*>(static_cast<uintptr_t>(c->args[1])) =
            id[1] == 0xBA36579Au ? 2 : 0; // strength 3, cardio 1
        c->returns[0] = 1;
    } else {
        CHECK(!"unexpected native");
    }
    return VISE_OK;
}

void game_calls(uint64_t rva, std::vector<uint64_t> args)
{
    uint64_t result = 0;
    Call call{args.data(), &result, static_cast<int32_t>(args.size()), 0};
    const int before = g_original_calls;
    reinterpret_cast<Handler*>(g_hooks.at(rva))(&call);
    CHECK(g_original_calls == before + 1); // the game's own code still runs
}

int g_port = 18066;

json get(const char* path)
{
    httplib::Client http("127.0.0.1", g_port);
    const auto res = http.Get(path);
    CHECK(res && res->status == 200);
    return json::parse(res->body);
}

int post(const char* path, const char* body, const char* type = "application/json",
         httplib::Headers headers = {})
{
    httplib::Client http("127.0.0.1", g_port);
    const auto res = http.Post(path, headers, body, type);
    CHECK(res);
    return res->status;
}

template <typename Fn> void eventually(Fn done)
{
    for (int i = 0; i < 100; ++i) {
        if (done(get("/api/state")))
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(!"timed out");
}

template <typename Fn> Fn symbol(void* module, const char* name)
{
#ifdef _WIN32
    return reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(module), name)));
#else
    return reinterpret_cast<Fn>(dlsym(module, name));
#endif
}

std::filesystem::path plugin_data_dir(const char* argv0)
{
#ifdef _WIN32
    return std::filesystem::absolute(argv0).parent_path() / "workout-vi";
#else
    (void)argv0;
    return std::filesystem::current_path() / "workout-vi";
#endif
}

} // namespace

int main(int argc, char** argv)
{
    CHECK(argc == 2);
    const auto dir = plugin_data_dir(argv[0]);
    std::filesystem::create_directories(dir);
    std::filesystem::remove(dir / "data.json");
    const auto use_port = [&](int port) {
        g_port = port;
        std::ofstream(dir / "config.json") << json{{"port", port}};
    };
    use_port(18066);

#ifdef _WIN32
    void* module = LoadLibraryA(argv[1]);
#else
    void* module = dlopen(argv[1], RTLD_NOW);
#endif
    CHECK(module);
    const auto init = symbol<vise_plugin_entry_fn>(module, "vise_plugin_init");
    const auto shutdown = symbol<vise_plugin_shutdown_fn>(module, "vise_plugin_shutdown");
    CHECK(init && shutdown);

    vise_host_api_v1 host{};
    host.size = sizeof(host);
    host.abi_major = 1;
    host.abi_minor = 6;
    host.log = &host_log;
    host.register_tick = &host_register_tick;
    host.unregister_tick = &host_unregister_tick;
    host.query_capability = &host_capability;
    host.target_image = &host_image;
    host.register_hook = &host_hook;
    host.invoke_native = &host_native;
    vise_plugin_info_v1 info{};
    CHECK(init(&host, &info) == VISE_OK);
    CHECK(info.abi_minor == 6);

    CHECK(g_hooks.size() == 3);
    CHECK(get("/api/state")["live"]["mode"] == "manual");
    g_tick(nullptr, 6.0); // retries the busy hook, reads the character
    CHECK(g_hooks.size() == 4);
    eventually([](const json& s) {
        return s["live"]["character"] == "Jason" && s["live"]["strength"] == 3 &&
               s["live"]["cardio"] == 1 && s["live"]["mode"] == "live";
    });

    // A gym visit. Upper halves of the argument cells are garbage on purpose.
    const uint64_t junk = 0xDEADBEEF00000000u;
    const uint64_t gym = joaat("some_gym");
    game_calls(0x04463A00u, {junk | gym});
    game_calls(0x04463AB0u, {junk | gym, junk | joaat("deadlift")});
    eventually([](const json& s) { return s["live"]["exercise"] == "deadlift"; });
    CHECK(post("/api/workout/start", "{}") == 200);
    CHECK(get("/api/state")["active"]["exercises"][0]["plan"]["level"] == 3);
    game_calls(0x04463A50u, {gym, joaat("deadlift"), 10, junk | 0x101});
    game_calls(0x04463B00u, {gym});
    eventually([](const json& s) { return s["live"]["inGym"] == false; });
    CHECK(get("/api/diagnostics")["events"].size() == 4);
    CHECK(get("/api/diagnostics")["events"][2]["args"][3] == 1);

    // Other websites and the simulator route stay outside.
    CHECK(post("/api/workout/discard", "{}", "text/plain") == 403);
    CHECK(post("/api/workout/discard", "{}", "application/json", {{"Host", "evil.com"}}) == 403);
    CHECK(post("/api/sim", R"({"kind":3})") == 400);
    CHECK(post("/api/workout/start", "[") == 400);
    {
        httplib::Client http("127.0.0.1", g_port);
        const auto page = http.Get("/");
        CHECK(page && page->body.find("Workout <b>VI</b>") != std::string::npos);
    }

    // Stop: the server is gone, late game calls are harmless, a reload works. The
    // reload finds its port taken at first and picks it up once it is free.
    shutdown(&host);
    CHECK(!g_tick);
    game_calls(0x04463A00u, {gym});
    CHECK(!httplib::Client("127.0.0.1", g_port).Get("/"));
    g_hooks.clear();
    use_port(18067);
    auto blocker = std::make_unique<httplib::Server>();
    blocker->set_socket_options([](socket_t) {});
    CHECK(blocker->bind_to_port("0.0.0.0", g_port));
    std::thread blocking([&] { blocker->listen_after_bind(); });
    blocker->wait_until_ready();
    CHECK(init(&host, &info) == VISE_OK);
    CHECK(g_hooks.size() == 4);
    blocker->stop();
    blocking.join();
    for (int i = 0; i < 100 && !httplib::Client("127.0.0.1", g_port).Get("/"); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(get("/api/state")["active"]["exercises"].size() == 1);
    shutdown(&host);
    std::puts("plugin tests passed");
}
