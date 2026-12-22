#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>

namespace SPS::Controllers {

// Realistic timing (off by default). Lengths are in game minutes, so a time scale
// of 20 makes 30 game minutes 90 real seconds, and a time scale of 1 makes them
// real minutes. The ranges come from published figures: most erections last a few
// minutes to about half an hour, sleep-related ones about 10 to 30 minutes, and
// the wait before the next one is about ten minutes.
namespace RealisticTiming {
    struct Range { int shortest; int longest; };
    inline constexpr Range kErection{ 5, 30 };
    inline constexpr Range kMorning{ 10, 30 };
    inline constexpr int kRest = 10;

    [[nodiscard]] inline std::int64_t RealMs(int gameMinutes, float timeScale)
    {
        // The game's default when the value is missing or unusable.
        const double scale = timeScale > 0.0F ? timeScale : 20.0;
        // Never shorter than a rise and fall can be seen.
        return std::max<std::int64_t>(5000, static_cast<std::int64_t>(gameMinutes * 60000.0 / scale));
    }
}

// Arousal at its maximum starts a timer for how long the erection lasts. When it
// runs out the caller puts arousal back to 0, and the player counts as spent for a
// rest period: some arousal mods cannot be written, and a written value takes a
// moment to come back. No game types, so it can be tested.
class ErectionTimer {
public:
    static constexpr float kPeakArousal = 99.5F;

    struct Inputs {
        std::int64_t now{ 0 };
        bool enabled{ false };
        // A scene, another mod's request or a forced physics mode is in control.
        bool blocked{ false };
        std::optional<float> arousal;
        // The player goes erect at this arousal; the timer never runs without it.
        float risePoint{ 0.0F };
        // At or below this the player goes soft anyway.
        float softPoint{ 0.0F };
    };
    enum class Event { none, started, finished, cancelled };
    struct Snapshot {
        std::int64_t untilMs{ 0 };  // 0 while no timer runs
        std::int64_t lengthMs{ 0 };
    };

    // lengthMs is used only when this call starts the timer.
    Event Update(const Inputs& in, std::int64_t lengthMs, std::int64_t restMs)
    {
        std::scoped_lock guard(lock_);
        if (!in.enabled) {
            const bool ran = untilMs_ > 0;
            ClearLocked();
            return ran ? Event::cancelled : Event::none;
        }
        const bool soft = in.arousal && *in.arousal <= in.softPoint;
        if (restUntilMs_ > 0 && (soft || in.now >= restUntilMs_)) restUntilMs_ = 0;
        if (untilMs_ > 0) {
            if (in.blocked || soft) {
                untilMs_ = 0;
                return Event::cancelled;
            }
            if (in.now < untilMs_) return Event::none;
            untilMs_ = 0;
            restUntilMs_ = in.now + restMs;
            return Event::finished;
        }
        if (in.blocked || restUntilMs_ > 0 || !in.arousal || *in.arousal < std::max(kPeakArousal, in.risePoint)) return Event::none;
        untilMs_ = in.now + lengthMs;
        lengthMs_ = lengthMs;
        return Event::started;
    }

    // Game time that passed outside the real-time clock (sleeping or waiting).
    void Advance(std::int64_t ms)
    {
        std::scoped_lock guard(lock_);
        if (untilMs_ > 0) untilMs_ = std::max<std::int64_t>(1, untilMs_ - ms);
        if (restUntilMs_ > 0) restUntilMs_ = std::max<std::int64_t>(1, restUntilMs_ - ms);
    }

    [[nodiscard]] bool Spent(std::int64_t now) const
    {
        std::scoped_lock guard(lock_);
        return restUntilMs_ > 0 && now < restUntilMs_;
    }

    [[nodiscard]] Snapshot Read() const
    {
        std::scoped_lock guard(lock_);
        return { untilMs_, lengthMs_ };
    }

    void Reset()
    {
        std::scoped_lock guard(lock_);
        ClearLocked();
    }

private:
    void ClearLocked()
    {
        untilMs_ = 0;
        lengthMs_ = 0;
        restUntilMs_ = 0;
    }

    mutable std::mutex lock_;
    std::int64_t untilMs_{ 0 };
    std::int64_t lengthMs_{ 0 };
    std::int64_t restUntilMs_{ 0 };
};

}
