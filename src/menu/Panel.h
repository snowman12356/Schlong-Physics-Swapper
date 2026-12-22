#pragma once

#include "Catalog.h"
#include "MenuPrefs.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>

// The SPS control panel: one page in SKSE Menu Framework holding a top strip, a
// page list, the open page and a status bar.
//
// Threads: the panel draws from a Snapshot that the game thread fills in, about
// ten times a second and only while the panel is on screen. Everything that
// touches the game goes back through Host::queue.
namespace SPS::Menu {

// Live values, copied on the game thread. Nothing here is read-back proof of
// the engines: the physics texts describe the owner SPS selected.
struct Snapshot {
    enum class Level { problem, waiting, good };

    Level statusLevel{ Level::waiting };
    std::string status;
    Level physicsLevel{ Level::waiting };
    std::string physics;
    Level sceneLevel{ Level::good };
    std::string scene;

    bool arousalValid{ false };
    bool arousalWritable{ false };
    float arousal{ 0.0F };

    int appliedAngle{ -1 };  // 0-20, or -1 when SPS has not applied one.
    int targetAngle{ 0 };
    bool angleMoving{ false };

    bool setupChecked{ false };
    int bonesFound{ 0 };

    int queuedAction{ -1 };  // -1 none, 0 soft test, 1 erect test, 2 repair
    int activeTest{ -1 };    // -1 none, 0 soft, 1 erect
    std::int64_t testUntilMs{ 0 };
    std::int64_t recordingUntilMs{ 0 };
    std::int64_t randomUntilMs{ 0 };
    int randomSeconds{ 0 };
    std::int64_t erectionUntilMs{ 0 };
    int erectionSeconds{ 0 };

    std::size_t warnings{ 0 };
    std::string firstWarning;
    std::string lastAction;
    bool saveFailed{ false };
};

// What the panel needs from the plugin. Functions marked "game thread" are only
// called from a queued task.
struct Host {
    const char* name{ "" };
    const char* version{ "" };
    const char* prefsPath{ "" };
    Core::Settings (*readSettings)() { nullptr };  // Any thread.
    std::int64_t (*nowMs)() { nullptr };           // Any thread. The clock of the *UntilMs values.
    void (*queue)(std::function<void()> task) { nullptr };
    // Game thread.
    void (*applySettings)(const Core::Settings& value, const Core::Settings& previous) { nullptr };
    Snapshot (*takeSnapshot)() { nullptr };
    void (*writeArousal)(float value) { nullptr };
    void (*testSoft)() { nullptr };
    void (*testErect)() { nullptr };
    void (*repair)() { nullptr };
    void (*refresh)() { nullptr };
    // Pages still drawn by the old code, by Page index. Null: drawn by the panel.
    std::array<void (*)(), kPageCount> oldPages{};
};

// Adds the panel to the framework. Returns the first framework function that is
// missing (the framework is too old; nothing was added), or null on success.
const char* Register(const Host& host);

// The settings as the menu shows them, including an edit that is still waiting.
// EditSettings replaces them; the change is applied once the control is let go.
Core::Settings DraftSettings();
void EditSettings(const Core::Settings& value);
// The settings were reloaded from disk: drop the undo step.
void SettingsReplaced();

// Game thread, from the regular SPS tick. Applies an edit whose control was
// still held when the menu closed.
void ApplyAbandonedEdit();

}
