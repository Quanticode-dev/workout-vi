// Workout VI: VISE plugin. Watches the game's gym telemetry natives and serves the
// companion web app on the local network.

#include "service.hpp"

#include <vise.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using wvi::GameEvent;
using Kind = GameEvent::Kind;

// ---- Gym hooks (game build 1.0.2.1) --------------------------------------------
// The game's scripts report gym activity through four STATS natives. Their names and
// argument types come from VISE's native catalogue; what the values mean does not,
// so the app keeps the raw arguments for its diagnostics page.

constexpr std::string_view kBuild = "1.0.2.1";
constexpr uint32_t kCoffTimestamp = 0x6AF783D4u;

// What a GTA VI native handler receives.
struct NativeCallContext {
    const uint64_t* args;
    uint64_t* result;
    int32_t arg_count;
    int32_t reserved;
};
using NativeHandler = void(NativeCallContext* call);

struct GymHook {
    Kind kind;
    uint64_t rva;
    int32_t arg_count;
    NativeHandler* detour;
    NativeHandler* original = nullptr;
    vise_handle_t handle{};
    vise_status_t status = VISE_ERR_UNAVAILABLE;
};

template <std::size_t Index> void detour(NativeCallContext* call);

GymHook g_hooks[] = {
    {Kind::gym_entered, 0x04463A00u, 1, &detour<0>},      // _STAT_GYM_ENTERED(u32)
    {Kind::exercise_started, 0x04463AB0u, 2, &detour<1>}, // _STAT_GYM_EXERCISE_STARTED(u32, u32)
    {Kind::exercise_result, 0x04463A50u, 4, &detour<2>},  // _STAT_GYM_EXERCISE_RESULT(u32, u32, i32, b)
    {Kind::gym_exited, 0x04463B00u, 1, &detour<3>},       // _STAT_GYM_EXITED(u32)
};

// Never freed: a game thread may still be inside a detour after shutdown.
struct Shared {
    std::mutex mutex;
    wvi::EventQueue* events = nullptr; // null once the plugin has stopped
};
Shared& shared()
{
    static Shared* const instance = new Shared;
    return *instance;
}

void push(const GameEvent& event) noexcept
{
    Shared& s = shared();
    const std::lock_guard lock(s.mutex);
    if (s.events)
        s.events->push(event);
}

// Runs on a game thread outside VISE's fault guard: copy the arguments and get out.
template <std::size_t Index> void detour(NativeCallContext* call)
{
    const GymHook& hook = g_hooks[Index];
    if (call && call->args && call->arg_count >= hook.arg_count) {
        GameEvent event;
        event.kind = hook.kind;
        for (int32_t i = 0; i < hook.arg_count; ++i)
            event.args[static_cast<std::size_t>(i)] = static_cast<uint32_t>(call->args[i]);
        if (hook.kind == Kind::exercise_result)
            event.args[3] &= 0xFFu; // a bool; its upper bytes are not defined
        push(event);
    }
    hook.original(call);
}

// ---- Plugin state (script thread, except `hud_*`) --------------------------------

constexpr double kPollSeconds = 1.0;
constexpr double kHookRetrySeconds = 5.0;
constexpr int kHookRetries = 12;
constexpr double kHudSeconds = 20.0;

struct Plugin {
    vise::Host host{nullptr};
    std::unique_ptr<wvi::Service> service;
    vise_handle_t tick{};
    vise_handle_t hud{};
    bool natives = false;
    double until_poll = 0.0;
    double until_retry = kHookRetrySeconds;
    int retries = kHookRetries;
    bool hooks_settled = false;
    bool greeted = false;
    std::string hud_text;             // fixed before the HUD callback is registered
    std::atomic<double> hud_left{0.0};
};
Plugin* g_plugin = nullptr;

void log(vise_log_level_t level, const std::string& message)
{
    if (g_plugin)
        g_plugin->host.log(level, "workout-vi: " + message);
}

// Installs what is still missing. Returns true when there is nothing left to try.
bool install_hooks(Plugin& p)
{
    if (!p.host.has_hooks()) {
        log(VISE_LOG_WARN, "keine Hooks auf diesem Host; Übungen bitte von Hand wählen");
        return true;
    }
    vise_target_image_info_v1 image{};
    if (p.host.target_image(&image) != VISE_OK)
        return false;
    if (vise::view(image.build) != kBuild || image.coff_timestamp != kCoffTimestamp) {
        log(VISE_LOG_WARN, "unbekannter Spiel-Build; Übungen bitte von Hand wählen");
        return true;
    }
    bool settled = true;
    bool all = true;
    for (GymHook& hook : g_hooks) {
        if (hook.status == VISE_ERR_UNAVAILABLE)
            hook.status =
                p.host.register_hook(hook.rva, hook.detour, &hook.original, &hook.handle);
        settled = settled && hook.status != VISE_ERR_UNAVAILABLE;
        all = all && hook.status == VISE_OK;
    }
    if (all) {
        p.service->app().set_mode("live");
        log(VISE_LOG_INFO, "Gym-Erkennung aktiv");
    } else if (settled) {
        for (const GymHook& hook : g_hooks)
            if (hook.status != VISE_OK)
                log(VISE_LOG_WARN, "Gym-Hook " + std::to_string(static_cast<int>(hook.kind)) +
                                       " fehlt: " + vise_status_name(hook.status));
        // The start event alone is enough to follow the workout.
        if (g_hooks[1].status == VISE_OK)
            p.service->app().set_mode("live");
    }
    return settled;
}

// ---- Reading the character --------------------------------------------------------

constexpr uint64_t kGetPlayerCharacterHash = 0x6BB683FC651CCE47u;
constexpr uint64_t kStatIdIsValid = 0xE368BC003B701E68u;
constexpr uint64_t kStatIdGetInt = 0x37FD10C1898043D5u;

// "CurrentLevel" stats of the in-game Fitness app, as VISE Menu reads them.
constexpr uint32_t kStatPrefix = 0x29BF0DEEu;
constexpr uint32_t kStatStrength = 0xBA36579Au;
constexpr uint32_t kStatCardio = 0x151FA137u;
constexpr uint32_t kScopeJason = 0x25350E5Cu;
constexpr uint32_t kScopeLucia = 0xB3634B85u;

uint32_t read_level(const vise::Host& host, uint32_t skill, uint32_t scope)
{
    alignas(16) uint32_t id[4] = {kStatPrefix, skill, scope, ~0u};
    alignas(16) int64_t value[2] = {-1, -1};
    vise::NativeCall valid;
    valid.push_u64(reinterpret_cast<uintptr_t>(id));
    if (host.invoke_native(kStatIdIsValid, valid) != VISE_OK || !valid.return_bool())
        return 0;
    vise::NativeCall get;
    get.push_u64(reinterpret_cast<uintptr_t>(id));
    get.push_u64(reinterpret_cast<uintptr_t>(value));
    if (host.invoke_native(kStatIdGetInt, get) != VISE_OK || !get.return_bool())
        return 0;
    const auto level = static_cast<int32_t>(value[0]); // 0-based in the game
    return level >= 0 && level <= 4 ? static_cast<uint32_t>(level) + 1u : 0u;
}

void poll_player(Plugin& p)
{
    vise::NativeCall call;
    call.push_i32(0);
    if (p.host.invoke_native(kGetPlayerCharacterHash, call) != VISE_OK)
        return;
    const uint32_t who = call.return_u32();
    if (who != wvi::kHashJason && who != wvi::kHashLucia)
        return;
    if (!p.greeted && p.service->running()) { // the story is running: show the address now, not over a loading screen
        p.greeted = true;
        p.hud_left = kHudSeconds;
    }
    const uint32_t scope = who == wvi::kHashJason ? kScopeJason : kScopeLucia;
    push({Kind::player,
          {who, read_level(p.host, kStatStrength, scope), read_level(p.host, kStatCardio, scope),
           0}});
}

// ---- Callbacks --------------------------------------------------------------------

void VISE_CALL on_tick(void*, double dt)
{
    Plugin* const p = g_plugin;
    if (!p)
        return;
    if (const double left = p->hud_left.load(); left > 0.0)
        p->hud_left.store(std::max(0.0, left - dt));
    if (!p->hooks_settled && (p->until_retry -= dt) <= 0.0) {
        p->until_retry = kHookRetrySeconds;
        p->hooks_settled = install_hooks(*p) || --p->retries <= 0;
        if (p->hooks_settled && p->retries <= 0)
            log(VISE_LOG_WARN, "Gym-Hooks nicht installierbar; Übungen bitte von Hand wählen");
    }
    if (p->natives && (p->until_poll -= dt) <= 0.0) {
        p->until_poll = kPollSeconds;
        poll_player(*p);
    }
}

void VISE_CALL on_hud(void* user, const vise_draw_api_v1* draw)
{
    const auto* const p = static_cast<const Plugin*>(user);
    if (!draw || p->hud_left.load() <= 0.0)
        return;
    const auto text = vise::view(p->hud_text);
    float w = 0.0f;
    float h = 0.0f;
    draw->measure_text(draw->ctx, text, 1.0f, &w, &h);
    const float x = (draw->viewport_width - w) * 0.5f;
    draw->draw_rect(draw->ctx, x - 14.0f, 24.0f, w + 28.0f, h + 16.0f, 0.09f, 0.06f, 0.16f, 0.88f,
                    8.0f);
    draw->draw_text(draw->ctx, x, 32.0f, text, 1.0f, 1.0f, 0.72f, 0.55f, 1.0f,
                    VISE_TEXT_ALIGN_LEFT);
}

// Beside the runner's .exe, next to VISE's own plugins/ and scripts/.
std::filesystem::path data_directory()
{
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n > 0 && n < buf.size()) {
        buf.resize(n);
        return std::filesystem::path(buf).parent_path() / "workout-vi";
    }
#endif
    return std::filesystem::current_path() / "workout-vi";
}

void stop()
{
    {
        Shared& s = shared();
        const std::lock_guard lock(s.mutex);
        s.events = nullptr;
    }
    Plugin* const p = g_plugin;
    if (!p)
        return;
    if (vise_handle_valid(p->hud))
        (void)p->host.unregister_hud(p->hud);
    if (vise_handle_valid(p->tick))
        (void)p->host.unregister_tick(p->tick);
    for (GymHook& hook : g_hooks) { // VISE has removed them; `original` stays callable
        hook.handle = {};
        hook.status = VISE_ERR_UNAVAILABLE;
    }
    p->service.reset();
    g_plugin = nullptr;
    // `p` itself stays allocated: the render thread may still be in on_hud.
}

// Everything used here exists since ABI 1.6, so hosts older than the SDK header work.
constexpr uint16_t kMinAbiMinor = 6;

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info)
{
    if (!host || !info)
        return VISE_ERR_INVALID_ARG;
    if (host->abi_major != VISE_ABI_MAJOR || host->abi_minor < kMinAbiMinor)
        return VISE_ERR_ABI_MISMATCH;
    if (g_plugin)
        return VISE_ERR_ALREADY_REGISTERED;
    if (const auto status = vise::fill_info(info, "workout-vi", WVI_VERSION, "Workout VI");
        status != VISE_OK)
        return status;
    info->abi_minor = kMinAbiMinor;

    try {
        g_plugin = new Plugin;
        Plugin& p = *g_plugin;
        p.host = vise::Host(host);
        p.natives = p.host.has_natives();
        p.service = std::make_unique<wvi::Service>(
            data_directory(), false,
            [](const std::string& line) { log(VISE_LOG_INFO, line); });
        if (const auto status = p.host.register_tick(&on_tick, nullptr, &p.tick);
            status != VISE_OK) {
            stop();
            return status;
        }
        {
            Shared& s = shared();
            const std::lock_guard lock(s.mutex);
            s.events = &p.service->events();
        }
        p.hooks_settled = install_hooks(p);
        if (p.host.has_overlay_draw()) {
            p.hud_text = "Workout VI  -  " + p.service->url();
            (void)p.host.register_hud(&on_hud, &p, &p.hud);
        }
        return VISE_OK;
    } catch (const std::exception& e) {
        log(VISE_LOG_ERROR, e.what());
        stop();
        return VISE_ERR_INTERNAL;
    }
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host)
{
    if (g_plugin && g_plugin->host.get() == host)
        stop();
}
