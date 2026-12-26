#pragma once
// Hand-over from the game's threads to the app thread. Producers only copy a few
// words under a short lock: they never wait for disk or network.

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace wvi {

constexpr uint32_t kHashJason = 0x072B3FF4u; // joaat("player_jason")
constexpr uint32_t kHashLucia = 0xD058819Fu; // joaat("player_lucia")

// RAGE's case-insensitive one-at-a-time string hash.
constexpr uint32_t joaat(std::string_view text) noexcept
{
    uint32_t h = 0;
    for (char c : text) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        h += static_cast<uint8_t>(c);
        h += h << 10u;
        h ^= h >> 6u;
    }
    h += h << 3u;
    h ^= h >> 11u;
    h += h << 15u;
    return h;
}

struct GameEvent {
    enum class Kind { gym_entered, exercise_started, exercise_result, gym_exited, player };
    Kind kind{};
    // Raw native arguments; for `player`: character hash, strength level, cardio
    // level (1-based, 0 = unknown).
    std::array<uint32_t, 4> args{};
};

class EventQueue {
public:
    void push(const GameEvent& event) noexcept
    {
        {
            const std::lock_guard lock(mutex_);
            if (count_ == ring_.size())
                return; // the app thread is stuck; dropping beats stalling the game
            ring_[(head_ + count_++) % ring_.size()] = event;
        }
        ready_.notify_one();
    }

    // Waits up to `timeout` and moves everything queued into `out`.
    void drain(std::vector<GameEvent>& out, std::chrono::milliseconds timeout)
    {
        out.clear();
        std::unique_lock lock(mutex_);
        ready_.wait_for(lock, timeout, [this] { return count_ != 0; });
        for (; count_ != 0; --count_) {
            out.push_back(ring_[head_]);
            head_ = (head_ + 1) % ring_.size();
        }
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::array<GameEvent, 128> ring_{};
    std::size_t head_ = 0;
    std::size_t count_ = 0;
};

} // namespace wvi
