#pragma once

#include "Settings.h"
#include <optional>
#include <string_view>

namespace SPS::Core {

struct NormalDecisionState {
    float arousal{ 0.0F };
    bool arousalValid{ false };
    bool ownerKnown{ false };
    bool usingCBPC{ false };
    bool spontaneousErectionActive{ false };
    // Realistic timing: resting after an erection ran its full time.
    bool spent{ false };
};

enum class SceneRole : int {
    unknown = 0,
    receiving = 1,
    penetrating = 2
};

struct SceneDecisionState {
    bool active{ false };
    bool currentCBPC{ false };
    bool entryStateValid{ false };
    bool entryCBPC{ false };
    bool roleValid{ false };
    SceneRole role{ SceneRole::unknown };
    NormalDecisionState normal{};
};

struct SexLabDecisionState : SceneDecisionState {
    bool recentPPARoleValid{ false };
    SceneRole recentPPARole{ SceneRole::unknown };
    bool classic{ false };  // original SexLab Framework: no role information
};

// Pure policy: it decides the requested owner but never touches Skyrim,
// Papyrus, FSMP or CBPC. Keeping this separate makes the most important SPS
// behaviour testable without starting the game.
// The arousal at which the player goes erect. Going soft again needs the
// hysteresis below it.
float ErectionPoint(const Settings& settings);
bool NormalSettingsWantCBPC(const Settings& settings, const NormalDecisionState& state);
bool SexLabSceneWantsCBPC(const Settings& settings, const SexLabDecisionState& state);
bool OStimSceneWantsCBPC(const Settings& settings, const SceneDecisionState& state);
bool SoftHandoffNeedsRetry(bool animating, bool ownerKnown, bool usingCBPC);
// Roles do not swap mid-scene in practice, but SexLab P+ can stop reporting an
// interaction for a stage. An already-seen penetrating role is kept when the
// next reading is missing or "not identified"; an explicit receiving role still
// replaces it (the caller debounces that). Cleared when the scene ends.
bool KeepPenetratingRole(bool storedValid, int storedRole, bool newValid, int newRole);
bool MaintenanceWantsCBPC(bool normalTarget, int manualTest, bool testActive);
bool ManualPhysicsTestHoldsControl(int pendingAction, bool pendingActive, bool visibleActive);
std::optional<float> ValidArousalReading(float reading);
bool IsSexLabThreadEvent(std::string_view name);
bool IsSexLabPhysicsReloadEvent(std::string_view name);
bool MatchesPlayerSceneThread(std::string_view argument, int playerThread);

}
