#include <RE/Skyrim.h>
#include <REL/Version.h>
#include <SKSE/SKSE.h>
#include <SKSEMenuFramework.h>
#include <fmt/format.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/null_sink.h>
#include <spdlog/sinks/ostream_sink.h>
#include <Windows.h>
#include "PPAInterface.h"
#include "PhysicsDecision.h"
#include "SettingsStore.h"
#include "SPSAPI.h"
#include "api/ExternalControlRegistry.h"
#include "controllers/ArousalController.h"
#include "controllers/ActorContext.h"
#include "controllers/PhysicsOwnershipController.h"
#include "controllers/SoftRecoveryCoordinator.h"
#include "controllers/PositionController.h"
#include "controllers/RecoveryController.h"
#include "controllers/SceneController.h"
#include "controllers/SceneState.h"
#include "diagnostics/ActivityLog.h"
#include "diagnostics/Diagnostics.h"
#include "diagnostics/SupportReport.h"
#include "menu/Panel.h"
#include "controllers/ErectionTimer.h"
#include "runtime/Compatibility.h"
#include "runtime/ActorBridgeAdapter.h"
#include "runtime/ActorIdentity.h"
#include "runtime/SchlongPresence.h"
#include "runtime/ApiActorReads.h"
#include "runtime/BasicNpcRuntime.h"
#include "controllers/BasicNpcPool.h"
#include "runtime/ManagedNpcRuntime.h"
#include "runtime/PapyrusGateway.h"
#include "runtime/PhysicsOwnershipAdapter.h"
#include "runtime/PositionBackendAdapter.h"
#include "runtime/SosPoseAngle.h"
#include "controllers/PoseTargets.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <shellapi.h>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace logger = SKSE::log;

namespace Mod {
namespace fs = std::filesystem;

constexpr auto kName = "Schlong Physics Swapper";
constexpr auto kVersion = "2.3.0.9";
constexpr auto kIni = "Data/SKSE/Plugins/SchlongPhysicsSwapper.ini";
constexpr auto kLegacyIni = "Data/SKSE/Plugins/UBEPhysicsSwitch.ini";
constexpr auto kReport = "Data/SKSE/Plugins/SchlongPhysicsSwapper_Diagnostics.txt";
constexpr auto kMenuPrefs = "Data/SKSE/Plugins/SchlongPhysicsSwapper_Menu.ini";
constexpr auto kClassicMenuMarker = "Data/SKSE/Plugins/SchlongPhysicsSwapper_ClassicMenu.txt";
constexpr auto kCaptureReport = "Data/SKSE/Plugins/SchlongPhysicsSwapper_DebugCapture.txt";
using SPS::Core::Settings;
using Diagnostics = SPS::Diagnostics::Snapshot;
using SPS::Runtime::ArousalProviderName;
using SPS::Runtime::ClassicArousedLoaded;
using SPS::Runtime::FsmpActorApiAvailable;
using SPS::Runtime::LegacySosLoaded;
using SPS::Runtime::LoadedDllVersion;
using SPS::Runtime::OslArousedLoaded;
using SPS::Runtime::PluginLoaded;
using SPS::Runtime::PositionBackendAvailable;
using SPS::Runtime::PositionBackendName;
using SPS::Runtime::SloArousedLoaded;
using SPS::Runtime::SoftbodyLoaded;
using SPS::Runtime::SoftBodyPhysicsLoaded;
using SPS::Runtime::SosAeNativeLoaded;
using SPS::Runtime::SosAeNativeModuleName;
using SPS::Runtime::TngLoaded;
Settings settings;
bool settingsLoaded{ false };  // protected by settingsLock
std::atomic<bool> settingsSaveFailed{ false };  // shown in the menu's status bar
Diagnostics diagnostics;
std::mutex settingsLock;
std::mutex diagnosticsLock;
SPS::Diagnostics::ActivityLog activityLog;
std::string runtimeVersion{ "unknown" };
std::string skseVersion{ "unknown" };
std::mutex debugCaptureLock;
std::vector<std::string> debugCaptureLines;
SPS::APIControl::ExternalControlRegistry apiRegistry;
// V4: a GetActorSceneRole call keeps the scene role queries running for 30 s even
// when the user's own role switching is off, so the answer is not always Unknown.
std::atomic<std::int64_t> apiSceneRoleInterestUntilMs{ 0 };
// Last scene state sent to V4 actor listeners (packed: bit 0 inScene, bits 1-2 role).
std::atomic<int> apiLastSceneEventState{ -1 };

SPS::Controllers::ArousalController arousalController;
SPS::Controllers::ActorWorkOwner playerArousalWriteOwner{ SPS::API::kPlayerFormID, {}, true };
SPS::Controllers::ActorContext playerContext{ 0x14 };
SPS::Controllers::PhysicsOwnershipController ownershipController{ playerContext.physics };
SPS::Controllers::PositionController positionController{ playerContext.position };
SPS::Controllers::RecoveryController recoveryController{ playerContext };
SPS::Controllers::SceneController sceneController;
std::atomic<bool> polling{ false };
std::atomic<bool> tickQueued{ false };
std::atomic<std::int64_t> diagnosticsRefreshDueMs{ 0 };
std::atomic<std::int64_t> playerBonesRefreshDueMs{ 0 };
// Set by an armour change; the equipment follow-up spends it on one more soft
// SMP reset after the late genital-node rebuild some outfits cause.
std::atomic<bool> equipSecondResetPending{ false };
// One more CBPC re-assert after an outfit change while erect. Only used when a
// rise or fall is running, because the background SMP-off check pauses for it.
std::atomic<bool> erectMeshSecondCheck{ false };
// Last equip or unequip of armour that can cover or replace the genitals.
// A player NiNode update without one (for example a RaceMenu BodyMorph apply)
// gets a plain ownership check instead of a full SMP rest rebuild.
std::atomic<std::int64_t> lastShaftEquipChangeMs{ 0 };
constexpr std::int64_t kShaftEquipWindowMs = 8000;

// Armour whose slots are all in this set never covers or replaces the
// genital mesh: head, hair, hands, forearms, amulet, ring, feet, calves,
// shield, long hair, circlet, ears, mouth, neck, face jewellery and the
// decapitation slots. Anything else (body 32, pelvis 49/52, unnamed mod
// slots, or an empty mask) keeps the full equipment recovery.
bool ArmorCanAffectShaft(const RE::TESObjectARMO* armor) {
    if (!armor) return true;
    using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
    constexpr std::uint32_t kNeverShaft =
        static_cast<std::uint32_t>(Slot::kHead) | static_cast<std::uint32_t>(Slot::kHair) |
        static_cast<std::uint32_t>(Slot::kHands) | static_cast<std::uint32_t>(Slot::kForearms) |
        static_cast<std::uint32_t>(Slot::kAmulet) | static_cast<std::uint32_t>(Slot::kRing) |
        static_cast<std::uint32_t>(Slot::kFeet) | static_cast<std::uint32_t>(Slot::kCalves) |
        static_cast<std::uint32_t>(Slot::kShield) | static_cast<std::uint32_t>(Slot::kLongHair) |
        static_cast<std::uint32_t>(Slot::kCirclet) | static_cast<std::uint32_t>(Slot::kEars) |
        static_cast<std::uint32_t>(Slot::kModMouth) | static_cast<std::uint32_t>(Slot::kModNeck) |
        static_cast<std::uint32_t>(Slot::kModFaceJewelry) |
        static_cast<std::uint32_t>(Slot::kDecapitateHead) | static_cast<std::uint32_t>(Slot::kDecapitate);
    const std::uint32_t mask = armor->GetSlotMask().underlying();
    return mask == 0 || (mask & ~kNeverShaft) != 0;
}
// The angle the player held when a node refresh reset the applied bend. A
// morph update (for example an arousal morph addon) raises the same player
// NiNode event as a real mesh change, and the reconnect that follows used to
// restart the rise from SOSBend-9 or the fall from the top. Remembering the
// held angle lets the reconnect continue from it instead of visibly dropping.
std::atomic<int> heldBendBeforeReconnect{ -1 };
std::atomic<std::int64_t> heldBendUntilMs{ 0 };
constexpr std::int64_t kHeldBendWindowMs = 20000;
std::atomic<std::int64_t> manualPhysicsTestUntilMs{ 0 };
std::atomic<int> activeManualPhysicsTest{ -1 };  // -1 none, 0 SMP, 1 CBPC
std::atomic<int> pendingQuickAction{ -1 };       // -1 none, 0 SMP test, 1 CBPC test, 2 repair
std::atomic<std::int64_t> pendingQuickActionUntilMs{ 0 };
std::atomic<std::int64_t> papyrusDispatchAllowedAfterMs{ 0 };
std::atomic<std::int64_t> debugCaptureStartedMs{ 0 };
std::atomic<std::int64_t> debugCaptureUntilMs{ 0 };
std::atomic<std::uint64_t> debugCaptureGeneration{ 0 };
std::atomic<unsigned> externalResetNotices{ 0 };
// The pending external re-check came from another mod's NotifyPhysicsReset. That
// mod rebuilt the SMP shaft from its live pose, so a soft shaft needs its resting
// pose baked again and not only an ownership check.
std::atomic<bool> externalResetNotified{ false };
std::atomic<unsigned> ownerRestorations{ 0 };
std::atomic<bool> fsmpCompatibilityWarningShown{ false };
std::atomic<bool> playerArousalWriteRequested{ false };
std::atomic<bool> playerArousalWriteInFlight{ false };
std::atomic<std::int64_t> playerArousalWriteSentMs{ 0 };
// The waiting write is the erection timer's reset, not a value the user set.
std::atomic<bool> playerArousalWriteFromTimer{ false };
std::atomic<float> requestedPlayerArousal{ 0.0F };
std::jthread pollThread;
std::jthread erectionAnimationThread;
std::jthread debugCaptureThread;
std::mutex randomLock;
std::mt19937 randomEngine{ std::random_device{}() };
SPS::Controllers::ErectionTimer erectionTimer;
const SPS::PPA::InterfaceV1* ppaAPI{ nullptr };
SPS::PPA::ListenerHandle ppaListener{ 0 };

void Evaluate(bool force = false);
void QuerySexLab();
void QuerySexLabRole();
void QueryOStimRole();
void RefreshDiagnostics();
std::string GpuSmpHint();
bool OslArousalWritesReady();
bool SoftBodyPhysicsCovers();
bool SmpIgnoresShaftCommands();
void RefreshPlayerBoneDiagnostics();
void Save(bool clearLegacyMarker);
bool PapyrusReadyForDispatch();
const char* PapyrusStatusText();
bool SexLabHasPriority(const Settings& copy);
bool OStimHasPriority(const Settings& copy);
bool AnySceneHasPriority(const Settings& copy);
void ApplyRequestedBend(bool force, bool animate, bool automatic);
void ApplyRequestedSoftBend(bool force, bool animate);
void ScheduleSoftAngleRefresh(int delayMs = 350);
void ScheduleSoftPoseResetAfterScene(std::int64_t sceneEndedMs);
void RunSoftAngleRefresh();
void CancelErectionAnimation();
void StartGradualRelaxation(const Settings& copy);
bool ClearResolvedPositionError();
std::string BuildReport();
std::int64_t NowMs();
void Record(std::string message, bool error = false);
std::optional<SPS::APIControl::Request> ActiveAPIRequest();
void ClearAPIRequests();
void ClearNpcEventState();
void ScheduleExternalOwnerRepair(int delayMs, std::string_view reason);
bool SetOwner(bool cbpc, bool force = false);
bool QueueOwnershipHandoff(
    bool cbpc,
    SPS::Controllers::OwnershipPurpose purpose,
    bool softTransition = false);
void FinishOwnershipHandoff(std::uint64_t generation, bool success);
void ReportSmpDrift(const SPS::Controllers::OwnershipCompletion& completion);
void ProcessPendingQuickAction();

const char* SexLabRoleName(int role) {
    switch (role) {
    case 1: return "Receiving / bottom";
    case 2: return "Penetrating / top";
    default: return "Not identified";
    }
}

bool PPAOwnsPosition() {
    if (::GetModuleHandleW(SPS::PPA::kPluginDLL) == nullptr) return false;
    // P+ knows the player's directional role. A receiving player keeps the
    // state captured when the scene started; PPA owns scene alignment only
    // when that locked state is CBPC/erect. Penetrating is always CBPC.
    if (sceneController.State().sexLab.active.load() && sceneController.State().sexLab.roleValid.load()) {
        if (sceneController.State().sexLab.role.load() == 1) return playerContext.physics.usingCBPC.load();
        if (sceneController.State().sexLab.role.load() == 2) return true;
        return playerContext.physics.usingCBPC.load();
    }
    // The listener gives exact scene state on current PPA builds. Retain the
    // conservative SexLab fallback for older PPA versions without the export.
    const bool recentPPAUpdate = sceneController.State().ppa.sceneActive.load() && NowMs() - sceneController.State().ppa.lastUpdateMs.load() < 3000;
    return recentPPAUpdate || (sceneController.State().sexLab.valid.load() && sceneController.State().sexLab.active.load());
}

std::int64_t NowMs() {
    return SPS::Runtime::NowMs();
}

void ScheduleExternalOwnerRepair(int delayMs, std::string_view reason) {
    if (!playerContext.physics.known.load()) {
        externalResetNotified.store(false);
        return;
    }
    recoveryController.ScheduleExternalOwnerRepair(NowMs(), delayMs);
    ++externalResetNotices;
    logger::info("Physics owner re-check scheduled after {}", reason);
}

std::optional<SPS::APIControl::Request> ActiveAPIRequest() {
    return apiRegistry.Active(NowMs());
}

void ClearAPIRequests() {
    const auto cleared = apiRegistry.Clear() + apiRegistry.ClearRiseHolds();
    apiLastSceneEventState.store(-1);
    ClearNpcEventState();
    if (cleared > 0) {
        Record(fmt::format("Compatibility API released {} request(s) for the new game session", cleared));
    }
}

SPS::API::ControlSource CurrentAPIControlSource() {
    if (ActiveAPIRequest()) return SPS::API::ControlSource::ExternalAPI;
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (AnySceneHasPriority(copy)) return SPS::API::ControlSource::Scene;
    if (playerContext.physics.known.load()) return SPS::API::ControlSource::SPS;
    return SPS::API::ControlSource::None;
}

void QueueAPIEvaluation(bool force) {
    if (auto* tasks = SKSE::GetTaskInterface()) {
        tasks->AddTask([force] {
            if (force) {
                const auto request = ActiveAPIRequest();
                const bool alreadyApplied = request && playerContext.physics.known.load() &&
                    playerContext.physics.usingCBPC.load() == (request->state == SPS::API::PhysicsState::CBPC);
                if (alreadyApplied) {
                    Evaluate(false);
                    return;
                }
            }
            Evaluate(force);
        });
    }
}

void NotifyAPIStateChanged(SPS::API::PhysicsState previousState, SPS::API::PhysicsState currentState) {
    const auto listeners = apiRegistry.Listeners();
    if (listeners.empty()) return;
    const auto request = ActiveAPIRequest();
    SPS::API::StateChangedEvent event;
    event.previousState = previousState;
    event.currentState = currentState;
    event.source = request ? SPS::API::ControlSource::ExternalAPI : CurrentAPIControlSource();
    event.activeRequest = request ? request->handle : 0;
    for (const auto& listener : listeners) {
        if (!listener.callback) continue;
        try {
            listener.callback(&event, listener.userData);
        } catch (...) {
            Record("SPS-API-001: A compatibility API state listener threw an exception", true);
        }
    }
}

std::uint32_t __cdecl APIGetCapabilities() {
    using SPS::API::Capability;
    return static_cast<std::uint32_t>(Capability::Player) |
        static_cast<std::uint32_t>(Capability::TimedRequests) |
        static_cast<std::uint32_t>(Capability::StateListeners) |
        static_cast<std::uint32_t>(Capability::ActorAwareABI) |
        static_cast<std::uint32_t>(Capability::ResetNotification);
}

std::uint32_t __cdecl APIGetCapabilitiesV2() {
    using SPS::API::Capability;
    return APIGetCapabilities() |
        static_cast<std::uint32_t>(Capability::LiveArousalReadback) |
        static_cast<std::uint32_t>(Capability::ErectThresholdReadback);
}

bool __cdecl APIIsActorSupported(std::uint32_t actorFormID) {
    return actorFormID == SPS::API::kPlayerFormID;
}

SPS::API::Result __cdecl APIGetState(std::uint32_t actorFormID, SPS::API::StateSnapshot* snapshot) {
    if (!snapshot || snapshot->apiVersion != SPS::API::kVersion ||
        snapshot->size < sizeof(SPS::API::StateSnapshot))
        return SPS::API::Result::InvalidArgument;
    if (!APIIsActorSupported(actorFormID)) return SPS::API::Result::UnsupportedActor;
    const auto request = ActiveAPIRequest();
    snapshot->actorFormID = actorFormID;
    snapshot->state = playerContext.physics.known.load() ?
        (playerContext.physics.usingCBPC.load() ? SPS::API::PhysicsState::CBPC : SPS::API::PhysicsState::SMP) :
        SPS::API::PhysicsState::Unknown;
    snapshot->source = request ? SPS::API::ControlSource::ExternalAPI : CurrentAPIControlSource();
    snapshot->arousal = arousalController.Valid() ? arousalController.Value() : 0.0F;
    snapshot->activeRequest = request ? request->handle : 0;
    snapshot->activeRequestCount = static_cast<std::uint32_t>(apiRegistry.Count());
    return playerContext.physics.known.load() ? SPS::API::Result::Success : SPS::API::Result::NotReady;
}

SPS::API::Result __cdecl APIGetArousal(std::uint32_t actorFormID, float* arousal) {
    if (!arousal) return SPS::API::Result::InvalidArgument;
    if (!APIIsActorSupported(actorFormID)) return SPS::API::Result::UnsupportedActor;
    const auto reading = arousalController.Reading();
    if (!reading) return SPS::API::Result::NotReady;
    *arousal = *reading;
    return SPS::API::Result::Success;
}

std::uint32_t __cdecl APIGetCapabilitiesV3() {
    using SPS::API::Capability;
    return APIGetCapabilitiesV2() |
        static_cast<std::uint32_t>(Capability::ActorArousalReadback) |
        static_cast<std::uint32_t>(Capability::ActorSceneReadback);
}

// V3. Any loaded actor. The player is answered from SPS's own state; every other
// actor is read through the arousal provider. Game thread only.
SPS::API::Result __cdecl APIGetActorArousal(std::uint32_t actorFormID, float* arousal) {
    if (!arousal) return SPS::API::Result::InvalidArgument;
    if (actorFormID == SPS::API::kPlayerFormID) return APIGetArousal(actorFormID, arousal);
    switch (SPS::Runtime::ReadApiActorArousal(actorFormID, arousal)) {
    case SPS::Runtime::ApiActorRead::ready: return SPS::API::Result::Success;
    case SPS::Runtime::ApiActorRead::notReady: return SPS::API::Result::NotReady;
    default: return SPS::API::Result::UnsupportedActor;
    }
}

// True during a SexLab/OStim scene, while Accurate Penetration is reporting one,
// and for the scene-end delay afterwards. Reads only scene state: it does not
// depend on who controls physics, so a rise hold, a RequestPhysics hold or an
// SPS-owned handoff never hides a scene.
bool PlayerInSceneForAPI(int delayMs) {
    const auto now = NowMs();
    const auto& state = sceneController.State();
    const auto recent = [&](std::int64_t endedMs) {
        return endedMs > 0 && now - endedMs < delayMs;
    };
    const bool ppaScene = state.ppa.sceneActive.load() && now - state.ppa.lastUpdateMs.load() < 3000;
    return state.sexLab.active.load() || state.ostim.active.load() || ppaScene ||
        recent(state.sexLab.endedMs.load()) || recent(state.ostim.endedMs.load());
}

SPS::API::SceneRole PlayerSceneRoleForAPI() {
    using SPS::API::SceneRole;
    const auto toRole = [](int value) {
        return value == 1 ? SceneRole::Receiving : value == 2 ? SceneRole::Penetrating : SceneRole::Unknown;
    };
    const auto now = NowMs();
    const auto& state = sceneController.State();
    if (state.ostim.active.load() && state.ostim.roleValid.load()) return toRole(state.ostim.role.load());
    if (state.sexLab.active.load() && state.sexLab.roleValid.load()) return toRole(state.sexLab.role.load());
    if (state.ppa.sceneActive.load() && state.ppa.sceneRoleValid.load() &&
        now - state.ppa.lastUpdateMs.load() < 3000)
        return toRole(state.ppa.sceneRole.load());
    return SceneRole::Unknown;
}

// V3. True during a scene and for the scene-end delay afterwards.
SPS::API::Result __cdecl APIIsActorInScene(std::uint32_t actorFormID, bool* inScene) {
    if (!inScene) return SPS::API::Result::InvalidArgument;
    int delayMs;
    { std::scoped_lock lock(settingsLock); delayMs = settings.sceneEndDelayMs; }
    if (actorFormID == SPS::API::kPlayerFormID) {
        *inScene = PlayerInSceneForAPI(delayMs);
        return SPS::API::Result::Success;
    }
    switch (SPS::Runtime::ReadApiActorScene(actorFormID, inScene, delayMs,
            papyrusDispatchAllowedAfterMs.load())) {
    case SPS::Runtime::ApiActorRead::ready: return SPS::API::Result::Success;
    case SPS::Runtime::ApiActorRead::notReady: return SPS::API::Result::NotReady;
    default: return SPS::API::Result::UnsupportedActor;
    }
}

std::uint32_t __cdecl APIGetCapabilitiesV4() {
    return APIGetCapabilitiesV3() | SPS::API::kCapabilitySceneRoleReadback |
        SPS::API::kCapabilityRiseHold | SPS::API::kCapabilityActorEvents;
}

// V4. Player only. Asking keeps the scene role queries running for 30 s, so the
// answer does not depend on the user's own role-switching setting.
SPS::API::Result __cdecl APIGetActorSceneRole(std::uint32_t actorFormID, SPS::API::SceneRole* role) {
    if (!role) return SPS::API::Result::InvalidArgument;
    if (actorFormID != SPS::API::kPlayerFormID) return SPS::API::Result::UnsupportedActor;
    apiSceneRoleInterestUntilMs.store(NowMs() + 30000);
    *role = PlayerSceneRoleForAPI();
    return SPS::API::Result::Success;
}

bool ApiWantsSceneRole() {
    return apiRegistry.HasActorListeners() || NowMs() < apiSceneRoleInterestUntilMs.load();
}

void DispatchActorEvent(SPS::API::ActorEventKind kind) {
    const auto listeners = apiRegistry.ActorListeners();
    if (listeners.empty()) return;
    int delayMs;
    { std::scoped_lock lock(settingsLock); delayMs = settings.sceneEndDelayMs; }
    SPS::API::ActorEvent event;
    event.kind = kind;
    const auto reading = arousalController.Reading();
    event.arousalValid = reading ? 1u : 0u;
    event.arousal = reading ? *reading : 0.0F;
    event.inScene = PlayerInSceneForAPI(delayMs) ? 1u : 0u;
    event.role = PlayerSceneRoleForAPI();
    for (const auto& listener : listeners) {
        if (!listener.callback) continue;
        try {
            listener.callback(&event, listener.userData);
        } catch (...) {
            Record("SPS-API-002: A compatibility API actor listener threw an exception", true);
        }
    }
}

int PackedSceneStateForAPI() {
    int delayMs;
    { std::scoped_lock lock(settingsLock); delayMs = settings.sceneEndDelayMs; }
    return (PlayerInSceneForAPI(delayMs) ? 1 : 0) | (static_cast<int>(PlayerSceneRoleForAPI()) << 1);
}

// Called from the poll. Sends SceneChanged when inScene or the role differs from
// what listeners were last told.
void NotifyAPISceneChangeIfNeeded() {
    if (!apiRegistry.HasActorListeners()) {
        apiLastSceneEventState.store(-1);
        return;
    }
    const int packed = PackedSceneStateForAPI();
    const int previous = apiLastSceneEventState.exchange(packed);
    if (previous != -1 && previous != packed) DispatchActorEvent(SPS::API::ActorEventKind::SceneChanged);
}

// V4. Runs on the game thread just before SPS evaluates a changed arousal value.
void NotifyAPIArousalChanged() {
    DispatchActorEvent(SPS::API::ActorEventKind::ArousalChanged);
}

SPS::API::RequestHandle __cdecl APIRequestRiseHold(const SPS::API::RiseHoldRequest* request) {
    if (!request || request->apiVersion != SPS::API::kVersionV4 ||
        request->size < sizeof(SPS::API::RiseHoldRequest) ||
        !APIIsActorSupported(request->actorFormID) || request->durationMilliseconds == 0)
        return 0;
    {
        std::scoped_lock lock(settingsLock);
        if (!settings.enabled) return 0;
    }
    const auto stored = apiRegistry.AddRiseHold(*request, NowMs());
    logger::info("Compatibility API: {} asked SPS to wait before the CBPC rise for up to {} ms",
        stored.requester,
        (std::min)(request->durationMilliseconds, SPS::API::kMaxRiseHoldMilliseconds));
    return stored.handle;
}

SPS::API::Result __cdecl APIReleaseRiseHold(SPS::API::RequestHandle request) {
    if (request == 0) return SPS::API::Result::InvalidArgument;
    const auto requester = apiRegistry.ReleaseRiseHold(request);
    if (!requester) return SPS::API::Result::NotFound;
    logger::info("Compatibility API: {} released its rise hold", *requester);
    // The rise the hold was delaying can start now.
    QueueAPIEvaluation(false);
    return SPS::API::Result::Success;
}

SPS::API::ListenerHandle __cdecl APIRegisterActorEventListener(
    SPS::API::ActorEventCallback callback, void* userData) {
    const auto handle = apiRegistry.RegisterActorListener(callback, userData);
    // Baseline for SceneChanged: the listener reads the current scene itself.
    if (handle != 0) apiLastSceneEventState.store(PackedSceneStateForAPI());
    return handle;
}

SPS::API::Result __cdecl APIUnregisterActorEventListener(SPS::API::ListenerHandle listener) {
    if (listener == 0) return SPS::API::Result::InvalidArgument;
    return apiRegistry.UnregisterActorListener(listener) ?
        SPS::API::Result::Success : SPS::API::Result::NotFound;
}

// ---- V5: read-only NPC state, scene role and events -------------------------

std::uint32_t __cdecl APIGetCapabilitiesV5() {
    return APIGetCapabilitiesV4() | SPS::API::kCapabilityActorState |
        SPS::API::kCapabilityActorSceneRole | SPS::API::kCapabilityNpcEvents;
}

// ---- V6: does the actor have a schlong --------------------------------------

std::uint32_t __cdecl APIGetCapabilitiesV6() {
    return APIGetCapabilitiesV5() | SPS::API::kCapabilityActorSchlong;
}

// V6. The player or a managed NPC: those are the actors SPS keeps identities for.
SPS::API::Result __cdecl APIGetActorSchlong(std::uint32_t actorFormID, SPS::API::ActorSchlongSnapshot* snapshot) {
    using namespace SPS::API;
    if (!snapshot || snapshot->apiVersion != kVersionV6 || snapshot->size < sizeof(ActorSchlongSnapshot))
        return Result::InvalidArgument;
    if (actorFormID != kPlayerFormID && !SPS::Runtime::ReadManagedNpcApiState(actorFormID))
        return Result::UnsupportedActor;
    auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorFormID);
    if (!actor || actor->IsDeleted() || !actor->Is3DLoaded()) return Result::NotReady;
    std::string addon;
    const auto decision = SPS::Runtime::ReadActorSchlong(actor, addon);
    if (!decision.ready) return Result::NotReady;
    // SOS AE identities are not refreshed while SPS is off, and a consumer turns
    // itself off on None, so a possibly stale None is not handed out.
    if (decision.state == SchlongState::None) {
        std::scoped_lock lock(settingsLock);
        if (!settings.enabled) return Result::NotReady;
    }
    ActorSchlongSnapshot out;
    out.actorFormID = actorFormID;
    out.state = decision.state;
    out.source = decision.source;
    addon.copy(out.addonName, sizeof(out.addonName) - 1);
    *snapshot = out;
    return Result::Success;
}

SPS::API::SceneRole ApiRoleFromInt(int value) {
    return value == 1 ? SPS::API::SceneRole::Receiving :
        value == 2 ? SPS::API::SceneRole::Penetrating : SPS::API::SceneRole::Unknown;
}

// V5. The player, or a loaded NPC (cached; the first NPC call is NotReady).
SPS::API::Result __cdecl APIGetAnyActorSceneRole(std::uint32_t actorFormID, SPS::API::SceneRole* role) {
    if (!role) return SPS::API::Result::InvalidArgument;
    if (actorFormID == SPS::API::kPlayerFormID) return APIGetActorSceneRole(actorFormID, role);
    // A managed NPC's role is already read by its driver. Its own Papyrus query
    // for the same actor competes with the API probe for one request slot, and
    // the probe then answered with a stale role (2026-11-25 log).
    if (const auto managed = SPS::Runtime::ReadManagedNpcApiState(actorFormID); managed && managed->sceneRole) {
        *role = ApiRoleFromInt(*managed->sceneRole);
        return SPS::API::Result::Success;
    }
    int value = 0;
    switch (SPS::Runtime::ReadApiActorSceneRole(actorFormID, &value, papyrusDispatchAllowedAfterMs.load())) {
    case SPS::Runtime::ApiActorRead::ready:
        *role = ApiRoleFromInt(value);
        return SPS::API::Result::Success;
    case SPS::Runtime::ApiActorRead::notReady: return SPS::API::Result::NotReady;
    default: return SPS::API::Result::UnsupportedActor;
    }
}

// True when the scene framework cannot report a role at all (classic SexLab, no
// OStim, no PPA role), as opposed to a role that is only not identified yet.
bool SceneRoleUnsupportedForAPI(bool inScene, SPS::API::SceneRole role) {
    return inScene && role == SPS::API::SceneRole::Unknown && SPS::Runtime::SexLabClassicLoaded() &&
        !SPS::Runtime::PluginLoaded({ "OStim.esp" }) && !SPS::Runtime::ModuleLoaded(L"OStim.dll");
}

// V5. Player or any loaded actor. validFlags says which fields were readable.
SPS::API::Result __cdecl APIGetActorState(std::uint32_t actorFormID, SPS::API::ActorStateSnapshot* snapshot) {
    using namespace SPS::API;
    if (!snapshot || snapshot->apiVersion != kVersionV5 || snapshot->size < sizeof(ActorStateSnapshot))
        return Result::InvalidArgument;
    ActorStateSnapshot out;
    out.actorFormID = actorFormID;
    int delayMs;
    { std::scoped_lock lock(settingsLock); delayMs = settings.sceneEndDelayMs; }
    if (actorFormID == kPlayerFormID) {
        out.managed = 1;
        if (playerContext.physics.known.load()) {
            out.state = playerContext.physics.usingCBPC.load() ? PhysicsState::CBPC : PhysicsState::SMP;
            out.validFlags |= kStatePhysicsValid;
        }
        out.source = CurrentAPIControlSource();
        if (const auto reading = arousalController.Reading()) {
            out.arousal = *reading;
            out.validFlags |= kStateArousalValid;
        }
        out.inScene = PlayerInSceneForAPI(delayMs) ? 1u : 0u;
        out.role = PlayerSceneRoleForAPI();
        out.validFlags |= kStateSceneValid | kStateRoleValid;
        if (SceneRoleUnsupportedForAPI(out.inScene != 0, out.role)) out.validFlags |= kStateRoleUnsupported;
    } else {
        auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorFormID);
        if (!actor || actor->IsDeleted() || actor->IsDisabled() || !actor->Is3DLoaded())
            return Result::UnsupportedActor;
        if (const auto managed = SPS::Runtime::ReadManagedNpcApiState(actorFormID)) {
            out.managed = 1;
            if (managed->physicsKnown) {
                out.state = managed->usingCBPC ? PhysicsState::CBPC : PhysicsState::SMP;
                out.source = ControlSource::SPS;
                out.validFlags |= kStatePhysicsValid;
            }
            if (managed->arousal) {
                out.arousal = *managed->arousal;
                out.validFlags |= kStateArousalValid;
            }
        }
        if (!(out.validFlags & kStateArousalValid)) {
            float arousal = 0.0F;
            if (SPS::Runtime::ReadApiActorArousal(actorFormID, &arousal) == SPS::Runtime::ApiActorRead::ready) {
                out.arousal = arousal;
                out.validFlags |= kStateArousalValid;
            }
        }
        bool inScene = false;
        if (SPS::Runtime::ReadApiActorScene(actorFormID, &inScene, delayMs,
                papyrusDispatchAllowedAfterMs.load()) == SPS::Runtime::ApiActorRead::ready) {
            out.inScene = inScene ? 1u : 0u;
            out.validFlags |= kStateSceneValid;
        }
        int role = 0;
        if (const auto managed = SPS::Runtime::ReadManagedNpcApiState(actorFormID); managed && managed->sceneRole) {
            out.role = ApiRoleFromInt(*managed->sceneRole);
            out.validFlags |= kStateRoleValid;
        } else if (SPS::Runtime::ReadApiActorSceneRole(actorFormID, &role,
                       papyrusDispatchAllowedAfterMs.load()) == SPS::Runtime::ApiActorRead::ready) {
            out.role = ApiRoleFromInt(role);
            out.validFlags |= kStateRoleValid;
        }
        if ((out.validFlags & kStateSceneValid) && SceneRoleUnsupportedForAPI(out.inScene != 0, out.role))
            out.validFlags |= kStateRoleUnsupported;
    }
    *snapshot = out;
    return Result::Success;
}

struct NpcEventLast {
    bool arousalValid{ false };
    float arousal{ 0.0F };
    int scene{ -1 };  // packed inScene | role << 1; -1 until first read
};
std::unordered_map<std::uint32_t, NpcEventLast> npcEventLast;

void ClearNpcEventState() {
    npcEventLast.clear();
}

void DispatchNpcEvent(const std::vector<SPS::APIControl::ActorListener>& listeners,
    const SPS::API::ActorEvent& event) {
    for (const auto& listener : listeners) {
        if (!listener.callback) continue;
        try {
            listener.callback(&event, listener.userData);
        } catch (...) {
            Record("SPS-API-003: A compatibility API NPC listener threw an exception", true);
        }
    }
}

// Runs once per service tick for each managed NPC while NPC listeners exist.
// Game thread. Raises ArousalChanged and SceneChanged.
void NpcEventTick(std::uint32_t formID, std::optional<float> arousal, std::int64_t allowedAfterMs) {
    const auto listeners = apiRegistry.NpcListeners();
    if (listeners.empty()) return;
    int delayMs;
    { std::scoped_lock lock(settingsLock); delayMs = settings.sceneEndDelayMs; }
    auto& last = npcEventLast[formID];

    bool inScene = false;
    const bool sceneReady = SPS::Runtime::ReadApiActorScene(formID, &inScene, delayMs, allowedAfterMs) ==
        SPS::Runtime::ApiActorRead::ready;
    int role = 0;
    // A scene with no SexLab/OStim has no role; treat that as Unknown, not pending.
    const bool roleReady = SPS::Runtime::ReadApiActorSceneRole(formID, &role, allowedAfterMs) ==
        SPS::Runtime::ApiActorRead::ready;
    if (!roleReady) role = 0;

    SPS::API::ActorEvent event;
    event.actorFormID = formID;
    event.arousalValid = arousal ? 1u : 0u;
    event.arousal = arousal ? *arousal : 0.0F;
    event.inScene = (sceneReady && inScene) ? 1u : 0u;
    event.role = ApiRoleFromInt(role);

    if (arousal && (!last.arousalValid || std::fabs(*arousal - last.arousal) >= 0.5F)) {
        last.arousalValid = true;
        last.arousal = *arousal;
        event.kind = SPS::API::ActorEventKind::ArousalChanged;
        DispatchNpcEvent(listeners, event);
    }
    if (sceneReady) {
        const int packed = (inScene ? 1 : 0) | (role << 1);
        const int previous = last.scene;
        last.scene = packed;
        if (previous != -1 && previous != packed) {
            event.kind = SPS::API::ActorEventKind::SceneChanged;
            DispatchNpcEvent(listeners, event);
        }
    }
}

SPS::API::ListenerHandle __cdecl APIRegisterNpcEventListener(
    SPS::API::ActorEventCallback callback, void* userData) {
    const auto handle = apiRegistry.RegisterNpcListener(callback, userData);
    if (handle != 0) SPS::Runtime::SetManagedNpcTickSink(NpcEventTick);
    return handle;
}

SPS::API::Result __cdecl APIUnregisterNpcEventListener(SPS::API::ListenerHandle listener) {
    if (listener == 0) return SPS::API::Result::InvalidArgument;
    if (!apiRegistry.UnregisterNpcListener(listener)) return SPS::API::Result::NotFound;
    if (!apiRegistry.HasNpcListeners()) {
        SPS::Runtime::SetManagedNpcTickSink({});
        npcEventLast.clear();
    }
    return SPS::API::Result::Success;
}

SPS::API::Result __cdecl APIGetErectThreshold(float* threshold) {
    if (!threshold) return SPS::API::Result::InvalidArgument;
    std::scoped_lock lock(settingsLock);
    if (!settingsLoaded) return SPS::API::Result::NotReady;
    *threshold = settings.threshold;
    return SPS::API::Result::Success;
}

SPS::API::RequestHandle __cdecl APIRequestPhysics(const SPS::API::PhysicsRequest* request) {
    if (!request || request->apiVersion != SPS::API::kVersion ||
        request->size < sizeof(SPS::API::PhysicsRequest) ||
        !APIIsActorSupported(request->actorFormID) ||
        (request->state != SPS::API::PhysicsState::SMP && request->state != SPS::API::PhysicsState::CBPC))
        return 0;
    {
        std::scoped_lock lock(settingsLock);
        if (!settings.enabled) return 0;
    }

    const auto stored = apiRegistry.Add(*request, NowMs());
    Record(fmt::format("Compatibility API: {} requested {} for the player{}",
        stored.requester,
        stored.state == SPS::API::PhysicsState::CBPC ? "CBPC" : "SMP",
        request->durationMilliseconds > 0 ? fmt::format(" for {} ms", request->durationMilliseconds) : " until released"));
    QueueAPIEvaluation(true);
    return stored.handle;
}

SPS::API::Result __cdecl APIReleasePhysics(SPS::API::RequestHandle request) {
    if (request == 0) return SPS::API::Result::InvalidArgument;
    const auto requester = apiRegistry.Release(request);
    if (!requester) return SPS::API::Result::NotFound;
    Record(fmt::format("Compatibility API: {} released player physics control", *requester));
    QueueAPIEvaluation(false);
    return SPS::API::Result::Success;
}

SPS::API::Result __cdecl APINotifyPhysicsReset(std::uint32_t actorFormID) {
    if (!APIIsActorSupported(actorFormID)) return SPS::API::Result::UnsupportedActor;
    {
        std::scoped_lock lock(settingsLock);
        if (!settings.enabled) return SPS::API::Result::NotReady;
    }
    if (!playerContext.physics.known.load()) return SPS::API::Result::NotReady;
    externalResetNotified.store(true);
    ScheduleExternalOwnerRepair(750, "a compatibility API reset notification");
    return SPS::API::Result::Success;
}

SPS::API::ListenerHandle __cdecl APIRegisterStateListener(
    SPS::API::StateChangedCallback callback, void* userData) {
    return apiRegistry.RegisterListener(callback, userData);
}

SPS::API::Result __cdecl APIUnregisterStateListener(SPS::API::ListenerHandle listener) {
    if (listener == 0) return SPS::API::Result::InvalidArgument;
    return apiRegistry.UnregisterListener(listener) ?
        SPS::API::Result::Success : SPS::API::Result::NotFound;
}

void ResetPPASceneTracking(int ignoreMs = 0) {
    sceneController.ResetPPA(ignoreMs);
}

void __cdecl OnPPAUpdate(const SPS::PPA::AnimationUpdateEvent* event, void*) {
    if (!event || event->apiVersion != SPS::PPA::kVersion ||
        event->size < sizeof(SPS::PPA::AnimationUpdateEvent)) return;
    if (event->actorCount > 0 && !event->actors) return;
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) return;
    const auto now = NowMs();
    // PPA can publish the tail of its previous update cycle after a load or
    // framework cleanup. Do not let that stale frame reclaim position.
    if (!event->ending && now < sceneController.State().ppa.ignoreUntilMs.load()) return;

    const auto receiver = event->receiver.get();
    const bool playerIsReceiver = receiver && receiver.get() == player;
    bool playerIsPartner = false;
    bool receiverHasPartner = false;
    for (std::uint32_t i = 0; i < event->actorCount; ++i) {
        if (playerIsReceiver && event->actors[i].actor) receiverHasPartner = true;
        const auto partner = event->actors[i].actor.get();
        if (partner && partner.get() == player) {
            playerIsPartner = true;
            break;
        }
    }
    const bool playerSelfInteraction = playerIsReceiver && event->selfInteraction;
    // A top actor can also receive an empty per-receiver update. Ignore that
    // record so it cannot overwrite the meaningful partner update as bottom.
    if (!playerIsPartner && !receiverHasPartner && !playerSelfInteraction) return;

    const int observedRole = playerIsPartner || playerSelfInteraction ? 2 : 1;
    bool changed = false;
    if (event->ending) {
        // PPA sends cleanup per receiver. A bottom-side cleanup must not clear
        // a still-active penetrating role (and vice versa) in multi-actor scenes.
        if (sceneController.State().ppa.sceneRoleValid.load() && sceneController.State().ppa.sceneRole.load() != observedRole) return;
        sceneController.State().ppa.bottomCandidateSinceMs.store(0);
        sceneController.State().ppa.lastUpdateMs.store(now);
        changed = sceneController.State().ppa.sceneActive.exchange(false) || sceneController.State().ppa.sceneRoleValid.load();
        sceneController.State().ppa.sceneRole.store(0);
        sceneController.State().ppa.sceneRoleValid.store(false);
    } else {
        if (observedRole == 2) {
            // One PPA update pass can describe the player as both a receiver
            // and a penetrating partner. Penetrating wins, and suppresses the
            // companion receiver record so SPS cannot alternate every frame.
            sceneController.State().ppa.lastTopMs.store(now);
            sceneController.State().ppa.bottomCandidateSinceMs.store(0);
        } else {
            if (now - sceneController.State().ppa.lastTopMs.load() < 500) return;
            const auto candidateSince = sceneController.State().ppa.bottomCandidateSinceMs.load();
            if (candidateSince == 0) {
                sceneController.State().ppa.bottomCandidateSinceMs.store(now);
                return;
            }
            // Require a short run of receiver-only updates before switching to
            // SMP. This filters paired PPA records without delaying real scenes.
            if (now - candidateSince < 100) return;
        }

        sceneController.State().ppa.lastUpdateMs.store(now);
        const int previous = sceneController.State().ppa.sceneRole.exchange(observedRole);
        const bool wasValid = sceneController.State().ppa.sceneRoleValid.exchange(true);
        sceneController.State().ppa.sceneActive.store(true);
        changed = !wasValid || previous != observedRole;
        if (changed)
            Record(fmt::format("PPA role update: {}", SexLabRoleName(observedRole)));
    }
    // PPA can publish on every animation update. Only schedule work when the
    // effective role changes, avoiding a per-frame SKSE/Papyrus task flood.
    if (changed)
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] { Evaluate(); });
}

void RegisterPPAAPI() {
    const auto module = ::GetModuleHandleW(SPS::PPA::kPluginDLL);
    const auto getAPI = module ? reinterpret_cast<SPS::PPA::GetAPIFn>(
        ::GetProcAddress(module, SPS::PPA::kGetAPIFunctionNameV1)) : nullptr;
    const auto* api = getAPI ? getAPI() : nullptr;
    if (!api || api->version != SPS::PPA::kVersion || api->size < sizeof(SPS::PPA::InterfaceV1) ||
        !api->RegisterAnimationUpdateListener || !api->UnregisterAnimationUpdateListener) {
        sceneController.State().ppa.apiConnected.store(false);
        return;
    }
    ppaAPI = api;
    ppaListener = ppaAPI->RegisterAnimationUpdateListener(OnPPAUpdate, nullptr);
    sceneController.State().ppa.apiConnected.store(ppaListener != 0);
    if (ppaListener) Record("PPA V1 listener connected; live scene hand-off enabled");
}

const char* OStimRoleName(int role) {
    return SexLabRoleName(role);
}

bool DebugCaptureActive() {
    return debugCaptureUntilMs.load() > NowMs();
}

void AppendCaptureLine(std::string_view type, const std::string& message) {
    if (!DebugCaptureActive()) return;
    const auto elapsed = std::max<std::int64_t>(0, NowMs() - debugCaptureStartedMs.load());
    std::scoped_lock lock(debugCaptureLock);
    debugCaptureLines.push_back(fmt::format("[+{:.1f}s] {}: {}", elapsed / 1000.0, type, message));
}

void Record(std::string message, bool error) {
    if (error) logger::error("{}", message);
    else logger::info("{}", message);
    AppendCaptureLine(error ? "ERROR" : "EVENT", message);
    activityLog.Record(std::move(message), error);
}

void ClearArousalError() {
    activityLog.ClearErrorWithPrefixes({ "SPS-002:" });
}

void ConfigureControllers() {
    arousalController.Configure(
        [] { return PapyrusReadyForDispatch(); },
        [](std::string message, bool error) { Record(std::move(message), error); },
        [] { ClearArousalError(); },
        [] { Evaluate(); },
        [] { NotifyAPIArousalChanged(); });
    sceneController.Configure(
        [] { return PapyrusReadyForDispatch(); },
        [](std::string message, bool error) { Record(std::move(message), error); },
        [] { Evaluate(); },
        [] {
            return SPS::Controllers::OwnerSnapshot{
                playerContext.physics.known.load(),
                playerContext.physics.usingCBPC.load()
            };
        },
        [](bool previous, bool active, std::int64_t now) {
            if (!previous && active && SoftbodyLoaded())
                ScheduleExternalOwnerRepair(3000, "the player's SOFTBODY scene start");
            if (previous && !active && (!playerContext.physics.known.load() ||
                !playerContext.physics.usingCBPC.load())) {
                playerContext.recovery.softConfirmationDueMs.store(now + 250);
                ScheduleSoftPoseResetAfterScene(now);
            }
            if (previous != active && playerContext.physics.known.load() &&
                playerContext.physics.usingCBPC.load()) {
                CancelErectionAnimation();
                Settings copy;
                { std::scoped_lock lock(settingsLock); copy = settings; }
                if ((copy.useSexLabBend || PPAOwnsPosition() ||
                    ::GetModuleHandleW(L"AccuratePenetration.dll") != nullptr) &&
                    copy.positionControl) {
                    playerContext.position.appliedBend.store(-1);
                    playerContext.position.settleDueMs.store(now + copy.settleDelayMs);
                }
            }
        });
}

void ClearResolvedOwnerError() {
    activityLog.ClearErrorWithPrefixes({ "SPS-010:", "SPS-020:" });
}

void ClearResolvedRefreshError() {
    activityLog.ClearErrorWithPrefixes({ "SPS-017:", "SPS-018:", "SPS-019:" });
}

bool CoreReady(const Diagnostics& d, const Settings& copy) {
    const bool arousalReady = copy.mode != 0 || (d.oslModuleLoaded && d.oslPluginLoaded);
    return d.menuFrameworkLoaded && arousalReady && d.fsmpModuleLoaded && d.fsmpActorApiAvailable && d.fsmpBridgePresent && d.cbpcModuleLoaded &&
        d.playerBonesFound == 6 && d.compatibleXmlFiles > 0 && d.compatibleCbpcMaps > 0 &&
        d.compatibleCbpcParameters > 0 && !d.sosPhysicsManagerLoaded;
}

std::atomic<std::int64_t> shaftSampleStartMs{0};

// Diagnostic: after an SMP reset, log the rotation (degrees, XYZ, relative to the
// parent bone) of the six shaft bones once per poll for 15 s, to show whether the
// bones move after the reset. G1-G6 is what is on screen, physics included; `clip`
// is the animation's own pose. Logs from before 2026-12-21 show only the clip pose.
// `span` is the world distance from Gen01 to Gen06 (game units). The shaft joints
// have no linear freedom, so a changing span means the mesh or bone translation
// changed, while a steady span with changing angles is the shaft swinging.
void SampleShaftAfterReset() {
    const auto start = shaftSampleStartMs.load();
    if (start <= 0) return;
    const auto elapsed = NowMs() - start;
    if (elapsed > 15000) { shaftSampleStartMs.store(0); return; }
    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* root = player ? player->Get3D() : nullptr;
    if (!root) return;
    static constexpr const char* names[6] = {
        "NPC Genitals01 [Gen01]", "NPC Genitals02 [Gen02]", "NPC Genitals03 [Gen03]",
        "NPC Genitals04 [Gen04]", "NPC Genitals05 [Gen05]", "NPC Genitals06 [Gen06]" };
    std::string line = fmt::format("Shaft sample +{:.1f}s:", elapsed / 1000.0);
    RE::NiAVObject* first = nullptr;
    RE::NiAVObject* last = nullptr;
    for (int i = 0; i < 6; ++i) {
        auto* node = root->GetObjectByName(RE::BSFixedString(names[i]));
        if (!node) { line += fmt::format(" G{}=none", i + 1); continue; }
        if (i == 0) first = node;
        if (i == 5) last = node;
        float x = 0, y = 0, z = 0;
        // FSMP moves a bone by writing its world transform only (4.1.1
        // hdtSkyrimBone.cpp, writeTransform); `local` keeps what the animation
        // put there. So the visible bend is this bone's world rotation seen from
        // its parent, and `clip` is the pose underneath it.
        const auto shown = node->parent ?
            node->parent->world.rotate.Transpose() * node->world.rotate : node->local.rotate;
        shown.ToEulerAnglesXYZ(x, y, z);
        float cx = 0, cy = 0, cz = 0;
        node->local.rotate.ToEulerAnglesXYZ(cx, cy, cz);
        constexpr float deg = 57.2957795f;
        line += fmt::format(" G{}=({:.1f},{:.1f},{:.1f}) clip=({:.1f},{:.1f},{:.1f}) s={:.2f}", i + 1,
            x * deg, y * deg, z * deg, cx * deg, cy * deg, cz * deg, node->local.scale);
    }
    if (first && last) line += fmt::format(" span={:.2f}", first->world.translate.GetDistance(last->world.translate));
    Record(line);
}

void CaptureState(std::string_view reason) {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const auto* vm = SPS::Runtime::VM();
    const auto line = fmt::format(
        "{} | engine={} arousal={:.1f}/{} provider={} connected={} SexLab={} SexLabRole={} OStim={} OStimRole={} SMP={} CBPC={} bend={}/{} method={} animating={} guard={} suspended={} papyrus={} vmOverstressed={}",
        reason, playerContext.physics.known.load() ? (playerContext.physics.usingCBPC.load() ? "CBPC" : "SMP") : "unknown",
        arousalController.Value(), arousalController.Valid(), ArousalProviderName(), arousalController.Connected(), sceneController.State().sexLab.active.load(),
        SexLabRoleName(sceneController.State().sexLab.role.load()), sceneController.State().ostim.active.load(), OStimRoleName(sceneController.State().ostim.role.load()),
        playerContext.physics.smpConnected.load(), playerContext.physics.cbpcConnected.load(), playerContext.position.requestedBend.load(), playerContext.position.appliedBend.load(),
        playerContext.position.lastMethod.load(), playerContext.position.animating.load(), NowMs() < playerContext.position.guardUntilMs.load(),
        playerContext.position.automaticSuspended.load(), PapyrusStatusText(), vm && vm->overstressed);
    if (copy.verboseLogging || DebugCaptureActive()) logger::debug("{}", line);
    AppendCaptureLine("STATE", line);
}

std::vector<std::pair<std::string, std::string>> SuggestedFixes(const Diagnostics& d) {
    std::vector<std::pair<std::string, std::string>> fixes;
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!d.menuFrameworkLoaded)
        fixes.emplace_back("SPS-001", "Install or update SKSE Menu Framework 3, then fully restart Skyrim.");
    if (copy.mode == 0 && (!d.oslModuleLoaded || !d.oslPluginLoaded))
        fixes.emplace_back("SPS-002", "Install OSL Aroused, SLO Aroused NG, or classic SexLab Aroused and enable its plugin.");
    if (!d.fsmpModuleLoaded)
        fixes.emplace_back("SPS-003", "Install Faster HDT-SMP and its requirements.");
    else if (!d.fsmpActorApiAvailable)
        fixes.emplace_back("SPS-003", "Update Faster HDT-SMP to 4.0.1 or newer. FSMP 4.1.1 or newer is recommended.");
    else if (!d.fsmpBridgePresent)
        fixes.emplace_back("SPS-021", "The SPS FSMP bridge is missing. Reinstall SPS and let it replace the previous version.");
    if (!d.cbpcModuleLoaded)
        fixes.emplace_back("SPS-004", "Install or update CBPC, then fully restart Skyrim.");
    if (d.playerBonesFound != 6)
        fixes.emplace_back("SPS-005", fmt::format("Only {}/6 required physics bones were found. Rebuild or reinstall the compatible schlong addon.", d.playerBonesFound));
    if (d.compatibleXmlFiles == 0)
        fixes.emplace_back("SPS-006", "No compatible SMP setup was found. Reinstall the schlong's SMP files and check which mod wins conflicts.");
    if (d.compatibleCbpcMaps == 0)
        fixes.emplace_back("SPS-007", "SPS's CBPC bone file is missing or overwritten. Let SPS win this file conflict.");
    if (d.compatibleCbpcParameters == 0)
        fixes.emplace_back("SPS-008", "SPS's CBPC movement file is missing or overwritten. Reinstall SPS and let it win the conflict.");
    if (!PositionBackendAvailable())
        fixes.emplace_back("SPS-009", "No supported position backend was found. Install SOS AE-NG, legacy SOS, or The New Gentleman.");
    if (d.sexLabModuleLoaded && d.sexLabPluginLoaded && !d.sexLabRoleBridgePresent)
        fixes.emplace_back("SPS-013", "The SPS SexLab role bridge is missing. Reinstall SPS 1.9 so bottom/top scene switching can work.");
    if (d.ostimPluginLoaded && !d.ostimRoleBridgePresent)
        fixes.emplace_back("SPS-015", "OStim is installed but the optional SPS OStim bridge is missing. Reinstall SPS and select OStim support if you want SPS to follow OStim roles.");
    if (d.sosPhysicsManagerLoaded)
        fixes.emplace_back("SPS-016", "SOS Physics Manager is enabled and can fight SPS for control. Disable SOSPhysicsManager.esp while using SPS.");
    if (d.gpuSmpPhysicsLoaded)
        fixes.emplace_back("SPS-023", "GPU SMP Physics NG is loaded. It can take over the shaft mesh and ignore SPS's per-bone switching. In its menu, keep the schlong XML files with hdtSMP64.");
    if (SmpIgnoresShaftCommands())
        fixes.emplace_back("SPS-024", "Faster HDT-SMP does not react when SPS switches the player's shaft, so SMP may keep moving it while erect "
            "(floppy while hard). Save, quit to desktop and load again; if it returns, send the support report.");
    if (d.physicsEditorLoaded)
        fixes.emplace_back("SPS-014", "Physics Editor is loaded. It can stay installed, but disable its schlong controls if SPS changes unexpectedly.");
    if (playerContext.physics.failures.load() > 0)
        fixes.emplace_back("SPS-010", "A physics handoff failed. Check SchlongPhysicsSwapper.log and confirm both FSMP and CBPC load correctly.");
    if (PositionBackendAvailable() &&
        (playerContext.position.automaticSuspended.load() || (!playerContext.position.lastSucceeded.load() && playerContext.position.requestedBend.load() >= 0)))
        fixes.emplace_back("SPS-011", "The erect angle could not be applied. Use Repair current physics, then check for another mod controlling the angle.");
    if (fixes.empty())
        fixes.emplace_back("SPS-000", "Everything appears ready.");
    return fixes;
}

auto VM() { return SPS::Runtime::VM(); }

bool PapyrusReadyForDispatch() {
    return SPS::Runtime::PapyrusReady(papyrusDispatchAllowedAfterMs.load(), NowMs());
}

const char* PapyrusStatusText() {
    const auto* reason = SPS::Runtime::PapyrusWaitReason(papyrusDispatchAllowedAfterMs.load(), NowMs());
    return reason ? reason : "ready";
}

void InvalidatePapyrusQueries(int delayMs) {
    papyrusDispatchAllowedAfterMs.store(NowMs() + std::max(delayMs, 0));
    arousalController.Invalidate();
    sceneController.InvalidateQueries();
}

template <class... Args>
bool Call(const char* script, const char* function, Args... values) {
    return SPS::Runtime::DispatchStatic(
        script, function, papyrusDispatchAllowedAfterMs.load(), NowMs(),
        std::move(values)...);
}

bool CallSosAeBend(RE::Actor* actor, int bend) {
    // SOS AE 4.0.0 removed SOSAE_SKSE.SetSchlongBend. The angle now comes from
    // SosPoseAngle, which writes the base of the assembly directly and needs no
    // SOS native, so this is a pose write rather than a Papyrus dispatch.
    return SPS::Runtime::SosPose::Apply(actor, bend,
        SPS::Runtime::SosPose::ConfiguredDegrees());
}

// True when something can actually produce a chosen soft angle. The SOS native
// used to be the only source; the SPS pose angle replaces it and works with any
// skeleton that has the base bone, with or without SOS AE installed.
bool SoftAngleControlAvailable(int bendMethod) {
    return bendMethod != SPS::Runtime::kBendMethodEvents || SosAeNativeLoaded();
}

bool ConfirmCurrentPhysicsOwner(std::string_view reason) {
    if (!PapyrusReadyForDispatch()) return false;
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!copy.enabled || !playerContext.physics.known.load()) return false;
    const bool expectCBPC = playerContext.physics.usingCBPC.load();
    const bool queued = QueueOwnershipHandoff(
        expectCBPC, SPS::Controllers::OwnershipPurpose::restore);
    if (!queued) {
        logger::warn("Could not queue {} restoration after {}",
            expectCBPC ? "CBPC" : "SMP", reason);
    }
    return queued;
}

void Load() {
    const auto result = SPS::Core::LoadSettings(kIni, kLegacyIni);
    {
        std::scoped_lock lock(settingsLock);
        settings = result.settings;
        settingsLoaded = true;
    }
    SPS::Runtime::ConfigureBasicNpcCommands(result.settings.enabled && result.settings.basicNpcEnabled &&
        result.settings.basicNpcProviderSosDisabled);
    // Managed commands are permission-gated the same way. Without this, a saved
    // ManagedNPCEnabled=true stayed inactive until the checkbox was toggled.
    SPS::Runtime::ConfigureManagedNpcCommands(result.settings.enabled && result.settings.managedNpcEnabled);
    spdlog::set_level(settings.verboseLogging ? spdlog::level::debug : spdlog::level::info);
    if (result.shouldWriteCurrent) {
        // Onboarding or migration writes the current file and consumes the
        // one-shot import marker so the next launch reads the current file.
        Save(result.dropLegacyMarker);
    }
    if (result.migratedLegacy) {
        Record("Existing UBE Physics Switch settings migrated to Schlong Physics Swapper");
    }
}

void Save(bool clearLegacyMarker) {
    Settings copy;
    {
        std::scoped_lock lock(settingsLock);
        copy = settings;
    }
    const bool saved = SPS::Core::SaveSettings(kIni, copy, clearLegacyMarker);
    settingsSaveFailed.store(!saved);
    if (!saved) logger::error("Failed to save SPS settings to {}", kIni);
}

void QueryArousal(bool force = false) {
    arousalController.Query(force);
}

void RequestPlayerOslArousalWrite(float value) {
    if (!SPS::Core::ValidArousalReading(value) || !OslArousedLoaded()) return;
    requestedPlayerArousal.store(value);
    playerArousalWriteFromTimer.store(false);
    playerArousalWriteRequested.store(true);
}

void ServicePlayerOslArousalWrite() {
    if (!playerArousalWriteRequested.load()) return;
    if (playerArousalWriteFromTimer.load()) {
        // A reset that could not be sent at once must not land in a scene or after
        // the option was turned off.
        Settings copy;
        { std::scoped_lock lock(settingsLock); copy = settings; }
        if (!copy.enabled || !copy.realisticTiming || copy.mode != 0 || AnySceneHasPriority(copy) ||
            ActiveAPIRequest().has_value()) {
            playerArousalWriteFromTimer.store(false);
            playerArousalWriteRequested.store(false);
            return;
        }
    }
    // The bridge drops a reply that comes after its 10 s limit or after the
    // player's body was replaced. Without this no later write was ever sent.
    if (playerArousalWriteInFlight.load() && NowMs() - playerArousalWriteSentMs.load() < 12000) return;
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) return;
    const float requested = requestedPlayerArousal.load();
    if (SPS::Runtime::QueueActorArousalWrite(playerArousalWriteOwner.Lease(), player, requested,
            papyrusDispatchAllowedAfterMs.load(), [requested](auto, auto result) {
                playerArousalWriteInFlight.store(false);
                if (!result) {
                    if (std::abs(requestedPlayerArousal.load() - requested) < 0.01F)
                        playerArousalWriteRequested.store(false);
                    Record("OSL Aroused did not accept the requested player arousal value", true);
                    return;
                }
                arousalController.AcceptExternalReading(*result);
                if (std::abs(requestedPlayerArousal.load() - requested) < 0.01F)
                    playerArousalWriteRequested.store(false);
                Record(fmt::format("OSL player arousal set to {:.1f}", *result));
            })) {
        playerArousalWriteSentMs.store(NowMs());
        playerArousalWriteInFlight.store(true);
    }
}

void QuerySexLab() {
    sceneController.QuerySexLab();
}

bool RandomErectionActive() {
    const auto until = playerContext.spontaneous.randomUntilMs.load();
    return until > 0 && NowMs() < until;
}

float GameTimeScale() {
    const auto* calendar = RE::Calendar::GetSingleton();
    return calendar && calendar->timeScale ? calendar->GetTimescale() : 0.0F;
}

// A new length each time, evenly spread over the range.
std::int64_t PickRealisticMs(SPS::Controllers::RealisticTiming::Range range) {
    using namespace SPS::Controllers::RealisticTiming;
    const float scale = GameTimeScale();
    std::uniform_int_distribution<std::int64_t> length(RealMs(range.shortest, scale), RealMs(range.longest, scale));
    std::scoped_lock lock(randomLock);
    return length(randomEngine);
}

void StartRefractoryPeriod(const Settings& copy, std::int64_t now = 0) {
    if (!copy.spontaneousRefractory) {
        playerContext.spontaneous.refractoryUntilMs.store(0);
        return;
    }
    if (now == 0) now = NowMs();
    playerContext.spontaneous.refractoryUntilMs.store(now + (copy.realisticTiming ?
        SPS::Controllers::RealisticTiming::RealMs(SPS::Controllers::RealisticTiming::kRest, GameTimeScale()) :
        static_cast<std::int64_t>(std::clamp(copy.refractoryMinutes, 1, 60)) * 60000));
}

bool RandomErectionActivityBlocked() {
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player || player->IsDead(false) || player->IsInCombat() ||
        player->IsInKillMove() || player->IsOnMount() || player->IsSwimming())
        return true;

    auto* ui = RE::UI::GetSingleton();
    return ui && (ui->GameIsPaused() ||
        ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) ||
        ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME));
}

void ScheduleNextRandomErection(const Settings& copy, std::int64_t now = 0) {
    if (!copy.randomErections || copy.mode != 0) {
        playerContext.spontaneous.randomNextMs.store(0);
        return;
    }
    const int minimum = std::clamp(copy.randomErectionMinMinutes, 1, 240);
    const int maximum = std::clamp(std::max(minimum, copy.randomErectionMaxMinutes), minimum, 240);
    std::uniform_int_distribution<int> delayMinutes(minimum, maximum);
    int chosenMinutes;
    {
        std::scoped_lock lock(randomLock);
        chosenMinutes = delayMinutes(randomEngine);
    }
    if (now == 0) now = NowMs();
    const auto chosenTime = now + static_cast<std::int64_t>(chosenMinutes) * 60000;
    playerContext.spontaneous.randomNextMs.store(std::max(chosenTime, playerContext.spontaneous.refractoryUntilMs.load()));
    logger::info("Next random erection check scheduled in {} minutes", chosenMinutes);
}

void UpdateRandomErection(const Settings& copy) {
    const auto now = NowMs();
    const bool spontaneousEnabled = copy.randomErections || copy.morningErections;
    const bool blocked = !spontaneousEnabled || copy.mode != 0 ||
        AnySceneHasPriority(copy) || ActiveAPIRequest().has_value();
    if (blocked) {
        const bool wasActive = playerContext.spontaneous.randomUntilMs.exchange(0) > now;
        if (wasActive) {
            StartRefractoryPeriod(copy, now);
            Record("Spontaneous erection stopped because another SPS control took priority");
        }
        if (!copy.randomErections) playerContext.spontaneous.randomNextMs.store(0);
        playerContext.spontaneous.morningActive.store(false);
        playerContext.spontaneous.randomManualTest.store(false);
        return;
    }

    if ((copy.randomErectionSafeMoments || playerContext.spontaneous.morningActive.load()) &&
        !playerContext.spontaneous.randomManualTest.load() &&
        RandomErectionActivityBlocked()) {
        const bool wasActive = playerContext.spontaneous.randomUntilMs.exchange(0) > now;
        if (wasActive) StartRefractoryPeriod(copy, now);
        playerContext.spontaneous.morningActive.store(false);
        const auto retryAt = now + 60000;
        const auto next = playerContext.spontaneous.randomNextMs.load();
        if (copy.randomErections && (next == 0 || next < retryAt))
            playerContext.spontaneous.randomNextMs.store(retryAt);
        if (wasActive)
            Record("Spontaneous erection ended because gameplay was interrupted");
        return;
    }

    // Keep CBPC in control until the downward movement has completed. Without
    // this hold, the normal arousal decision immediately hands the bones back
    // to SMP and the random erection visibly snaps down.
    if (playerContext.position.relaxing.load()) return;

    const auto until = playerContext.spontaneous.randomUntilMs.load();
    if (until > 0) {
        if (now < until) return;
        playerContext.spontaneous.randomUntilMs.store(0);
        playerContext.spontaneous.randomManualTest.store(false);
        playerContext.spontaneous.morningActive.store(false);
        StartRefractoryPeriod(copy, now);
        if (copy.randomErections) ScheduleNextRandomErection(copy, now);
        if (copy.gradualErection && copy.positionControl && playerContext.physics.known.load() &&
            playerContext.physics.usingCBPC.load() && !AnySceneHasPriority(copy) && !PPAOwnsPosition()) {
            StartGradualRelaxation(copy);
        } else {
            Record("Spontaneous erection finished; normal arousal control resumed");
        }
        return;
    }

    const auto morningDue = playerContext.spontaneous.morningDueMs.load();
    if (copy.morningErections && morningDue > 0 && now >= morningDue &&
        now >= playerContext.spontaneous.refractoryUntilMs.load()) {
        playerContext.spontaneous.morningDueMs.store(0);
        if (playerContext.physics.known.load() && !playerContext.physics.usingCBPC.load()) {
            playerContext.spontaneous.morningActive.store(true);
            const auto lengthMs = copy.realisticTiming ? PickRealisticMs(SPS::Controllers::RealisticTiming::kMorning) :
                static_cast<std::int64_t>(copy.morningErectionDurationSeconds) * 1000;
            playerContext.spontaneous.randomLengthMs.store(lengthMs);
            playerContext.spontaneous.randomUntilMs.store(now + lengthMs);
            Record("A morning erection started after resting");
            return;
        }
    }

    const auto next = playerContext.spontaneous.randomNextMs.load();
    if (!copy.randomErections) return;
    if (next == 0) {
        ScheduleNextRandomErection(copy, now);
        return;
    }
    if (now < next || now < playerContext.spontaneous.refractoryUntilMs.load()) return;

    // Do not waste a random event while the player is already erect. Pick a
    // fresh interval and wait for a future soft state instead.
    if (!playerContext.physics.known.load() || playerContext.physics.usingCBPC.load()) {
        ScheduleNextRandomErection(copy, now);
        return;
    }

    playerContext.spontaneous.randomNextMs.store(0);
    playerContext.spontaneous.randomManualTest.store(false);
    const auto lengthMs = copy.realisticTiming ? PickRealisticMs(SPS::Controllers::RealisticTiming::kErection) :
        static_cast<std::int64_t>(std::clamp(copy.randomErectionDurationSeconds, 5, 600)) * 1000;
    playerContext.spontaneous.randomLengthMs.store(lengthMs);
    playerContext.spontaneous.randomUntilMs.store(now + lengthMs);
    Record("A random erection started");
}

// Realistic timing: arousal at 100 starts the erection's timer, and arousal goes
// back to 0 when it runs out. Going soft earlier (arousal dropped) or a scene
// ends the timer without touching arousal.
void UpdateErectionTimer(const Settings& copy) {
    using Timer = SPS::Controllers::ErectionTimer;
    namespace Timing = SPS::Controllers::RealisticTiming;
    Timer::Inputs in;
    in.now = NowMs();
    in.enabled = copy.realisticTiming;
    in.blocked = copy.mode != 0 || AnySceneHasPriority(copy) || ActiveAPIRequest().has_value();
    in.arousal = arousalController.Reading();
    in.risePoint = SPS::Core::ErectionPoint(copy);
    in.softPoint = in.risePoint - copy.hysteresis;
    const auto lengthMs = in.enabled && erectionTimer.Read().untilMs == 0 ? PickRealisticMs(Timing::kErection) : 0;
    switch (erectionTimer.Update(in, lengthMs, Timing::RealMs(Timing::kRest, GameTimeScale()))) {
    case Timer::Event::started:
        Record(fmt::format("Arousal reached its maximum; this erection lasts {:.0f} seconds", lengthMs / 1000.0));
        break;
    case Timer::Event::finished:
        // A random erection must not carry on past the end of this one.
        playerContext.spontaneous.randomUntilMs.store(0);
        playerContext.spontaneous.morningActive.store(false);
        StartRefractoryPeriod(copy, in.now);
        if (OslArousalWritesReady()) {
            RequestPlayerOslArousalWrite(0.0F);
            playerArousalWriteFromTimer.store(true);
            ServicePlayerOslArousalWrite();
            Record("The erection ran its full time; arousal goes back to 0");
        } else {
            Record("The erection ran its full time; going soft (SPS cannot change this arousal mod's value)");
        }
        break;
    case Timer::Event::cancelled:
        logger::info("Erection timer stopped early");
        break;
    case Timer::Event::none:
        break;
    }
}

int DesiredBend(const Settings& copy) {
    if (copy.useSexLabBend && AnySceneHasPriority(copy)) return copy.sexLabBend;
    if (!copy.arousalBasedErection || copy.mode != 0 || !arousalController.Valid() ||
        AnySceneHasPriority(copy) || RandomErectionActive())
        return copy.erectBend;

    const float start = std::clamp(copy.erectionStartArousal, 0.0F, 99.0F);
    const float fullyErect = std::max(start + 1.0F, copy.threshold);
    const float progress = std::clamp((arousalController.Value() - start) / (fullyErect - start), 0.0F, 1.0F);
    const int softBend = copy.flaccidAngleControl && SoftAngleControlAvailable(copy.bendMethod) ? copy.flaccidBend : 0;
    return std::clamp(static_cast<int>(std::lround(
        softBend + (copy.erectBend - softBend) * progress)), 0, 20);
}

// Rise/Fall time is for the whole soft-to-erect range, so a small arousal
// change takes a matching share of it.
int ArousalTravelMs(const Settings& copy, int from, int to) {
    const int soft = copy.flaccidAngleControl && SoftAngleControlAvailable(copy.bendMethod) ? copy.flaccidBend : 0;
    const int range = std::max(1, std::abs(copy.erectBend - soft));
    const int full = to >= from ? copy.erectionDurationMs : copy.softeningDurationMs;
    return std::min(full, full * std::abs(to - from) / range);
}

const char* BendMethodName(int method) {
    switch (method) {
    case 0: return "SOS AE native";
    case 1: return "SOS animation event";
    case 2: return "Compatibility (event + native)";
    default: return "Not applied";
    }
}

void ResetPositionRecovery() {
    positionController.ResetAutomaticRecovery();
    ClearResolvedPositionError();
}

bool AutomaticBendAllowed(const Settings& copy) {
    const auto result = positionController.CheckAutomatic(NowMs(), copy.bounceGuard);
    if (result.pauseStarted) {
        Record("Bounce guard paused automatic position repairs for 5 seconds");
    }
    return result.allowed;
}

int AnimationEventBend(int bend, bool tngBackend) {
    return SPS::Runtime::AnimationEventBend(bend, tngBackend);
}

bool SendPositionEvent(RE::Actor* actor, const RE::BSFixedString& eventName, bool tngBackend) {
    return SPS::Runtime::SendPositionEvent(
        actor, eventName, tngBackend,
        papyrusDispatchAllowedAfterMs.load(), NowMs());
}

bool ApplyBend(RE::Actor* actor, int bend, bool flaccid = false, bool animate = false, bool automatic = false) {
    bend = std::clamp(bend, 0, 20);
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    playerContext.position.requestedBend.store(bend);
    if (!copy.positionControl) {
        return true;
    }
    if (automatic && !AutomaticBendAllowed(copy)) {
        return false;
    }

    const auto dispatch = SPS::Runtime::ApplyPosition(
        actor, bend, flaccid, animate, copy.bendMethod, copy.animatePosition,
        papyrusDispatchAllowedAfterMs.load(), NowMs());
    if (dispatch.method < 0) {
        return true;
    }
    if (dispatch.nativeAccepted) {
        playerContext.physics.sosConnected.store(true);
    }
    // A pose write succeeds or fails immediately, so it needs no retry ledger.
    // Only dispatched (event) angles are tracked; a failed pose falls through to
    // the graph inside the adapter and is reported on that path instead.
    if (dispatch.method == 0) {
        playerContext.position.appliedBend.store(bend);
        playerContext.position.lastMethod.store(0);
        const auto clearedPoseError = ClearResolvedPositionError();
        if (clearedPoseError) {
            Record("SOS angle control recovered");
        }
        return dispatch.accepted;
    }
    const auto now = NowMs();
    const auto result = positionController.CompleteDispatch(
        bend, dispatch.method, dispatch.accepted, automatic,
        copy.maxBendFailures, now);
    if (dispatch.accepted) {
        // SOS bend updates can emit a NiNode update. Ignore that echo so it
        // cannot be mistaken for a rebuilt skeleton and start a repair loop.
        playerContext.recovery.ignoreNodeEventsUntilMs.store(now + 2000);
        const bool clearedError = ClearResolvedPositionError();
        if (result.recovered || clearedError)
            Record("SOS angle control recovered");
    } else if (result.pauseStarted) {
        Record("SPS-011: SOS is not ready for the angle yet; automatic retry paused for 5 seconds", true);
    }
    return dispatch.accepted;
}

void CancelErectionAnimation() {
    positionController.CancelAnimation();
}

void StartBendAnimation(int startBend, int targetBend, int durationMs, bool relaxing) {
    startBend = std::clamp(startBend, 0, 20);
    targetBend = std::clamp(targetBend, 0, 20);
    // Matches the Rise/Fall time sliders and the INI clamp (0.5-30 s). The old
    // 15 s cap silently ignored the upper half of both sliders.
    durationMs = std::clamp(durationMs, 500, 30000);
    const auto generation = positionController.BeginAnimation(targetBend, relaxing, NowMs());
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    // Any backend whose behaviour graph binds SOSBend0-9 can drive the gradual
    // ramp through events, and the graph is also what CBPC follows. Only the
    // opt-in pose mode writes a bone directly; it is excluded here because the
    // animation graph and CBPC both rewrite GenBase/Gen01 every frame, so a
    // direct write from the ramp thread is overwritten before it is drawn.
    const bool tngBackend = TngLoaded();
    const bool poseBackend = copy.bendMethod == SPS::Runtime::kBendMethodPose;
    const bool useGraphEvents = !poseBackend &&
        (tngBackend || LegacySosLoaded() || SosAeNativeLoaded());
    const bool nativeBackend = poseBackend || (!useGraphEvents && SosAeNativeLoaded());
    if (!nativeBackend && !useGraphEvents) {
        positionController.FailAnimationStart();
        return;
    }

    // A descent has to walk 20 -> 1 while CBPC still owns the bones, and only
    // hand over to SMP once the lowest step has been sent. Ownership is
    // therefore pinned for the duration and released by the completion path
    // below. Releasing first would let FSMP settle the assembly into its own
    // resting pose before the angle had a chance to lower.
    if (relaxing) {
        playerContext.position.relaxing.store(true);
    }

    const bool softAngleSupported = SoftAngleControlAvailable(copy.bendMethod);
    erectionAnimationThread = std::jthread([generation, startBend, targetBend, durationMs, useGraphEvents, tngBackend, relaxing, softAngleSupported](std::stop_token token) {
        auto lastLoopMs = NowMs();
        while (!token.stop_requested() && playerContext.position.animating.load() &&
            generation == playerContext.position.animationGeneration.load()) {
            if (SPS::Runtime::ExecutionPaused()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            // A handoff (an outfit change during the ramp) holds the angle. Hold
            // the ramp's clock with it, or the next step jumps ahead.
            const auto loopMs = NowMs();
            const auto sinceLastLoop = std::max<std::int64_t>(0, loopMs - lastLoopMs);
            lastLoopMs = loopMs;
            if (ownershipController.Read().pending) {
                playerContext.position.animationStartMs.fetch_add(sinceLastLoop);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            const auto elapsed = std::max<std::int64_t>(0, NowMs() - playerContext.position.animationStartMs.load());
            const float t = std::clamp(static_cast<float>(elapsed) / static_cast<float>(durationMs), 0.0F, 1.0F);
            // Graph backends walk the visible stages in even steps, so the
            // configured time is the exact travel time from the first stage to
            // the last. The eased 0-20 curve spent its first and last sixth on
            // the end stages and finished the visible climb at about 84%.
            const float eased = t * t * (3.0F - 2.0F * t);
            const int bend = useGraphEvents
                ? SPS::Core::PoseTargets::StepRampBend(startBend, targetBend, t, tngBackend)
                : std::clamp(static_cast<int>(std::lround(
                    startBend + (targetBend - startBend) * eased)), 0, 20);
            // The queue key is the event that will be sent, shifted off the -1
            // sentinel. SOSBend-9 is index -9, so its key is 1. Bend 0 and bend
            // 1 share that event and must not be dispatched twice.
            const int queueKey = useGraphEvents
                ? AnimationEventBend(bend, tngBackend) + 10
                : bend;
            const int previousQueueKey = playerContext.position.animationLastQueuedBend.exchange(queueKey);
            // t >= 1.0F forces the final step out even when it maps to a stage
            // that was already sent. That is what guarantees the target value
            // lands and the handoff sees a completed ramp; dedupe alone can
            // leave the last decimal of the curve unsent.
            if (queueKey != previousQueueKey || t >= 1.0F) {
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    tasks->AddTask([generation, bend, targetBend, useGraphEvents, tngBackend, relaxing, softAngleSupported] {
                        if (!playerContext.position.animating.load() || generation != playerContext.position.animationGeneration.load()) return;
                        if (SPS::Runtime::ExecutionPaused() || ownershipController.Read().pending) {
                            playerContext.position.animationLastQueuedBend.store(-1);
                            return;
                        }
                        if (!playerContext.physics.known.load() || !playerContext.physics.usingCBPC.load()) {
                            // A descent releases CBPC only once SOSBend-9 has been
                            // reached. A single tick that does not read as CBPC
                            // must not cancel a rise; that restart is the snap
                            // down and the second climb.
                            const bool atRelease = relaxing && SPS::Core::PoseTargets::IsCbpcReleaseIndex(
                                AnimationEventBend(bend, tngBackend));
                            if (atRelease) {
                                positionController.CompleteAnimation(targetBend);
                                Evaluate(true);
                            } else if (!relaxing) {
                                playerContext.position.animationLastQueuedBend.store(-1);
                            } else {
                                CancelErectionAnimation();
                            }
                            return;
                        }
                        auto* player = RE::PlayerCharacter::GetSingleton();
                        if (!player) {
                            CancelErectionAnimation();
                            return;
                        }
                        const bool ok = useGraphEvents
                            ? SendPositionEvent(static_cast<RE::Actor*>(player),
                                RE::BSFixedString(SPS::Runtime::SosBendEventName(bend, tngBackend)),
                                tngBackend)
                            : CallSosAeBend(static_cast<RE::Actor*>(player), bend);
                        if (!ok) {
                            // Some SOS AE builds stop accepting native bend values
                            // just above their visible flaccid limit. During
                            // relaxation that means the animation has already gone
                            // as low as this backend can display. Finish the owner
                            // handoff instead of cancelling and restarting the same
                            // 5 -> 0 animation every poll.
                            if (relaxing) {
                                // Release on the lowest pose. SOSFlaccid is a
                                // different clip and would play after the handoff
                                // point.
                                const bool bottomAccepted =
                                    SendPositionEvent(static_cast<RE::Actor*>(player),
                                        RE::BSFixedString(SPS::Core::PoseTargets::EventName(0, tngBackend)),
                                        tngBackend);
                                const auto completedAt = NowMs();
                                // Keep the transition marked as relaxing until
                                // SMP actually accepts ownership. Otherwise the
                                // ordinary CBPC repair pass can see CBPC still
                                // active for one Papyrus tick and replay the
                                // erect angle immediately before the soft
                                // handoff.
                                positionController.CompleteRelaxationFallback(
                                    targetBend, bottomAccepted, completedAt);
                                if (bottomAccepted) {
                                    playerContext.recovery.ignoreNodeEventsUntilMs.store(completedAt + 2000);
                                }
                                Record(bottomAccepted
                                    ? "Reached SOSBend-9; SMP handoff requested"
                                    : "SOS reached its lowest available angle; SMP handoff requested");
                                SetOwner(false, true);
                                return;
                            }
                            positionController.FailAnimationStep(NowMs() + 1500);
                            Record("Gradual erection is waiting for SOS; the normal angle was queued instead");
                            return;
                        }
                        if (!useGraphEvents) playerContext.physics.sosConnected.store(true);
                        const auto acceptedAt = NowMs();
                        positionController.AcceptAnimationStep(
                            bend, useGraphEvents ? 1 : 0, acceptedAt);
                        ClearResolvedPositionError();
                        playerContext.recovery.ignoreNodeEventsUntilMs.store(acceptedAt + 2000);
                        // Animation-event backends expose discrete visible SOS
                        // positions. Finish the handoff as soon as the event
                        // actually sent is the one the target resolves to,
                        // instead of holding CBPC for the remainder of the
                        // internal 0-20 easing curve - no reachable target may
                        // be left unable to complete, or the handoff back to SMP
                        // is never issued and the assembly stays floppy.
                        // SOSBend-9 is the bottom. A fall does not finish on an earlier
                        // event, and it does not continue into the SOSFlaccid clip.
                        const bool atCbpcRelease = useGraphEvents
                            ? SPS::Core::PoseTargets::IsCbpcReleaseIndex(
                                AnimationEventBend(bend, tngBackend))
                            : bend <= 1;
                        const bool reachedVisibleTarget = relaxing
                            ? atCbpcRelease
                            : (useGraphEvents
                                ? std::string_view(SPS::Runtime::SosBendEventName(bend, tngBackend)) ==
                                      std::string_view(SPS::Runtime::SosBendEventName(targetBend, tngBackend))
                                : bend == targetBend);
                        if (!reachedVisibleTarget) return;
                        // A retry that lands on an already-dispatched stage still
                        // has to report the bend it reached, but the completion
                        // path must run only once per ramp: repeating it rewrites
                        // appliedBend at this same height every tick and reissues
                        // the SMP handoff, which is the visible dip.
                        if (playerContext.position.animationCompleted.load()) return;
                        positionController.CompleteAnimation(targetBend);
                        // SOS AE can rebuild or finish its graph transition
                        // just after the gradual native updates complete.
                        // Replay the final value once through compatibility
                        // mode so the visible angle cannot remain at zero.
                        if (!relaxing && softAngleSupported)
                            playerContext.position.confirmationDueMs.store(NowMs() + 500);
                        ++playerContext.position.repairs;
                        Record(relaxing
                            ? "Erection lowered to SOSBend-9; SMP handoff requested"
                            : fmt::format("Gradual erection completed: {}/20", targetBend));
                        // SOSBend-9 was just sent while CBPC still owned the bones.
                        // Hand them to SMP now. Another descent from here would
                        // play a further clip under CBPC after the release point.
                        if (relaxing) {
                            SetOwner(false, true);
                        }
                    });
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    Record(relaxing
        ? fmt::format("Erection is lowering gradually: {} to {}/20 over {:.1f} seconds",
            startBend, targetBend, durationMs / 1000.0F)
        : fmt::format("Gradual erection started: {} to {}/20 over {:.1f} seconds",
            startBend, targetBend, durationMs / 1000.0F));
}

void StartGradualErection(int targetBend, int durationMs) {
    // appliedBend -1 and 0 both start on SOSBend-9, the lowest pose. They must
    // not start on SOSFlaccid: that clip snaps through the middle, falls, then
    // the rest of the rise climbs again.
    int current = playerContext.position.appliedBend.load();
    if (current < 0 && NowMs() < heldBendUntilMs.load()) current = heldBendBeforeReconnect.load();
    const int from = std::clamp(current < 0 ? 0 : current, 0, targetBend);
    StartBendAnimation(from, targetBend, durationMs, false);
}

void StartGradualRelaxation(const Settings& copy) {
    int appliedNow = playerContext.position.appliedBend.load();
    if (appliedNow < 0 && NowMs() < heldBendUntilMs.load()) appliedNow = heldBendBeforeReconnect.load();
    const int startBend = appliedNow >= 0 ? appliedNow : copy.erectBend;
    int targetBend = copy.flaccidAngleControl && SoftAngleControlAvailable(copy.bendMethod) ? copy.flaccidBend : 0;
    // SOSBend-9 is the lowest angle. CBPC is released there, so a higher
    // configured soft bend cannot end the fall early.
    if (SPS::Core::PoseTargets::EventIndex(targetBend, TngLoaded()) > -9)
        targetBend = 0;
    if (playerContext.position.animating.load() && playerContext.position.relaxing.load() &&
        playerContext.position.animationTargetBend.load() == targetBend) return;
    // From this point onward the requested state is soft. Any delayed erect
    // confirmation, retry or replacement-mesh replay belongs to the previous
    // state and must not be allowed to race the CBPC -> SMP handoff.
    playerContext.position.settleDueMs.store(0);
    playerContext.position.confirmationDueMs.store(0);
    playerContext.position.retryDueMs.store(0);
    playerContext.recovery.erectMeshReplayDueMs.store(0);
    StartBendAnimation(startBend, targetBend, copy.softeningDurationMs, true);
}

void ApplyRequestedBend(bool force = false, bool animate = false, bool automatic = false) {
    if (!playerContext.physics.known.load() || !playerContext.physics.usingCBPC.load()) return;
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!copy.positionControl) return;
    // PPA directly rotates the same genital chain during an active scene.
    // Let it own position then restore the user's SOS angle after the scene.
    if (PPAOwnsPosition()) return;
    const auto now = NowMs();
    const int desired = DesiredBend(copy);
    playerContext.position.requestedBend.store(desired);
    if (playerContext.position.animating.load()) return;
    if (!force && playerContext.position.settleDueMs.load() > now) return;
    // There is no read-back API for the live SOS bend. Once the requested value
    // was accepted, repeatedly sending it is not verification; it only restarts
    // SOS/CBPC movement and produces visible bouncing.
    if (!force && playerContext.position.appliedBend.load() == desired) return;
    // Rise with arousal plus gradual erection: move towards the new angle
    // instead of jumping. An unknown current angle (-1, after a mesh rebuild or
    // a failed step) is restored directly.
    const int current = playerContext.position.appliedBend.load();
    if (copy.gradualErection && copy.arousalBasedErection && current >= 0 && current != desired &&
        !RandomErectionActive() && !AnySceneHasPriority(copy)) {
        StartBendAnimation(current, desired, ArousalTravelMs(copy, current, desired), false);
        return;
    }
    if (auto* player = RE::PlayerCharacter::GetSingleton()) {
        const int previous = playerContext.position.appliedBend.load();
        const bool ok = ApplyBend(static_cast<RE::Actor*>(player), desired, false, animate, automatic);
        if (playerContext.position.lastMethod.load() < 0) return;
        if (ok) {
            ++playerContext.position.repairs;
            if (previous != desired)
                Record(fmt::format("Erect vertical bend requested: {}/20", desired));
        } else if (!automatic) {
            Record("SPS-011: SOS bend API did not accept the position update", true);
        }
    }
}

bool ClearResolvedPositionError() {
    return activityLog.ClearErrorWithPrefixes({ "SPS-009:", "SPS-011:" });
}

void ApplyRequestedSoftBend(bool force = false, bool animate = false) {
    if (!playerContext.physics.known.load() || playerContext.physics.usingCBPC.load()) return;
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!copy.positionControl || PPAOwnsPosition()) return;

    // The soft pose: a supported FlaccidBend sends its own stage. Bend 0 is
    // sent with flaccid=true, which ApplyPosition (PositionBackendAdapter.cpp)
    // turns into SOSFlaccid on SOS once SMP owns the bones, and SOSBend-9 on
    // TNG. This is the clip sent right after a clean rest rebuild.
    const bool customSoftAngle = copy.flaccidAngleControl && SoftAngleControlAvailable(copy.bendMethod);
    const int desired = customSoftAngle ? copy.flaccidBend : 0;
    playerContext.position.requestedBend.store(desired);
    if (!force && playerContext.position.appliedBend.load() == desired) return;

    if (auto* player = RE::PlayerCharacter::GetSingleton()) {
        const int previous = playerContext.position.appliedBend.load();
        // Not while Soft Body Physics covers for a silent SMP: the clip slowly
        // raises the resting pose it would swing around. ProbeSkipPostBakeFlaccid=0
        // sends it again, as after a clean rebuild.
        const bool restingClip = !(copy.probeSkipPostBakeFlaccid && SoftBodyPhysicsCovers());
        const bool ok = ApplyBend(static_cast<RE::Actor*>(player), desired, restingClip, animate, false);
        if (playerContext.position.lastMethod.load() < 0) return;
        if (ok && customSoftAngle && previous != desired)
            Record(fmt::format("Soft vertical bend requested: {}/20", desired));
    }
}

bool ConfirmSoftState() {
    if (!playerContext.physics.known.load() || playerContext.physics.usingCBPC.load()) return true;
    if (!PapyrusReadyForDispatch()) return false;
    // A live PPA scene owns these transforms. Retry instead of consuming the
    // only confirmation, otherwise the shaft can stay erect with SMP enabled.
    if (PPAOwnsPosition()) {
        return false;
    }
    if (!QueueOwnershipHandoff(
        false, SPS::Controllers::OwnershipPurpose::confirmSoft)) {
        logger::warn("Soft-state confirmation could not be queued");
        return false;
    }
    return true;
}

bool ConfirmCBPCState() {
    if (!playerContext.physics.known.load() || !playerContext.physics.usingCBPC.load()) return true;
    if (!PapyrusReadyForDispatch()) return false;
    // Repeat both halves of the handoff on a later game tick. A successful
    // Papyrus dispatch only means the calls were queued; during a new game or
    // skeleton rebuild either physics engine can finish after the other one.
    // Reasserting SMP-off before CBPC-on makes the final owner deterministic.
    if (!QueueOwnershipHandoff(
        true, SPS::Controllers::OwnershipPurpose::confirmCBPC)) {
        logger::warn("Erect-state confirmation could not be queued");
        return false;
    }
    return true;
}

void RunLoadSMPReset() {
    if (ownershipController.Read().pending || PPAOwnsPosition()) {
        playerContext.recovery.loadSmpResetDueMs.store(NowMs() + 1000);
        return;
    }
    if (!PapyrusReadyForDispatch()) {
        playerContext.recovery.loadSmpResetDueMs.store(NowMs() + 1000);
        return;
    }
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) {
        Record("SPS-017: Delayed SMP reset skipped because the player was unavailable", true);
        return;
    }
    if (::GetModuleHandleW(L"hdtsmp64.dll") == nullptr) {
        Record("SPS-017: Delayed SMP reset skipped because Faster HDT-SMP was not loaded", true);
        return;
    }

    const bool cbpc = playerContext.physics.usingCBPC.load();
    // Let a running rise or fall finish first; the reset would restart it.
    if (cbpc && (playerContext.position.animating.load() || playerContext.position.relaxing.load())) {
        playerContext.recovery.loadSmpResetDueMs.store(NowMs() + 1000);
        return;
    }
    const int held = playerContext.position.appliedBend.load();
    if (!playerContext.physics.known.load() || !QueueOwnershipHandoff(
            cbpc, SPS::Controllers::OwnershipPurpose::resetLoad)) {
        playerContext.recovery.loadSmpResetDueMs.store(NowMs() + 1000);
        return;
    }
    if (cbpc && held >= 0) {
        // The completion forgets the angle; without this the shaft dropped to
        // the lowest stage and rose a second time after loading.
        heldBendBeforeReconnect.store(held);
        heldBendUntilMs.store(NowMs() + kHeldBendWindowMs);
    }
    Record("Player SMP reset and ownership restoration queued after loading");
}

void ScheduleLoadSMPReset() {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!copy.enabled || !copy.resetSMPAfterLoad || !FsmpActorApiAvailable()) {
        playerContext.recovery.loadSmpResetDueMs.store(0);
        return;
    }
    playerContext.recovery.loadSmpResetDueMs.store(NowMs() + copy.loadResetDelayMs);
    Record(fmt::format("Player SMP reset scheduled in {:.1f} seconds", copy.loadResetDelayMs / 1000.0F));
}

void ScheduleSoftAngleRefresh(int delayMs) {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!copy.enabled || !copy.positionControl || !SoftAngleControlAvailable(copy.bendMethod) ||
        !playerContext.physics.known.load() || playerContext.physics.usingCBPC.load() || PPAOwnsPosition()) {
        playerContext.recovery.softAngleRefreshDueMs.store(0);
        return;
    }
    playerContext.recovery.softAngleRefreshDueMs.store(NowMs() + std::clamp(delayMs, 0, 2000));
}

void ScheduleSoftPoseResetAfterScene(std::int64_t sceneEndedMs) {
    if (!playerContext.physics.known.load() || playerContext.physics.usingCBPC.load() ||
        !FsmpActorApiAvailable()) return;

    // PPA/Accurate Penetration and SOFTBODY can legitimately move or rebuild
    // the genital chain during a scene. If the player remains soft throughout,
    // there is no CBPC -> SMP handoff to trigger the normal pose rebuild. Queue
    // the same player-only FSMP reset after scene cleanup has settled so stale
    // stretched transforms cannot become the new floppy resting pose.
    const bool scenePhysicsCanMoveSoftPose =
        ::GetModuleHandleW(SPS::PPA::kPluginDLL) != nullptr || SoftbodyLoaded();
    if (!scenePhysicsCanMoveSoftPose) return;

    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!copy.enabled) return;
    const auto due = sceneEndedMs + std::max(copy.sceneEndDelayMs + 500, 2000);
    playerContext.recovery.softHandoffResetDueMs.store(due);
    playerContext.recovery.softHandoffResetUntilMs.store(due + 10000);
    Record("Post-scene soft SMP pose refresh queued");
}

void RunSoftAngleRefresh() {
    if (!playerContext.physics.known.load() || playerContext.physics.usingCBPC.load()) return;
    if (ownershipController.Read().pending || PPAOwnsPosition()) {
        playerContext.recovery.softAngleRefreshDueMs.store(NowMs() + 1000);
        return;
    }
    if (!PapyrusReadyForDispatch()) {
        playerContext.recovery.softAngleRefreshDueMs.store(NowMs() + 1000);
        return;
    }
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player || ::GetModuleHandleW(L"hdtsmp64.dll") == nullptr) return;

    if (!QueueOwnershipHandoff(false, SPS::Controllers::OwnershipPurpose::resetAngle)) {
        Record("SPS-018: Soft-angle refresh could not be queued", true);
        return;
    }
    Record("Soft angle changed; guarded player pose refresh queued");
}

// ---- Soft recovery coordinator ---------------------------------------------
// Decisions live in SPS::Controllers::SoftRecoveryCoordinator (tested); this
// file supplies the live inputs and runs the transaction it asks for.
SPS::Controllers::SoftRecoveryCoordinator softRecovery;

void RequestSoftRecovery(std::string_view reason, bool bake, bool force = false) {
    softRecovery.Request(reason, bake, force, NowMs());
    logger::debug("Soft recovery requested: {}{}", reason, bake ? " (rebuild)" : "");
}

void ClearSoftRecovery() { softRecovery.Clear(); }

// FSMP reports no dynamic shaft bone although SMP was asked to take it, and Soft
// Body Physics (SBP) is installed. SBP swings the shaft by itself whenever nothing
// else moves it, so SPS stops resetting SMP for a proof it does not get. It keeps
// checking, and goes back to normal at the first bone FSMP reports. This does not
// say why SMP is silent: FSMP may also be answering for another skeleton while it
// still moves this one, and then SBP stays out of the way by its own rule.
bool SoftBodyPhysicsCovers() { return softRecovery.SmpSilent() && SoftBodyPhysicsLoaded(); }
bool SmpIgnoresShaftCommands() { return softRecovery.SmpSilent(); }

// FSMP answers "not dynamic" for a bone no worn mesh uses. When an outfit takes
// the shaft mesh away, 0/6 is therefore the correct answer and not a failure.
bool NoShaftMeshWorn() {
    return SPS::Runtime::ReadShaftMesh(RE::PlayerCharacter::GetSingleton()) == SPS::Runtime::ShaftMesh::Absent;
}

void TrackSmpSamples(const SPS::Controllers::OwnershipCompletion& completion) {
    using Change = SPS::Controllers::SoftRecoveryCoordinator::SampleChange;
    using Purpose = SPS::Controllers::OwnershipPurpose;
    if (!completion.success) return;
    // Going erect, SMP should still have held the bones at its SMP-off step.
    // None means it did not hear the order to let go either.
    const bool leavingSmp = completion.targetCBPC && completion.purpose == Purpose::switchOwner &&
        completion.previousKnown && !completion.previousCBPC;
    if (completion.targetCBPC && !leavingSmp) return;
    const auto note = [&completion](int dynamicBones) {
        const auto change = softRecovery.OnSmpSample(dynamicBones, completion.boneCount);
        if (change == Change::none || !SoftBodyPhysicsLoaded()) return;
        if (change == Change::wentSilent) {
            const auto* camera = RE::PlayerCamera::GetSingleton();
            activityLog.ClearErrorWithPrefixes({ "SMP not proven", "Soft SMP rest rebuild not proven", "SPS-022:" });
            Record(fmt::format("SMP does not answer for the player's shaft (0/{} bones, three times; {} person view). Soft Body "
                "Physics swings it while nothing else moves it, so SPS stops resetting SMP and keeps checking",
                completion.boneCount, camera && camera->IsInFirstPerson() ? "first" : "third"));
        } else {
            Record("SMP answers for the player's shaft again; normal soft physics recovery is back");
            RequestSoftRecovery("SMP answering again", true);
        }
    };
    // A rebuild samples twice: at its SMP-off step and after the reset. For the
    // other handoffs the first number is not a question SMP should answer "yes".
    if (leavingSmp || completion.purpose == Purpose::bakeSoft) note(completion.dynamicBonesBefore);
    if (!leavingSmp) note(completion.dynamicBonesAfter);
}

// Why the player's scene is not over yet, or nullptr when it is. Matches the
// scene priority rules: a SexLab or OStim scene only counts while SPS manages
// that framework and its state is valid, and PPA must have let go.
const char* PlayerSceneBusyReason(const Settings& copy) {
    const auto& scenes = sceneController.State();
    if (copy.sexLabOverride && scenes.sexLab.valid.load() && scenes.sexLab.active.load()) return "a SexLab scene";
    if (copy.ostimOverride && scenes.ostim.active.load()) return "an OStim scene";
    if (scenes.ppa.sceneActive.load() && NowMs() - scenes.ppa.lastUpdateMs.load() < 3000) return "PPA";
    if (PPAOwnsPosition()) return "PPA";
    return nullptr;
}

// Clip the bake plays while the shaft is kinematic (bridge preparation 6):
// 0-18 = SOSBend(index - 9), -1 = none. Always a bend stage: SOSFlaccid shows a
// raised pose on kinematic bones (see ApplyPosition), so baking from it would
// bake a raised rest. An unconfigured SOS rest gets SOSBend-9 here and its
// SOSFlaccid resting clip after the bake, once SMP owns the bones.
int SoftRestClipIndex(const Settings& copy) {
    if (!copy.positionControl || copy.bendMethod == SPS::Runtime::kBendMethodPose) return -1;
    const bool custom = copy.flaccidAngleControl && SoftAngleControlAvailable(copy.bendMethod);
    return SPS::Core::PoseTargets::EventIndex(custom ? copy.flaccidBend : 0, TngLoaded()) + 9;
}
// The clip index the last bake was dispatched with (-1 = none).
std::atomic<int> lastBakeClipIndex{ -1 };

void RunSoftRecoveryCoordinator(const Settings& copy) {
    using Coordinator = SPS::Controllers::SoftRecoveryCoordinator;
    Coordinator::Inputs in;
    in.now = NowMs();
    in.sceneBusy = PlayerSceneBusyReason(copy);
    in.enabled = copy.enabled;
    in.ownerKnown = playerContext.physics.known.load();
    in.ownerCBPC = playerContext.physics.usingCBPC.load();
    in.handoffPending = ownershipController.Read().pending;
    in.animating = playerContext.position.animating.load();
    in.papyrusReady = PapyrusReadyForDispatch();
    in.skipRebuilds = SoftBodyPhysicsCovers();
    // The mesh is only looked up after a rebuild already found it missing. It can
    // also have been a body that was still loading, so its return is watched for
    // here and does not depend on an equip or node event.
    if (softRecovery.ShaftMissing() && in.enabled && in.ownerKnown && !in.ownerCBPC) {
        const auto mesh = SPS::Runtime::ReadShaftMesh(RE::PlayerCharacter::GetSingleton());
        if (mesh == SPS::Runtime::ShaftMesh::Present && softRecovery.OnShaftSeen())
            RequestSoftRecovery("the shaft mesh returning", true);
        else if (mesh == SPS::Runtime::ShaftMesh::Absent)
            in.skipRebuilds = true;
    }
    const auto plan = softRecovery.Evaluate(in);
    if (plan.logLongWait && plan.waitingFor)
        Record(fmt::format("SPS-019: Soft physics recovery has waited over a minute for {}; use Repair physics if the shaft looks wrong", plan.waitingFor), true);
    if (plan.action != Coordinator::Action::confirm && plan.action != Coordinator::Action::bake) return;

    bool doBake = plan.action == Coordinator::Action::bake;
    if (doBake && (!FsmpActorApiAvailable() || ::GetModuleHandleW(L"hdtsmp64.dll") == nullptr)) doBake = false;
    const bool queued = QueueOwnershipHandoff(false, doBake ? SPS::Controllers::OwnershipPurpose::bakeSoft :
        SPS::Controllers::OwnershipPurpose::confirmSoft);
    if (!queued) {
        if (softRecovery.OnDispatchFailed(playerContext.physics.known.load()))
            Record("SPS-019: Soft physics recovery could not be dispatched after several attempts", true);
        return;
    }
    const auto dispatchedAt = NowMs();
    playerContext.recovery.ignoreNodeEventsUntilMs.store(dispatchedAt + 4000);
    SPS::Runtime::HoldPositionPapyrusFallback(dispatchedAt + 6000);
    if (plan.reasons.find("the game load") != std::string::npos) {
        playerContext.recovery.lastLoadSmpResetMs.store(dispatchedAt);
        ++playerContext.recovery.loadSmpResets;
    }
    softRecovery.OnDispatched(plan, doBake);
    Record(fmt::format("Soft physics recovery: {} after {} ({} request{} merged)",
        doBake ? "clean rest rebuild" : "ownership check", plan.reasons, plan.merged, plan.merged == 1 ? "" : "s"));
}

void ReportSmpHandoffProof(const SPS::Controllers::OwnershipCompletion& completion)
{
    if (completion.targetCBPC || !completion.success) return;
    using SPS::Controllers::ClassifySmpHandoff;
    using SPS::Controllers::SmpHandoffProof;
    const auto proof = ClassifySmpHandoff(completion.dynamicBonesAfter, completion.boneCount);
    if (proof == SmpHandoffProof::certain) {
        Record(fmt::format(
            "SMP proof: {}/{} managed bones were dynamic after the handoff",
            completion.dynamicBonesAfter, completion.boneCount));
        return;
    }
    if (proof == SmpHandoffProof::notProven && SoftBodyPhysicsCovers()) {
        logger::info("SMP still does not answer for the player's shaft ({}/{})",
            completion.dynamicBonesAfter, completion.boneCount);
        return;
    }
    if (proof == SmpHandoffProof::notProven) {
        Record(fmt::format(
            "SMP not proven: {}/{} managed bones were dynamic after the handoff",
            completion.dynamicBonesAfter, completion.boneCount), true);
        return;
    }
    Record("SMP not proven: the handoff returned no bone sample", true);
}

// FSMP's actor calls (TogglePhysics, ResetPhysics) act on the first skeleton
// owned by the actor, and FSMP re-sorts its skeleton list every frame with the
// player's first- and third-person skeletons tied, so a call can land on the
// first-person skeleton, which never has physics, and silently do nothing
// (FSMP 4.1.1 dhdtPapyrusFunctions.cpp; ActorManager.cpp sort). The proof
// sample is the only evidence of where a call landed, so it now drives a
// bounded follow-up instead of only a log line.
// Ask for one more clean rest rebuild, at most twice per two minutes.
void RetrySoftBake(std::string_view reason) {
    if (softRecovery.AllowBakeRetry(NowMs()))
        RequestSoftRecovery(reason, true);
    else
        Record("SPS-022: The soft rest rebuild could not be proven after several attempts; "
            "if the shaft looks wrong, run smp reset in the console or use Repair physics." + GpuSmpHint(), true);
}

// An SMP handoff whose proof is short gets at most two plain re-checks
// (CBPC stop, SMP enable, proof sample: no reset, no pose) through the soft
// recovery coordinator. The count decays after two minutes.
void FollowUpSmpProof(const SPS::Controllers::OwnershipCompletion& completion) {
    using SPS::Controllers::ClassifySmpHandoff;
    using SPS::Controllers::SmpHandoffProof;
    using Purpose = SPS::Controllers::OwnershipPurpose;
    if (completion.targetCBPC || !completion.success || completion.purpose == Purpose::bakeSoft ||
        completion.purpose == Purpose::releaseCBPC || completion.purpose == Purpose::maintainCBPC) return;
    const bool certain =
        ClassifySmpHandoff(completion.dynamicBonesAfter, completion.boneCount) == SmpHandoffProof::certain;
    if (!certain && SoftBodyPhysicsCovers()) return;
    using FollowUp = SPS::Controllers::SoftRecoveryCoordinator::ProofFollowUp;
    const auto followUp = softRecovery.OnSmpProof(certain, NowMs());
    if (followUp == FollowUp::recheck) {
        RequestSoftRecovery("an SMP handoff that was not proven", false);
    } else if (followUp == FollowUp::giveUp) {
        Record("SPS-022: SMP could not be proven on the player's shaft after two re-checks; FSMP may be "
            "answering for the first-person skeleton. If the shaft looks wrong, run smp reset in the console." + GpuSmpHint(), true);
    }
}

// The ownership completion runs inside the Papyrus VM's own stack-return
// callback. A crash report (2.3.0, TNG, a few seconds after loading) shows the
// engine faulting when this path dispatched SPS_PositionBridge.SendPlayerAnimationEvent
// from inside that callback. Run the soft bend on the next game-thread task
// instead, after the VM has finished returning the stack. A 2.3.0.1 report
// showed the same fault from this task, so the deferral was not the cure; the
// angle now goes native first for TNG too (PositionBackendAdapter.cpp).
void QueueSoftBendAfterCompletion() {
    if (auto* tasks = SKSE::GetTaskInterface()) {
        tasks->AddTask([] { ApplyRequestedSoftBend(true, true); });
        return;
    }
    ApplyRequestedSoftBend(true, true);
}

void HandleOwnershipCompletion(const SPS::Controllers::OwnershipCompletion& completion) {
    if (!completion.matched) return;

    if (completion.superseded) {
        // A superseded bake may have stopped after its SMP-off step, so the next
        // bake may find the shaft kinematic.
        if (completion.purpose == SPS::Controllers::OwnershipPurpose::bakeSoft) softRecovery.NoteBakeAborted();
        logger::debug("Outdated physics transaction retired; current policy will select the next owner");
        return;
    }

    if (completion.purpose == SPS::Controllers::OwnershipPurpose::maintainCBPC) {
        // The selected owner is CBPC, so only CBPC is corroborated here. The
        // disabled direction cannot be proved: FSMP reports "kinematic or not
        // found" identically, so SMP is not marked ready on that basis.
        playerContext.physics.cbpcConnected.store(completion.success && completion.targetCBPC);
        playerContext.physics.smpConnected.store(false);
        ReportSmpDrift(completion);
        if (!completion.success)
            logger::warn("SMP-off safeguard did not complete; ownership is unknown and will be recovered");
        // A single SMP-off command cannot acknowledge CBPC attachment, clear
        // unrelated repair errors, or restart the selected owner's bend timers.
        return;
    }

    if (completion.purpose == SPS::Controllers::OwnershipPurpose::releaseCBPC) {
        // CBPC stop only. The cached owner is untouched (it is still being
        // decided); only the CBPC side is known to have been released.
        if (completion.success) {
            softRecovery.OnCbpcReleased();
            playerContext.physics.cbpcConnected.store(false);
            Record("CBPC released on the shaft after loading (CBPC forgets its stop flags on every load)");
        } else {
            logger::warn("CBPC release after loading did not complete; the first physics handoff follows");
        }
        return;
    }

    const auto now = NowMs();
    // The selected owner and its opposite are reported separately. Both were
    // previously set from one boolean, which made an SMP-off handoff report SMP
    // as ready and overstated engine health in support reports.
    if (completion.success) {
        playerContext.physics.cbpcConnected.store(completion.targetCBPC);
        playerContext.physics.smpConnected.store(!completion.targetCBPC);
    } else {
        playerContext.physics.smpConnected.store(false);
        playerContext.physics.cbpcConnected.store(false);
    }
    ReportSmpDrift(completion);
    if (!completion.success) {
        CancelErectionAnimation();
        if (completion.softTransition)
            playerContext.position.relaxing.store(true);
        switch (completion.purpose) {
        case SPS::Controllers::OwnershipPurpose::switchOwner:
            Record(fmt::format("SPS-010: Ordered physics handoff to {} did not complete; retry queued",
                completion.targetCBPC ? "CBPC" : "SMP"), true);
            break;
        case SPS::Controllers::OwnershipPurpose::confirmSoft:
            if (now < playerContext.recovery.softConfirmationUntilMs.load())
                playerContext.recovery.softConfirmationDueMs.store(now + 1000);
            logger::warn("Soft-state ownership confirmation did not complete; bounded retry queued");
            break;
        case SPS::Controllers::OwnershipPurpose::confirmCBPC:
            if (now < playerContext.recovery.cbpcConfirmationUntilMs.load())
                playerContext.recovery.cbpcConfirmationDueMs.store(now + 1000);
            logger::warn("Erect-state ownership confirmation did not complete; bounded retry queued");
            break;
        case SPS::Controllers::OwnershipPurpose::bakeSoft:
            // A failed bake may leave the shaft kinematic; ownership is marked
            // unknown and re-established. Ask for at most two more bakes.
            // The count decays after two minutes, so one failure much later
            // still gets its retries.
            softRecovery.NoteBakeAborted();
            if (softRecovery.AllowBakeRetry(now))
                RequestSoftRecovery("a rest rebuild that did not complete", true);
            else
                Record("SPS-019: Soft rest rebuild did not complete after several attempts; current ownership will be recovered", true);
            break;
        case SPS::Controllers::OwnershipPurpose::releaseCBPC:
        case SPS::Controllers::OwnershipPurpose::maintainCBPC:
            // Handled before this switch; listed so the switch stays complete.
            break;
        case SPS::Controllers::OwnershipPurpose::resetSoft:
            if (now < playerContext.recovery.softHandoffResetUntilMs.load())
                playerContext.recovery.softHandoffResetDueMs.store(now + 1000);
            Record("SPS-019: Soft pose transaction did not complete; current ownership will be recovered", true);
            break;
        case SPS::Controllers::OwnershipPurpose::resetLoad:
        case SPS::Controllers::OwnershipPurpose::resetAngle:
        case SPS::Controllers::OwnershipPurpose::resetMesh:
            Record("SPS-010: Physics preparation did not complete; current ownership will be recovered", true);
            break;
        case SPS::Controllers::OwnershipPurpose::restore:
            if (now < playerContext.recovery.externalOwnerRepairUntilMs.load())
                playerContext.recovery.externalOwnerRepairDueMs.store(now + 1000);
            logger::warn("Physics ownership restoration did not complete; bounded retry queued");
            break;
        }
        return;
    }

    ClearResolvedOwnerError();
    using Purpose = SPS::Controllers::OwnershipPurpose;
    // The sample SMP should have answered: before its switch-off when going erect,
    // after the handoff when going soft.
    const int smpSample = completion.targetCBPC ? completion.dynamicBonesBefore : completion.dynamicBonesAfter;
    const bool emptyWithoutMesh = completion.boneCount > 0 && smpSample == 0 && NoShaftMeshWorn();
    const bool noShaftMesh = emptyWithoutMesh && !completion.targetCBPC;
    if (emptyWithoutMesh) {
        // Nothing to prove, retry or report: SMP has no shaft to move.
        if (noShaftMesh) logger::info("No shaft mesh is worn; 0/{} dynamic bones is expected", completion.boneCount);
    } else {
        TrackSmpSamples(completion);
        ReportSmpHandoffProof(completion);
        FollowUpSmpProof(completion);
        if (!completion.targetCBPC && completion.dynamicBonesAfter > 0 && softRecovery.OnShaftSeen() &&
            completion.purpose != Purpose::bakeSoft && !completion.leftCBPC)  // a fall rebuilds anyway
            RequestSoftRecovery("the shaft mesh returning", true);
    }
    if (completion.purpose == Purpose::resetLoad || completion.purpose == Purpose::resetSoft ||
        completion.purpose == Purpose::resetAngle || completion.purpose == Purpose::resetMesh ||
        completion.purpose == Purpose::bakeSoft) {
        ClearResolvedRefreshError();
        playerContext.recovery.ignoreNodeEventsUntilMs.store(now + 2000);
        // A post-fall soft reset follows a resting pose that was already sent and
        // has had time to blend. Sending SOSFlaccid again would replay the clip
        // after the reset and move the bones the reset just settled, so that one
        // case keeps the recorded pose and does not resend it.
        const bool baked = completion.purpose == Purpose::bakeSoft && !completion.targetCBPC;
        const bool restingPoseAlreadyApplied = (completion.purpose == Purpose::resetSoft &&
            !completion.targetCBPC && playerContext.position.appliedBend.load() >= 0);
        // The bake already put its stage on the graph. That is the final soft
        // pose for a configured soft angle and for TNG; an unconfigured SOS rest
        // still needs its SOSFlaccid clip, sent now that SMP owns the bones.
        bool bakedPoseFinal = false;
        // A bake is clean only when the SMP-off step found the shaft dynamic
        // (so it reached the body skeleton and the shaft took the resting clip)
        // and every bone is dynamic after the rebuild. After an aborted bake the
        // shaft may already be kinematic, so only the after-sample is required.
        bool bakeClean = true;
        if (baked) {
            bakeClean = softRecovery.CheckBake(
                completion.dynamicBonesBefore, completion.dynamicBonesAfter, completion.boneCount);
        }
        if (baked && bakeClean) {
            softRecovery.OnBakeSucceeded();
            Settings copy;
            { std::scoped_lock lock(settingsLock); copy = settings; }
            const bool custom = copy.flaccidAngleControl && SoftAngleControlAvailable(copy.bendMethod);
            bakedPoseFinal = lastBakeClipIndex.load() >= 0 && (custom || TngLoaded());
            if (bakedPoseFinal) playerContext.position.appliedBend.store(custom ? copy.flaccidBend : 0);
        }
        if (!bakedPoseFinal && !restingPoseAlreadyApplied) playerContext.position.appliedBend.store(-1);
        if (!completion.targetCBPC) shaftSampleStartMs.store(now);
        if (completion.purpose == Purpose::resetLoad) {
            playerContext.recovery.lastLoadSmpResetMs.store(now);
            ++playerContext.recovery.loadSmpResets;
        }
        if (completion.purpose == Purpose::resetSoft)
            playerContext.recovery.softHandoffResetUntilMs.store(0);
        if (completion.targetCBPC) {
            Settings copy;
            { std::scoped_lock lock(settingsLock); copy = settings; }
            if (copy.positionControl) {
                playerContext.position.settleDueMs.store(now + copy.settleDelayMs);
                playerContext.position.confirmationDueMs.store(now + copy.settleDelayMs + 1500);
            }
        } else if (!restingPoseAlreadyApplied && !bakedPoseFinal) {
            bool skipFlaccid = false;
            if (baked && (bakeClean || noShaftMesh || SoftBodyPhysicsCovers())) {
                std::scoped_lock lock(settingsLock);
                skipFlaccid = settings.probeSkipPostBakeFlaccid;
            }
            if (skipFlaccid) logger::info("Probe: post-bake SOSFlaccid resting clip not sent");
            else QueueSoftBendAfterCompletion();
        }
        if (baked && noShaftMesh) {
            if (softRecovery.OnShaftMissing())
                Record("The current outfit has no shaft mesh, so SMP has nothing to move; SPS skips further resets until it is back");
            return;
        }
        if (baked && !bakeClean && SoftBodyPhysicsCovers()) {
            Record("Soft pose set; the shaft is left to Soft Body Physics while SMP does not answer");
            return;
        }
        if (baked && !bakeClean) {
            Record(fmt::format("Soft SMP rest rebuild not proven: the SMP-off step found {}/{} dynamic bones "
                "and {}/{} were dynamic after the rebuild; one more rebuild requested",
                std::max(completion.dynamicBonesBefore, 0), completion.boneCount,
                std::max(completion.dynamicBonesAfter, 0), completion.boneCount), true);
            RetrySoftBake("a rest rebuild that was not proven");
            return;
        }
        Record(baked ? fmt::format("Soft SMP rest rebuilt from the resting pose; SMP-off found {}/{} dynamic, SMP proof {}/{}",
                std::max(completion.dynamicBonesBefore, 0), completion.boneCount,
                std::max(completion.dynamicBonesAfter, 0), completion.boneCount)
            : restingPoseAlreadyApplied
            ? std::string("Player SMP reset executed; resting pose kept (not replayed)")
            : std::string("Player physics preparation and owner handoff executed; pose update requested"));
        return;
    }
    if (completion.purpose == SPS::Controllers::OwnershipPurpose::confirmSoft) {
        playerContext.recovery.softConfirmationUntilMs.store(0);
        QueueSoftBendAfterCompletion();
        Record("Soft ownership commands executed; live motion requires in-game verification");
        return;
    }
    if (completion.purpose == SPS::Controllers::OwnershipPurpose::confirmCBPC) {
        playerContext.recovery.cbpcConfirmationUntilMs.store(0);
        Record("CBPC ownership commands executed; live motion requires in-game verification");
        return;
    }
    if (completion.purpose == SPS::Controllers::OwnershipPurpose::restore) {
        playerContext.recovery.externalOwnerRepairUntilMs.store(0);
        if (playerContext.recovery.nodeCbpcReacquireDueMs.load() == 0)
            playerContext.recovery.nodeCbpcReacquireUntilMs.store(0);
        playerContext.recovery.lastOwnerRestorationMs.store(now);
        playerContext.recovery.ignoreNodeEventsUntilMs.store(now + 2000);
        ++ownerRestorations;
        Record(fmt::format("{} ownership restoration completed",
            completion.targetCBPC ? "CBPC" : "SMP"));
        return;
    }

    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const bool cbpc = completion.targetCBPC;
    const auto previousState = completion.previousKnown ?
        (completion.previousCBPC ? SPS::API::PhysicsState::CBPC : SPS::API::PhysicsState::SMP) :
        SPS::API::PhysicsState::Unknown;

    if (!cbpc || now >= playerContext.recovery.nodeCbpcReacquireUntilMs.load()) {
        playerContext.recovery.nodeCbpcReacquireDueMs.store(0);
        playerContext.recovery.nodeCbpcReacquireUntilMs.store(0);
    }
    if (cbpc) {
        playerContext.recovery.softHandoffResetDueMs.store(0);
        playerContext.recovery.softHandoffResetUntilMs.store(0);
        playerContext.recovery.softAngleRefreshDueMs.store(0);
    }
    playerContext.recovery.ignoreNodeEventsUntilMs.store(now + 4000);
    ResetPositionRecovery();
    playerContext.position.appliedBend.store(-1);
    // Not previousState: a fall that timed out or was superseded once leaves the
    // owner unknown, and its retry used to skip the rest rebuild.
    const bool realSoftHandoff = completion.leftCBPC;
    if (realSoftHandoff) {
        playerContext.recovery.softConfirmationDueMs.store(0);
        // The resting clip (SOSFlaccid) is sent when this handoff completes. Reset
        // SMP only after it has had time to blend, so the reset captures the
        // finished pose rather than a mid-blend one.
        playerContext.recovery.softHandoffResetDueMs.store(now + 2500);
        playerContext.recovery.softHandoffResetUntilMs.store(now + 12000);
    } else {
        playerContext.recovery.softConfirmationDueMs.store(cbpc ? 0 : now + 750);
    }
    playerContext.recovery.softConfirmationUntilMs.store(cbpc ? 0 : now + 15000);
    // The CBPC confirmation is its own ownership transaction. Queued at +750 ms
    // it was still pending when the 400 ms settle came due on the next tick,
    // so the gradual rise waited about 2 s for it with CBPC holding the old
    // pose. During a timed rise, confirm after the ramp instead.
    std::int64_t cbpcConfirmDelayMs = 750;
    if (cbpc && copy.positionControl && copy.gradualErection) {
        cbpcConfirmDelayMs = SPS::Core::PoseTargets::SwitchSettleMs(copy.settleDelayMs) +
            std::clamp(copy.erectionDurationMs, 500, 30000) + 750;
    }
    playerContext.recovery.cbpcConfirmationDueMs.store(cbpc ? now + cbpcConfirmDelayMs : 0);
    playerContext.recovery.cbpcConfirmationUntilMs.store(cbpc ? now + cbpcConfirmDelayMs + 15000 : 0);
    if (copy.positionControl) {
        if (cbpc) {
            // CBPC must own Gen01-Gen06 before the angle is written, otherwise
            // the bend is applied to nodes nothing is simulating yet and the
            // assembly falls back to its flaccid pose. The ordered handoff stops
            // SMP and calls StartPhysics per bone, but CBPC binds those bones on
            // its own update, which is after the Papyrus stack has returned.
            // Committing the owner is therefore not the same as CBPC being
            // attached, and the first angle write waits for that gap to close.
            const auto settleMs = SPS::Core::PoseTargets::SwitchSettleMs(copy.settleDelayMs);
            playerContext.position.requestedBend.store(DesiredBend(copy));
            const bool timedGradual = copy.gradualErection;
            // Always deferred through settleDueMs. Starting the ramp or the
            // first angle write here would bypass the attach wait above.
            playerContext.position.settleDueMs.store(now + settleMs);
            playerContext.position.confirmationDueMs.store(
                timedGradual ? 0 : now + settleMs + 1500);
        } else {
            playerContext.position.settleDueMs.store(0);
            playerContext.position.confirmationDueMs.store(0);
            if (!PPAOwnsPosition()) QueueSoftBendAfterCompletion();
        }
    }
    if (cbpc && previousState == SPS::API::PhysicsState::Unknown) {
        playerContext.recovery.loadSmpResetDueMs.store(0);
    }
    Record(fmt::format("Physics switched to {} ({}) after the ordered handoff completed",
        cbpc ? "CBPC" : "SMP", cbpc ? "erect" : "soft"));
    if (cbpc && previousState == SPS::API::PhysicsState::SMP && completion.dynamicBonesBefore == 0) {
        // SMP owned the shaft a moment ago, so its SMP-off sample should have
        // found dynamic bones. None means the call may have landed on FSMP's
        // first-person skeleton; the background SMP-off check repeats it.
        Record("SMP-off sample found 0 dynamic bones on an SMP to CBPC switch; the background check will repeat the SMP-off");
    }
    const auto currentState = cbpc ? SPS::API::PhysicsState::CBPC : SPS::API::PhysicsState::SMP;
    if (previousState != currentState) {
        // A real owner change is a genuine rise or fall, so the angle held
        // before an earlier reconnect must not seed it.
        heldBendUntilMs.store(0);
        NotifyAPIStateChanged(previousState, currentState);
    }
}

void FinishOwnershipHandoff(std::uint64_t generation, bool success) {
    HandleOwnershipCompletion(ownershipController.Complete(generation, success, NowMs()));
}

void ReportSmpDrift(const SPS::Controllers::OwnershipCompletion& completion)
{
    using Purpose = SPS::Controllers::OwnershipPurpose;
    if (!completion.smpDriftDetected) return;
    const bool backgroundProbe = completion.purpose == Purpose::maintainCBPC ||
        completion.purpose == Purpose::restore;
    Record(fmt::format(
        "SMP resumed ownership of {}/6 managed bones while {} was selected{}; the owner was reasserted",
        completion.dynamicBonesBefore,
        completion.targetCBPC ? "CBPC" : "SMP",
        backgroundProbe ? " during a background check" : ""), backgroundProbe);
}

bool QueueOwnershipHandoff(
    bool cbpc,
    SPS::Controllers::OwnershipPurpose purpose,
    bool softTransition) {
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) return false;

    // The CBPC release after a load does not wait for the version answer; see
    // ReleasePlayerCbpc.
    const bool releaseOnly = purpose == SPS::Controllers::OwnershipPurpose::releaseCBPC;
    if (!PapyrusReadyForDispatch() ||
        (!releaseOnly && !SPS::Runtime::OrderedFsmpBridgeAvailable())) return false;
    // A timed-out/cancelled stack can still be retiring. Waiting for its lease
    // is not another failed physics attempt, and must not inflate SPS-010.
    if (!ownershipController.Read().pending && SPS::Runtime::PhysicsOperationBusy()) return false;
    // The player bridge has no reset-only step: soft rest refreshes go through
    // the coordinator's clean rebuild (bakeSoft, preparation 6). resetSoft is
    // only used for managed NPCs (SPS_FSMPBridge.SetActorOwnerV3 preparation 5).
    if (purpose == SPS::Controllers::OwnershipPurpose::resetSoft) return false;
    const auto begin = ownershipController.Begin(cbpc, purpose, softTransition, NowMs());
    if (begin.status == SPS::Controllers::OwnershipBeginStatus::alreadyPending)
        return true;
    if (begin.status == SPS::Controllers::OwnershipBeginStatus::blocked)
        return false;

    using Purpose = SPS::Controllers::OwnershipPurpose;
    const bool reset = purpose == Purpose::resetLoad ||
        purpose == Purpose::resetAngle || purpose == Purpose::resetMesh;
    const int preparation = purpose == Purpose::maintainCBPC ? 3 :
        (purpose == Purpose::bakeSoft ? 6 : (reset ? 1 : 0));
    // softBend >= 0 makes SPS_FSMPBridge send SOSFlaccid before its reset.
    // That clip is not the lowest pose, so it is no longer requested on the
    // graph path: the soft stage (SOSBend-9 or FlaccidBend) is sent natively by
    // ApplyRequestedSoftBend when the reset completes. Only the experimental
    // pose-angle method still uses the bridge's soft-angle step.
    int softBend = -1;
    if (purpose == Purpose::bakeSoft) {
        Settings copy;
        { std::scoped_lock lock(settingsLock); copy = settings; }
        softBend = SoftRestClipIndex(copy);
        lastBakeClipIndex.store(softBend);
    }
    if (purpose == Purpose::resetAngle) {
        std::scoped_lock lock(settingsLock);
        if (settings.bendMethod == SPS::Runtime::kBendMethodPose &&
            SoftAngleControlAvailable(settings.bendMethod))
            softBend = settings.flaccidAngleControl ? settings.flaccidBend : 0;
    }
    auto completed = [generation = begin.generation](SPS::Runtime::OwnershipReadback readback) {
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([generation, readback] {
                SPS::Controllers::OwnershipEvidence evidence;
                evidence.success = readback.acknowledged;
                evidence.dynamicBonesBefore = readback.dynamicBonesBefore;
                evidence.boneCount = readback.boneCount;
                evidence.dynamicBonesAfter = readback.dynamicBonesAfter;
                HandleOwnershipCompletion(
                    ownershipController.Complete(generation, evidence, NowMs()));
            });
        }
    };
    const auto dispatched = releaseOnly ?
        SPS::Runtime::ReleasePlayerCbpc(
            papyrusDispatchAllowedAfterMs.load(), NowMs(), std::move(completed)) :
        SPS::Runtime::SetPlayerPhysicsOwner(
            static_cast<RE::Actor*>(player), cbpc, preparation, softBend,
            FsmpActorApiAvailable(), papyrusDispatchAllowedAfterMs.load(), NowMs(),
            std::move(completed));
    if (dispatched != SPS::Runtime::OwnershipDispatchResult::queued) {
        FinishOwnershipHandoff(begin.generation, false);
        return false;
    }

    return true;
}

// The soft path used to leave the graph on SOSFlaccid, and a configured
// FlaccidBend or another mod can still leave it on a higher stage. Whatever takes the bones at the
// start of an SMP -> CBPC switch (CBPC itself, or the kinematic gap of a
// superseded handoff) follows that pose until the ramp's first event, which is
// the snap up then snap down seen at the start of a rise. Put the graph on the
// ramp's own first stage, SOSBend-9, before the switch is dispatched. The ramp
// then starts from the pose the bones already have.
void PrimeLowestStageForRise(const Settings& copy) {
    if (!copy.positionControl || !copy.gradualErection || copy.bendMethod == SPS::Runtime::kBendMethodPose ||
        PPAOwnsPosition() || AnySceneHasPriority(copy)) return;
    const bool tngBackend = TngLoaded();
    if (!tngBackend && !LegacySosLoaded() && !SosAeNativeLoaded()) return;
    if (auto* tasks = SKSE::GetTaskInterface()) {
        tasks->AddTask([tngBackend] {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || !player->Is3DLoaded()) return;
            const bool sent = SendPositionEvent(static_cast<RE::Actor*>(player),
                RE::BSFixedString(SPS::Core::PoseTargets::EventName(0, tngBackend)), tngBackend);
            if (sent) Record("Rise primed on SOSBend-9 before the CBPC handoff");
        });
    }
}

bool SetOwner(bool cbpc, bool force) {
    const auto now = NowMs();
    if (ownershipController.Supersede(cbpc)) {
        SPS::Runtime::CancelPhysicsOperation();
        CancelErectionAnimation();
        logger::debug("Requested physics owner changed to {}; cancelling the outdated transaction",
            cbpc ? "CBPC" : "SMP");
    }
    const auto ownership = ownershipController.Read();
    if (ownership.pending) {
        if (ownership.pendingSuperseded) return false;
        if (ownership.pendingCBPC == cbpc &&
            ownership.pendingPurpose == SPS::Controllers::OwnershipPurpose::switchOwner)
            return true;
        if (!force && ownership.known && ownership.usingCBPC == cbpc)
            return true;
        return false;
    }
    if (!force && playerContext.physics.known.load() && playerContext.physics.usingCBPC.load() == cbpc) {
        // The end-of-tick safeguard reasserts SMP-off for the erect owner after
        // higher-priority recovery has had a chance to acquire the bridge.
        return true;
    }
    if (!FsmpActorApiAvailable()) {
        playerContext.physics.smpConnected.store(false);
        playerContext.physics.known.store(false);
        playerContext.physics.retryAfterMs.store(now + 10000);
        return false;
    }
    if (!PapyrusReadyForDispatch()) {
        playerContext.physics.retryAfterMs.store(now + 1000);
        return false;
    }
    if (!force && now < playerContext.physics.retryAfterMs.load()) return false;

    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!force && playerContext.physics.known.load() && now - playerContext.physics.lastSwitchMs.load() < copy.switchCooldownMs) return false;

    const bool softTransitionPending = !cbpc && playerContext.position.relaxing.load();
    CancelErectionAnimation();
    const bool enteringCBPC = cbpc &&
        !(playerContext.physics.known.load() && playerContext.physics.usingCBPC.load());
    if (enteringCBPC) PrimeLowestStageForRise(copy);
    return QueueOwnershipHandoff(
        cbpc, SPS::Controllers::OwnershipPurpose::switchOwner,
        softTransitionPending);
}

bool SexLabHasPriority(const Settings& copy) {
    if (!copy.sexLabOverride || !sceneController.State().sexLab.valid.load()) return false;
    if (sceneController.State().sexLab.active.load()) return true;
    return sceneController.State().sexLab.endedMs.load() > 0 && NowMs() - sceneController.State().sexLab.endedMs.load() < copy.sceneEndDelayMs;
}

bool OStimHasPriority(const Settings& copy) {
    if (!copy.ostimOverride) return false;
    if (sceneController.State().ostim.active.load()) return true;
    return sceneController.State().ostim.endedMs.load() > 0 && NowMs() - sceneController.State().ostim.endedMs.load() < copy.sceneEndDelayMs;
}

bool AnySceneHasPriority(const Settings& copy) {
    return SexLabHasPriority(copy) || OStimHasPriority(copy);
}

bool NormalSettingsWantCBPC(const Settings& copy) {
    const SPS::Core::NormalDecisionState state{
        arousalController.Value(),
        arousalController.Valid(),
        playerContext.physics.known.load(),
        playerContext.physics.usingCBPC.load(),
        RandomErectionActive(),
        copy.realisticTiming && erectionTimer.Spent(NowMs())
    };
    return SPS::Core::NormalSettingsWantCBPC(copy, state);
}

bool SexLabSceneWantsCBPC(const Settings& copy) {
    const auto now = NowMs();
    const bool sexLabRoleQuerySettled =
        !sceneController.State().sexLab.roleQueryPending.load() &&
        now >= sceneController.State().sexLab.roleRetryAfterMs.load();
    const bool recentPPAUpdate = sexLabRoleQuerySettled &&
        sceneController.State().ppa.sceneRoleValid.load() &&
        now - sceneController.State().ppa.lastUpdateMs.load() < 3000;
    const SPS::Core::SexLabDecisionState state{
        {
            sceneController.State().sexLab.active.load(),
            playerContext.physics.usingCBPC.load(),
            sceneController.State().sexLab.entryStateValid.load(),
            sceneController.State().sexLab.entryCBPC.load(),
            sceneController.State().sexLab.roleValid.load(),
            static_cast<SPS::Core::SceneRole>(sceneController.State().sexLab.role.load()),
            {
                arousalController.Value(), arousalController.Valid(), playerContext.physics.known.load(),
                playerContext.physics.usingCBPC.load(), RandomErectionActive()
            }
        },
        recentPPAUpdate,
        static_cast<SPS::Core::SceneRole>(sceneController.State().ppa.sceneRole.load()),
        SPS::Runtime::SexLabClassicLoaded()
    };
    return SPS::Core::SexLabSceneWantsCBPC(copy, state);
}

bool OStimSceneWantsCBPC(const Settings& copy) {
    const SPS::Core::SceneDecisionState state{
        sceneController.State().ostim.active.load(),
        playerContext.physics.usingCBPC.load(),
        sceneController.State().ostim.entryStateValid.load(),
        sceneController.State().ostim.entryCBPC.load(),
        sceneController.State().ostim.roleValid.load(),
        static_cast<SPS::Core::SceneRole>(sceneController.State().ostim.role.load()),
        {
            arousalController.Value(), arousalController.Valid(), playerContext.physics.known.load(),
            playerContext.physics.usingCBPC.load(), RandomErectionActive()
        }
    };
    return SPS::Core::OStimSceneWantsCBPC(copy, state);
}

void QuerySexLabRole() {
    sceneController.QuerySexLabRole();
}

void QueryOStimRole() {
    sceneController.QueryOStimRole();
}

void Evaluate(bool force) {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (!copy.enabled) {
        if (force && playerContext.physics.known.load()) SetOwner(false, true);
        return;
    }

    if (const auto request = ActiveAPIRequest()) {
        if (playerContext.position.relaxing.load()) {
            CancelErectionAnimation();
            playerContext.position.appliedBend.store(-1);
        }
        SetOwner(request->state == SPS::API::PhysicsState::CBPC, force);
        return;
    }

    bool cbpc = playerContext.physics.usingCBPC.load();
    bool normalControl = false;
    if (OStimHasPriority(copy)) {
        cbpc = OStimSceneWantsCBPC(copy);
    } else if (SexLabHasPriority(copy)) {
        cbpc = SexLabSceneWantsCBPC(copy);
    } else {
        normalControl = true;
        cbpc = NormalSettingsWantCBPC(copy);
    }

    // An addon asked SPS to wait before the arousal-driven rise (V4 rise hold),
    // so the addon's own SMP request can arrive first. Only the everyday rise
    // waits: a scene's own request (normalControl is false) is never delayed, and
    // neither is a rise already under way (CBPC already owns the bones).
    if (normalControl && cbpc && apiRegistry.RiseHoldActive(NowMs()) &&
        !(playerContext.physics.known.load() && playerContext.physics.usingCBPC.load())) {
        logger::debug("CBPC rise is waiting for a compatibility API rise hold");
        return;
    }

    // A manual troubleshooting test should remain visible long enough for the
    // user to inspect it. Scene requests still take control immediately.
    if (normalControl && !force && SPS::Core::ManualPhysicsTestHoldsControl(
            pendingQuickAction.load(), NowMs() < pendingQuickActionUntilMs.load(),
            NowMs() < manualPhysicsTestUntilMs.load())) return;
    if (!normalControl) manualPhysicsTestUntilMs.store(0);

    // Scene integrations take priority over an everyday/spontaneous softening
    // animation. Cancel it here, where the new owner is known, instead of in
    // the random-erection scheduler. The old scheduler-side cancellation also
    // stopped ordinary softening every poll when random erections were off,
    // causing an endless restart at the last accepted bend (commonly 5/20).
    if (!normalControl && playerContext.position.relaxing.load()) {
        CancelErectionAnimation();
        playerContext.position.appliedBend.store(-1);
    }

    if (normalControl && playerContext.position.relaxing.load()) {
        if (!cbpc) {
            // A backend can reach its lowest visible angle before Papyrus is
            // ready to accept the owner switch. The animation has finished,
            // but the soft transition remains pending; retry only the handoff
            // and never restore the erect angle in this gap.
            if (SPS::Core::SoftHandoffNeedsRetry(playerContext.position.animating.load(),
                    playerContext.physics.known.load(), playerContext.physics.usingCBPC.load()))
                SetOwner(false, force);
            return;
        }
        CancelErectionAnimation();
        playerContext.position.appliedBend.store(-1);
    }

    // Lower the angle while CBPC still owns the bones, then return ownership
    // to SMP. Handing the bones to SMP first makes the erection snap down.
    if (normalControl && !cbpc && playerContext.physics.known.load() && playerContext.physics.usingCBPC.load() &&
        !playerContext.position.relaxing.load() && copy.gradualErection && copy.positionControl &&
        (playerContext.position.appliedBend.load() < 0 ||
            SPS::Core::PoseTargets::EventIndex(playerContext.position.appliedBend.load(), TngLoaded()) >
                SPS::Core::PoseTargets::EventIndex(
                    copy.flaccidAngleControl && SoftAngleControlAvailable(copy.bendMethod) ? copy.flaccidBend : 0,
                    TngLoaded())) &&
        !PPAOwnsPosition()) {
        StartGradualRelaxation(copy);
        return;
    }
    SetOwner(cbpc, force);
}

void Tick() {
    SPS::Runtime::UpdateExecutionClock();
    if (SPS::Runtime::ExecutionPaused()) return;
    // Before the copy below, so this tick already runs with the new values.
    SPS::Menu::ApplyAbandonedEdit();
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const auto now = NowMs();

    ServicePlayerOslArousalWrite();

    ProcessPendingQuickAction();
    // A queued stack that never entered is retired after 5 s, or 15 s for the
    // first work after a load (it cannot enter once cancelled). A running stack is left to finish up to the hard limit:
    // cancelling it between engine calls could leave the shaft kinematic or
    // with neither engine attached, and observed transactions took 4-6 s.
    // A stack can still enter between the Executing() read and the cancel
    // below (the guards now run on the script thread). That stack then fails
    // its next OperationCurrent check, before its first engine call, so the
    // window costs a retry, never a half-done handoff.
    const bool ownerStartup = !playerContext.physics.known.load() &&
        now < playerContext.recovery.startupReconcileUntilMs.load();
    const auto expired = ownershipController.Expire(now,
        SPS::Runtime::PhysicsOperationExecuting() ? SPS::Runtime::kOwnershipRunningTimeoutMs :
            SPS::Controllers::QueuedWaitLimitMs(ownerStartup, ownershipController.Read().pendingSuperseded));
    if (expired.matched) SPS::Runtime::CancelPhysicsOperation();
    HandleOwnershipCompletion(expired);
    if (!copy.enabled) {
        ClearSoftRecovery();
        erectionTimer.Reset();
        const auto ownership = ownershipController.Read();
        if (ownership.pending) {
            SetOwner(false, true);
            return;
        }
        if (!ownership.pending && (!ownership.known || ownership.usingCBPC) &&
            FsmpActorApiAvailable() && PapyrusReadyForDispatch()) {
            SetOwner(false, true);
        } else if (!ownership.pending && ownership.known && !ownership.usingCBPC) {
            // No recovery from the enabled session may wake up later if SPS is
            // re-enabled. The confirmed disabled state is plain SMP ownership.
            recoveryController.ResetTransient();
        }
        return;
    }

    if (copy.mode == 0)
        QueryArousal();
    else
        ClearArousalError();
    if (copy.sexLabOverride) QuerySexLab();
    const bool apiRoleWanted = ApiWantsSceneRole();
    if (copy.sexLabOverride && (copy.sexLabRoleSwitching || apiRoleWanted) && sceneController.State().sexLab.active.load()) QuerySexLabRole();
    if (copy.ostimOverride && (copy.ostimRoleSwitching || apiRoleWanted) && sceneController.State().ostim.active.load()) QueryOStimRole();
    NotifyAPISceneChangeIfNeeded();
    UpdateRandomErection(copy);
    UpdateErectionTimer(copy);
    bool forceStartupDecision = false;
    auto startupDue = playerContext.recovery.startupReconcileDueMs.load();
    const bool arousalProviderPresent =
        OslArousedLoaded() || SloArousedLoaded() || ClassicArousedLoaded();
    const bool waitingForInitialArousal = startupDue > 0 && !playerContext.physics.known.load() &&
        copy.mode == 0 && arousalProviderPresent && !arousalController.Valid() &&
        !RandomErectionActive() && !AnySceneHasPriority(copy) &&
        !ActiveAPIRequest().has_value();
    if (startupDue > 0 && now >= startupDue) {
        if (now >= playerContext.recovery.startupReconcileUntilMs.load()) {
            playerContext.recovery.startupReconcileDueMs.store(0);
            playerContext.recovery.startupReconcileUntilMs.store(0);
            Record("SPS-020: Startup physics check is still waiting for the game; use Repair current physics once loading finishes", true);
        } else if (!playerContext.physics.known.load()) {
            // In Automatic mode, do not force the temporary soft fallback while
            // a detected arousal provider is still returning its first value.
            // That old path produced soft -> erect during every high-arousal
            // load and doubled the number of Papyrus physics handoffs precisely
            // while the VM and player mesh were busiest.
            // Startup reconciliation must not supersede a queued manual test
            // merely because that test has not acknowledged an owner yet.
            forceStartupDecision = !waitingForInitialArousal &&
                !SPS::Core::ManualPhysicsTestHoldsControl(pendingQuickAction.load(),
                    now < pendingQuickActionUntilMs.load(), now < manualPhysicsTestUntilMs.load());
            playerContext.recovery.startupReconcileDueMs.store(now + (waitingForInitialArousal ? 500 : 1000));
        } else {
            playerContext.recovery.startupReconcileDueMs.store(0);
            playerContext.recovery.startupReconcileUntilMs.store(0);
            Record("Startup physics state selected");
        }
    }

    // The ordinary poll uses soft as its safe fallback when no arousal value is
    // known. During startup that fallback is not a decision: it merely creates
    // a needless soft handoff before the already-dispatched arousal query can
    // return. Leave the current mesh alone until a provider replies or the
    // bounded startup window expires.
    // CBPC clears its per-node stop flags on every game load (CBPC 1.7.3
    // main.cpp PostLoadGame), so until the first handoff CBPC drives the shaft
    // next to the SMP that FSMP rebuilt. That handoff has to wait for the bridge
    // version answer and then for its own turn, which took 13 s in a heavy load
    // order (log of 2026-12-20), also when arousal was known at once. Release
    // CBPC with a CBPC-only stop sent alongside the version query; the decision
    // then picks the owner as before.
    if (startupDue > 0 && !playerContext.physics.known.load() &&
        softRecovery.CbpcReleaseWanted(waitingForInitialArousal) && !ownershipController.Read().pending &&
        FsmpActorApiAvailable() && PapyrusReadyForDispatch()) {
        // Counted before the dispatch, so one that is refused cannot repeat every tick.
        softRecovery.OnCbpcReleaseQueued();
        (void)QueueOwnershipHandoff(false, SPS::Controllers::OwnershipPurpose::releaseCBPC);
    }

    // The first handoff needs the slot the release holds. Deciding now could only
    // cancel the release halfway, without starting any sooner.
    const auto startupWork = ownershipController.Read();
    const bool releasingCbpc = startupWork.pending &&
        startupWork.pendingPurpose == SPS::Controllers::OwnershipPurpose::releaseCBPC;
    if (!waitingForInitialArousal && !releasingCbpc)
        Evaluate(forceStartupDecision);
    CaptureState("poll");
    SampleShaftAfterReset();

    if (playerContext.recovery.startupReconcileDueMs.load() > 0 && playerContext.physics.known.load()) {
        playerContext.recovery.startupReconcileDueMs.store(0);
        playerContext.recovery.startupReconcileUntilMs.store(0);
        Record("Startup physics state selected");
    }

    if (activeManualPhysicsTest.load() >= 0 && now >= manualPhysicsTestUntilMs.load()) {
        activeManualPhysicsTest.store(-1);
        Record("Physics test finished; normal control resumed");
    }

    if (recoveryController.ClaimPostSwitchVerification(now)) {
        if (playerContext.physics.known.load() && !playerContext.physics.usingCBPC.load()) {
            RequestSoftRecovery("the post-switch check", false);
            playerContext.recovery.postSwitchVerificationUntilMs.store(0);
        } else if (ConfirmCurrentPhysicsOwner("the completed physics switch")) {
            playerContext.recovery.postSwitchVerificationUntilMs.store(0);
        } else if (now < playerContext.recovery.postSwitchVerificationUntilMs.load()) {
            playerContext.recovery.postSwitchVerificationDueMs.store(now + 1000);
        } else {
            playerContext.recovery.postSwitchVerificationUntilMs.store(0);
            Record("SPS-010: Final physics handoff check failed after several bounded attempts", true);
        }
    }

    auto diagnosticsDue = diagnosticsRefreshDueMs.load();
    if (diagnosticsDue > 0 && now >= diagnosticsDue &&
        diagnosticsRefreshDueMs.compare_exchange_strong(diagnosticsDue, 0)) {
        RefreshDiagnostics();
    }

    auto playerBonesDue = playerBonesRefreshDueMs.load();
    if (playerBonesDue > 0 && now >= playerBonesDue &&
        playerBonesRefreshDueMs.compare_exchange_strong(playerBonesDue, 0)) {
        RefreshPlayerBoneDiagnostics();
    }

    if (recoveryController.ClaimExternalOwnerRepair(now)) {
        if (playerContext.physics.known.load() && !playerContext.physics.usingCBPC.load()) {
            // The check may run during a scene; the rebuild waits for its end.
            RequestSoftRecovery("an external physics reset", false);
            if (externalResetNotified.exchange(false)) {
                if (softRecovery.AllowExternalRebuild(now))
                    RequestSoftRecovery("an external physics reset", true);
                else
                    logger::info("External physics resets keep arriving; checking the owner only");
            }
            playerContext.recovery.externalOwnerRepairUntilMs.store(0);
        } else if (ConfirmCurrentPhysicsOwner("an external physics reset")) {
            // Keep the original retry budget until the completion callback.
            // Going soft later rebuilds the rest anyway.
            externalResetNotified.store(false);
        } else if (now < playerContext.recovery.externalOwnerRepairUntilMs.load()) {
            playerContext.recovery.externalOwnerRepairDueMs.store(now + 1000);
        } else {
            playerContext.recovery.externalOwnerRepairUntilMs.store(0);
            externalResetNotified.store(false);
            Record("SPS-010: Physics ownership could not be restored after an external reset", true);
        }
    }

    if (recoveryController.ClaimLoadSmpReset(now)) {
        if (playerContext.physics.known.load() && !playerContext.physics.usingCBPC.load()) {
            RequestSoftRecovery("the game load", true);
            playerContext.recovery.lastLoadSmpResetMs.store(now);
            ++playerContext.recovery.loadSmpResets;
        } else {
            RunLoadSMPReset();
        }
    }

    if (recoveryController.ClaimSoftHandoffReset(
            now, playerContext.physics.usingCBPC.load())) {
        // The fall-to-soft and post-scene rest refresh: a clean rebuild through
        // the coordinator instead of the old settle-gated reset.
        playerContext.recovery.softHandoffResetUntilMs.store(0);
        RequestSoftRecovery("the soft rest refresh", true);
    }

    if (recoveryController.ClaimSoftAngleRefresh(
            now, playerContext.physics.usingCBPC.load())) {
        RunSoftAngleRefresh();
    }

    if (recoveryController.ClaimNodeCbpcReacquire(
            now, playerContext.physics.usingCBPC.load())) {
        if (playerContext.physics.known.load() && QueueOwnershipHandoff(
                true, SPS::Controllers::OwnershipPurpose::restore)) {
            // This handoff is also the post-switch confirmation, if one was due.
            playerContext.recovery.cbpcConfirmationDueMs.store(0);
            // The rebuilt mesh may have lost the angle. Send it once, after this
            // handoff and a possible late second rebuild.
            playerContext.recovery.erectMeshReplayDueMs.store(now + 2000);
            if (erectMeshSecondCheck.exchange(false) &&
                (playerContext.position.animating.load() || playerContext.position.relaxing.load())) {
                playerContext.recovery.nodeCbpcReacquireDueMs.store(now + 1500);
                playerContext.recovery.nodeCbpcReacquireUntilMs.store(now + 11500);
            }
        } else if (now < playerContext.recovery.nodeCbpcReacquireUntilMs.load()) {
            playerContext.recovery.nodeCbpcReacquireDueMs.store(now + 1000);
        } else {
            playerContext.recovery.nodeCbpcReacquireUntilMs.store(0);
            Record("SPS-010: Erect physics could not reconnect after the player equipment change", true);
        }
    }

    if (recoveryController.ClaimSoftConfirmation(
            now, playerContext.physics.usingCBPC.load())) {
        auto until = playerContext.recovery.softConfirmationUntilMs.load();
        if (until == 0) {
            until = now + 10000;
            playerContext.recovery.softConfirmationUntilMs.store(until);
        }
        if (playerContext.physics.known.load()) {
            // Merged with any other soft recovery; no per-second retry of its own.
            RequestSoftRecovery("the soft-state confirmation", false);
            playerContext.recovery.softConfirmationUntilMs.store(0);
        } else if (ConfirmSoftState()) {
            // Keep the original retry budget until the completion callback.
        } else if (now < until) {
            playerContext.recovery.softConfirmationDueMs.store(now + 1000);
        } else {
            playerContext.recovery.softConfirmationUntilMs.store(0);
            Record("SPS-010: Soft-state confirmation stopped after several bounded attempts", true);
        }
    }

    if (recoveryController.ClaimCbpcConfirmation(
            now, playerContext.physics.usingCBPC.load())) {
        auto until = playerContext.recovery.cbpcConfirmationUntilMs.load();
        if (until == 0) {
            until = now + 10000;
            playerContext.recovery.cbpcConfirmationUntilMs.store(until);
        }
        if (ConfirmCBPCState()) {
            // Keep the original retry budget until the completion callback.
        } else if (now < until) {
            playerContext.recovery.cbpcConfirmationDueMs.store(now + 1000);
        } else {
            playerContext.recovery.cbpcConfirmationUntilMs.store(0);
            Record("SPS-010: Erect-state confirmation stopped after several bounded attempts", true);
        }
    }

    bool targetStillWantsCBPC = false;
    if (const auto request = ActiveAPIRequest())
        targetStillWantsCBPC = request->state == SPS::API::PhysicsState::CBPC;
    else if (OStimHasPriority(copy))
        targetStillWantsCBPC = OStimSceneWantsCBPC(copy);
    else if (SexLabHasPriority(copy))
        targetStillWantsCBPC = SexLabSceneWantsCBPC(copy);
    else
        targetStillWantsCBPC = SPS::Core::MaintenanceWantsCBPC(
            NormalSettingsWantCBPC(copy), activeManualPhysicsTest.load(),
            now < manualPhysicsTestUntilMs.load());

    if (!targetStillWantsCBPC) {
        // No delayed erect-position callback may survive a decision to soften.
        playerContext.position.settleDueMs.store(0);
        playerContext.position.confirmationDueMs.store(0);
        playerContext.position.retryDueMs.store(0);
    }

    bool settledNow = false;
    if (!ownershipController.Read().pending && positionController.ClaimSettle(
            now, playerContext.physics.usingCBPC.load(), targetStillWantsCBPC)) {
        if (copy.gradualErection && !AnySceneHasPriority(copy) && !PPAOwnsPosition()) {
            const int target = DesiredBend(copy);
            StartGradualErection(target, copy.arousalBasedErection && !RandomErectionActive()
                ? ArousalTravelMs(copy, std::max(0, playerContext.position.appliedBend.load()), target)
                : copy.erectionDurationMs);
        }
        else
            ApplyRequestedBend(true, true, true);
        settledNow = true;
    }

    // CBPC starts through Papyrus and may finish after the first bend request.
    // Confirm the final value once, after it has settled, without replaying an
    // animation or creating the old continuous repair loop.
    //
    // Never do this while a ramp is running, and never while one has failed and
    // is waiting to retry. ApplyRequestedBend overwrites animationTargetBend with
    // the value it is about to apply, so confirming mid-ramp both truncated the
    // rise and left the ramp aiming at whatever height it had already reached:
    // that is the visible rise, snap back, then slow climb again.
    const bool rampOwnsAngle = playerContext.position.animating.load() ||
        playerContext.position.retryDueMs.load() != 0;
    if (!rampOwnsAngle &&
        !ownershipController.Read().pending && positionController.ClaimConfirmation(
            now, playerContext.physics.usingCBPC.load(), targetStillWantsCBPC)) {
        ApplyRequestedBend(true, true, true);
    }

    // During a failed or delayed CBPC -> SMP handoff the confirmed owner can
    // still be CBPC for another tick even though the requested state is soft.
    // The old maintenance pass interpreted that gap as a lost erect angle and
    // started raising 0 back to 17/20 at zero arousal. Only maintain the erect
    // angle while the current control source still actually wants CBPC.
    if (!settledNow && !ownershipController.Read().pending &&
        playerContext.physics.usingCBPC.load() && targetStillWantsCBPC &&
        copy.positionControl && !playerContext.position.relaxing.load() &&
        !playerContext.position.animating.load()) {
        const int desired = DesiredBend(copy);
        const auto retryDue = playerContext.position.retryDueMs.load();
        if (playerContext.position.appliedBend.load() != desired && playerContext.position.settleDueMs.load() == 0 &&
            (retryDue == 0 || now >= retryDue))
            ApplyRequestedBend(true, copy.animatePosition, true);
    }

    if (recoveryController.ClaimNodeRefresh(now)) {
        if (ownershipController.Read().pending) {
            // Never release or reset bones under an ownership transaction that
            // has already been dispatched. Wait for its callback (or timeout)
            // so equipment recovery cannot invert the requested final owner.
            playerContext.recovery.nodeRefreshDueMs.store(now + 500);
        } else {
            // A real later rebuild may discard the bend, but it does not justify a
            // state decision. Re-confirm the existing owner once, then restore only
            // the position data that the rebuilt skeleton may have discarded.
            if (playerContext.physics.known.load() && !playerContext.physics.usingCBPC.load()) {
                // A rebuild re-bakes SMP's rest from the pose at that moment, so it
                // is kept for real genital-area equipment changes. A node update on
                // its own (BodyMorph, RaceMenu, an arousal morph) only re-checks the
                // owner; the 2026-11-24/25 logs showed those updates chaining resets.
                const auto equipAt = lastShaftEquipChangeMs.load();
                const bool equipmentChange = equipAt > 0 && now - equipAt < kShaftEquipWindowMs;
                RequestSoftRecovery(equipmentChange ? "a player mesh change" : "a player node update",
                    equipmentChange);
                // The player-only reset restores the owner and angle after FSMP
                // finishes rebuilding the newly equipped schlong mesh.
            } else if (playerContext.physics.known.load() && playerContext.physics.usingCBPC.load()) {
                // FSMP rebuilds the new mesh with dynamic bones under CBPC, so SMP
                // has to be switched off again. CBPC itself needs no reconnect: it
                // looks its bones up by name every frame, and StopPhysics only
                // skips updates (CBPC 1.7.3 SimObj::update, Thing::update). The old
                // release-and-reacquire left the shaft without either engine for
                // over half a second and replayed the angle twice. A running rise
                // or fall simply continues; its steps wait for the handoff.
                equipSecondResetPending.store(false);
                erectMeshSecondCheck.store(true);
                if (const int held = playerContext.position.appliedBend.load(); held >= 0) {
                    heldBendBeforeReconnect.store(held);
                    heldBendUntilMs.store(now + kHeldBendWindowMs);
                }
                playerContext.recovery.nodeCbpcReacquireDueMs.store(now);
                playerContext.recovery.nodeCbpcReacquireUntilMs.store(now + 10000);
                Record("Player mesh changed; re-asserting CBPC on the shaft");
            }
            // Erect needs no follow-up: the background SMP-off check catches a
            // late second rebuild, and erectMeshSecondCheck does during a ramp.
            if (!(playerContext.physics.known.load() && playerContext.physics.usingCBPC.load()))
                recoveryController.ScheduleNodeRefreshFollowup(now);
        }
    }

    if (recoveryController.ClaimNodeRefreshFollowup(now)) {
        // Some armour managers rebuild the genital node twice. This quiet
        // second confirmation catches the late rebuild without another reset.
        const bool softFollowup = playerContext.physics.known.load() && !playerContext.physics.usingCBPC.load();
        if (softFollowup) RequestSoftRecovery("the completed equipment change", false);
        if (!softFollowup && (ownershipController.Read().pending ||
            !ConfirmCurrentPhysicsOwner("the completed equipment change"))) {
            if (!recoveryController.RetryNodeRefreshFollowup(now)) {
                Record("SPS-010: Equipment follow-up stopped; use Repair current physics to retry", true);
            }
        } else {
            playerContext.recovery.nodeRefreshFollowupUntilMs.store(0);
            playerContext.position.appliedBend.store(-1);
            if (playerContext.physics.usingCBPC.load() && copy.positionControl)
                playerContext.recovery.erectMeshReplayDueMs.store(now + 1000);
            else if (!playerContext.physics.usingCBPC.load()) {
                // One more guarded reset for outfits whose nodes finish
                // rebuilding after the first reset ran. Soft shaft only.
                if (equipSecondResetPending.exchange(false))
                    RequestSoftRecovery("a late outfit rebuild", true);
                else
                    playerContext.recovery.softConfirmationDueMs.store(now + 500);
            }
        }
    }

    if (recoveryController.ClaimErectMeshReplay(now)) {
        // Armour and schlong changes can replace the live skeleton after both
        // the CBPC handoff and the first bend request have already succeeded.
        // Replay the saved angle once after the replacement mesh is stable.
        // Wait for a running rise: cancelling it here made the angle jump to its
        // end, seen from the code for a load that starts erect. A fall no longer
        // wants the erect angle, so it drops the replay.
        if (playerContext.position.relaxing.load() || !targetStillWantsCBPC) {
            logger::debug("Erect angle replay dropped; the shaft is going soft");
        } else if (ownershipController.Read().pending || playerContext.position.animating.load()) {
            playerContext.recovery.erectMeshReplayDueMs.store(now + 500);
        } else if (playerContext.physics.known.load() && playerContext.physics.usingCBPC.load() && copy.positionControl) {
            CancelErectionAnimation();
            playerContext.position.appliedBend.store(-1);
            ApplyRequestedBend(true, true, true);
            Record("Erect angle restored after the replacement mesh settled");
        }
    }

    // FSMP can restore XML dynamics without an event SPS receives. Keep its
    // six managed bones off while the current policy still requests CBPC.
    // Do this last so real handoffs, resets and equipment repair take priority.
    // Not during a ramp: a pending maintenance transaction makes the ramp skip
    // and resend its current stage, which breaks the even step timing. The
    // probe resumes on the first tick after the ramp ends.
    if (ownershipController.CanMaintainCBPC(
            targetStillWantsCBPC,
            playerContext.position.relaxing.load() || playerContext.position.animating.load(),
            now)) {
        QueueOwnershipHandoff(true, SPS::Controllers::OwnershipPurpose::maintainCBPC);
    }

    // Last, so every trigger posted in this tick is merged into one action.
    RunSoftRecoveryCoordinator(copy);
}

void StartPolling() {
    if (polling.exchange(true)) return;
    pollThread = std::jthread([](std::stop_token token) {
        auto nextPlayerTick = std::chrono::steady_clock::now();
        while (!token.stop_requested()) {
            int pollMs;
            bool basicEnabled;
            {
                std::scoped_lock lock(settingsLock);
                pollMs = settings.pollMs;
                basicEnabled = settings.enabled &&
                    ((settings.basicNpcEnabled && settings.basicNpcProviderSosDisabled) ||
                        settings.managedNpcEnabled);
            }
            const int wait = basicEnabled ? std::min(pollMs, 250) : pollMs;
            std::this_thread::sleep_for(std::chrono::milliseconds(wait));
            if (!token.stop_requested()) {
                if (auto* tasks = SKSE::GetTaskInterface(); tasks && !tickQueued.exchange(true)) {
                    const auto now = std::chrono::steady_clock::now();
                    const bool playerDue = now >= nextPlayerTick;
                    if (playerDue) nextPlayerTick = now + std::chrono::milliseconds(pollMs);
                    tasks->AddTask([playerDue] {
                        tickQueued.store(false);
                        if (playerDue) Tick();
                        else SPS::Runtime::UpdateExecutionClock();
                        Settings current;
                        { std::scoped_lock lock(settingsLock); current = settings; }
                        const auto ownership = ownershipController.Read();
                        const auto position = positionController.Read();
                        // Only work that holds the shared Papyrus operation gate (an
                        // owner handoff or a menu test) makes NPCs wait. The player's
                        // angle ramp and fall run on their own thread and do not take
                        // the gate, so they no longer stall NPC commands for their
                        // whole 4-8 s; each NPC dispatch still checks the gate itself.
                        const char* busyReason = !ownership.known ? "player owner not known yet" :
                            ownership.pending ? "player owner handoff pending" :
                            pendingQuickAction.load() >= 0 ? "menu physics action pending" :
                            activeManualPhysicsTest.load() >= 0 ? "menu physics test active" : nullptr;
                        const bool playerBusy = busyReason != nullptr;
                        {
                            // Changes always logged; the same reason at most every 10 s.
                            static std::string lastBusyReason;
                            static std::int64_t lastBusyLogMs = 0;
                            const std::string reasonText = busyReason ? busyReason : "";
                            const auto nowMs = NowMs();
                            if (reasonText != lastBusyReason &&
                                (reasonText.empty() || nowMs - lastBusyLogMs >= 10000)) {
                                if (!reasonText.empty())
                                    logger::info("NPC work is waiting for the player: {}", reasonText);
                                lastBusyReason = reasonText;
                                lastBusyLogMs = nowMs;
                            }
                        }
                        SPS::Runtime::TickBasicNpcs(current.enabled && current.basicNpcEnabled,
                            current.basicNpcProviderSosDisabled, papyrusDispatchAllowedAfterMs.load(), playerBusy);
                        SPS::Runtime::TickManagedNpcs(current.enabled && current.managedNpcEnabled,
                            current, papyrusDispatchAllowedAfterMs.load(), playerBusy);
                        if (playerDue && current.enabled) {
                            std::vector<std::uint32_t> watched{ SPS::API::kPlayerFormID };
                            for (const auto& actor : SPS::Runtime::ReadManagedNpcStatus().actors)
                                watched.push_back(actor.formID);
                            SPS::Runtime::TickActorIdentities(watched, papyrusDispatchAllowedAfterMs.load());
                        }
                    });
                }
            }
        }
    });
}

std::atomic<bool> gpuSmpWarningShown{ false };

// Appended to SPS-022: GPU SMP Physics NG claims chain meshes and FSMP's per-bone
// switch does not reach them, so it is the first thing to rule out.
std::string GpuSmpHint() {
    bool loaded;
    { std::scoped_lock lock(diagnosticsLock); loaded = diagnostics.gpuSmpPhysicsLoaded; }
    return loaded ? " GPU SMP Physics NG is loaded: keep the schlong XML files with hdtSMP64 in its menu." : std::string();
}

void RefreshDiagnostics() {
    Diagnostics result = SPS::Diagnostics::Scan(NowMs());
    const bool incompatibleFsmp = result.fsmpModuleLoaded && !result.fsmpActorApiAvailable;
    const bool missingFsmpBridge = result.fsmpActorApiAvailable && !result.fsmpBridgePresent;
    const bool gpuSmp = result.gpuSmpPhysicsLoaded;
    { std::scoped_lock lock(diagnosticsLock); diagnostics = std::move(result); }
    Record("Compatibility health check completed");
    if (incompatibleFsmp && !fsmpCompatibilityWarningShown.exchange(true))
        Record("SPS-003: Faster HDT-SMP is too old for SPS. Update to FSMP 4.0.1 or newer.", true);
    else if (missingFsmpBridge && !fsmpCompatibilityWarningShown.exchange(true))
        Record("SPS-021: The SPS FSMP bridge is missing. Reinstall SPS and let it replace the previous version.", true);
    if (gpuSmp && !gpuSmpWarningShown.exchange(true))
        Record("SPS-023: GPU SMP Physics NG is loaded. If SMP cannot be proven on the shaft, keep the schlong XML "
            "files with hdtSMP64 in its menu (Claims page).", true);
}

void RefreshPlayerBoneDiagnostics() {
    const int found = SPS::Diagnostics::CountPlayerBones();
    int previous = 0;
    {
        std::scoped_lock lock(diagnosticsLock);
        previous = diagnostics.playerBonesFound;
        diagnostics.playerBonesFound = found;
    }
    if (previous != found)
        Record(fmt::format("Compatible schlong check updated: {}/6 live physics bones found", found));
}

// Settings live in SKSE\Plugins\SchlongPhysicsSwapper.ini. Most of them are not
// exposed here on purpose: the menu only carries the choices people actually
// change, and the rest have sane defaults that can be edited in the file.
void ReloadSettingsFromDisk() {
    const auto result = SPS::Core::LoadSettings(kIni, kLegacyIni);
    {
        std::scoped_lock lock(settingsLock);
        settings = result.settings;
    }
    settingsLoaded = true;
    SPS::Runtime::ConfigureBasicNpcCommands(result.settings.enabled && result.settings.basicNpcEnabled &&
        result.settings.basicNpcProviderSosDisabled);
    // Managed commands are permission-gated the same way. Without this, a saved
    // ManagedNPCEnabled=true stayed inactive until the checkbox was toggled.
    SPS::Runtime::ConfigureManagedNpcCommands(result.settings.enabled && result.settings.managedNpcEnabled);
    settingsSaveFailed.store(false);  // Memory and file match again.
    SPS::Menu::SettingsReplaced();
    Record("Settings reloaded from SchlongPhysicsSwapper.ini");
}

void OpenSettingsFile() {
    const auto path = std::filesystem::absolute(kIni);
    ShellExecuteW(nullptr, L"open", L"notepad.exe", path.wstring().c_str(), nullptr, SW_SHOWNORMAL);
}

void SectionHeading(const char* title) {
    // SeparatorText gives each group a titled rule, which reads as structure
    // rather than another line of coloured text competing with the controls.
    ImGuiMCP::Spacing();
    ImGuiMCP::SeparatorText(title);
}

void UseRecommendedSettings(Settings& value) {
    value.hysteresis = 5.0F;
    value.pollMs = 1000;
    value.switchCooldownMs = 750;
    value.resetSMPAfterLoad = true;
    value.loadResetDelayMs = 10000;
    value.sexLabOverride = true;
    value.sexLabRoleSwitching = true;
    value.sexLabBottomBehavior = 0;
    value.sexLabUnknownRole = 3;
    value.sceneEndDelayMs = 1500;
    value.ostimOverride = true;
    value.ostimRoleSwitching = true;
    value.positionControl = true;
    value.flaccidAngleControl = false;
    value.flaccidBend = 0;
    value.bendMethod = 2;
    value.poseAngleDegrees = 45.0F;
    value.animatePosition = true;
    value.gradualErection = true;
    value.arousalBasedErection = false;
    value.erectionStartArousal = 20.0F;
    value.erectionDurationMs = 8000;
    value.softeningDurationMs = 8000;
    value.randomErections = false;
    value.randomErectionMinMinutes = 15;
    value.randomErectionMaxMinutes = 45;
    value.randomErectionDurationSeconds = 60;
    value.randomErectionSafeMoments = true;
    value.realisticTiming = false;
    value.spontaneousRefractory = true;
    value.refractoryMinutes = 5;
    value.morningErections = false;
    value.morningErectionDurationSeconds = 90;
    value.equipmentChangeRecovery = true;
    value.bounceGuard = true;
    value.settleDelayMs = 350;
    value.maxBendFailures = 3;
}

void SaveSettingsAndApply(const Settings& copy, const Settings& previous) {
    const bool basicChanged = copy.enabled != previous.enabled ||
        copy.basicNpcEnabled != previous.basicNpcEnabled ||
        copy.basicNpcProviderSosDisabled != previous.basicNpcProviderSosDisabled;
    const bool managedChanged = copy.enabled != previous.enabled ||
        copy.managedNpcEnabled != previous.managedNpcEnabled;
    const bool softPositionChanged = copy.flaccidAngleControl != previous.flaccidAngleControl ||
        copy.flaccidBend != previous.flaccidBend;
    const bool positionChanged = copy.erectBend != previous.erectBend || softPositionChanged ||
        copy.sexLabBend != previous.sexLabBend || copy.useSexLabBend != previous.useSexLabBend ||
        copy.positionControl != previous.positionControl || copy.bendMethod != previous.bendMethod ||
        copy.poseAngleDegrees != previous.poseAngleDegrees ||
        copy.animatePosition != previous.animatePosition || copy.gradualErection != previous.gradualErection ||
        copy.arousalBasedErection != previous.arousalBasedErection ||
        copy.erectionStartArousal != previous.erectionStartArousal ||
        copy.threshold != previous.threshold || copy.erectionDurationMs != previous.erectionDurationMs ||
        copy.softeningDurationMs != previous.softeningDurationMs;
    const bool randomSettingsChanged = copy.randomErections != previous.randomErections ||
        copy.randomErectionMinMinutes != previous.randomErectionMinMinutes ||
        copy.randomErectionMaxMinutes != previous.randomErectionMaxMinutes ||
        copy.randomErectionDurationSeconds != previous.randomErectionDurationSeconds ||
        copy.randomErectionSafeMoments != previous.randomErectionSafeMoments ||
        copy.realisticTiming != previous.realisticTiming ||
        copy.spontaneousRefractory != previous.spontaneousRefractory ||
        copy.refractoryMinutes != previous.refractoryMinutes ||
        copy.morningErections != previous.morningErections ||
        copy.morningErectionDurationSeconds != previous.morningErectionDurationSeconds;
    { std::scoped_lock lock(settingsLock); settings = copy; }
    // The pose natives receive -1 from Papyrus to mean "use the INI value", so
    // the module needs the current setting rather than a compiled constant.
    SPS::Runtime::SosPose::SetConfiguredDegrees(copy.poseAngleDegrees);
    if (basicChanged) SPS::Runtime::ConfigureBasicNpcCommands(copy.enabled && copy.basicNpcEnabled &&
        copy.basicNpcProviderSosDisabled);
    if (managedChanged) SPS::Runtime::ConfigureManagedNpcCommands(copy.enabled && copy.managedNpcEnabled);
    if (!copy.equipmentChangeRecovery) {
        playerContext.recovery.nodeRefreshDueMs.store(0);
        playerContext.recovery.nodeRefreshFollowupDueMs.store(0);
        playerContext.recovery.nodeRefreshFollowupUntilMs.store(0);
    }
    if (previous.enabled && !copy.enabled) {
        ClearAPIRequests();
        CancelErectionAnimation();
        recoveryController.ResetTransient();
        activeManualPhysicsTest.store(-1);
        manualPhysicsTestUntilMs.store(0);
        pendingQuickAction.store(-1);
        pendingQuickActionUntilMs.store(0);
    }
    spdlog::set_level(copy.verboseLogging ? spdlog::level::debug : spdlog::level::info);
    Save(false);
    if (positionChanged) {
        CancelErectionAnimation();
        ResetPositionRecovery();
        playerContext.position.appliedBend.store(-1);
        if (playerContext.physics.known.load() && playerContext.physics.usingCBPC.load())
            playerContext.position.confirmationDueMs.store(NowMs() + 1000);
    }
    if (randomSettingsChanged) {
        CancelErectionAnimation();
        playerContext.spontaneous.randomNextMs.store(0);
        playerContext.spontaneous.randomUntilMs.store(0);
        playerContext.spontaneous.randomManualTest.store(false);
        playerContext.position.relaxing.store(false);
        playerContext.spontaneous.refractoryUntilMs.store(0);
        playerContext.spontaneous.morningDueMs.store(0);
        playerContext.spontaneous.morningActive.store(false);
    }
    if (auto* tasks = SKSE::GetTaskInterface()) {
        tasks->AddTask([positionChanged, softPositionChanged, basicChanged, managedChanged,
            enabled = copy.enabled, positionEnabled = copy.positionControl] {
            if (basicChanged) SPS::Runtime::ResetBasicNpcs();
            if (managedChanged) SPS::Runtime::ResetManagedNpcs();
            if (positionChanged && positionEnabled) {
                if (playerContext.physics.known.load() && playerContext.physics.usingCBPC.load()) ApplyRequestedBend(true, true, false);
                else if (playerContext.physics.known.load() && softPositionChanged) ScheduleSoftAngleRefresh();
                else if (playerContext.physics.known.load()) ApplyRequestedSoftBend(true, true);
            }
            if (enabled) Evaluate();
            else SetOwner(false, true);
        });
    }
}

std::string BuildReport() {
    Diagnostics d;
    { std::scoped_lock lock(diagnosticsLock); d = diagnostics; }
    Settings s;
    { std::scoped_lock lock(settingsLock); s = settings; }
    const auto activity = activityLog.Read();
    const auto ownership = ownershipController.Read();
    const auto position = positionController.Read();
    const auto recovery = recoveryController.Read();
    std::string fixes;
    const auto activeAPIRequest = ActiveAPIRequest();
    const auto apiStats = apiRegistry.GetStats();
    for (const auto& [code, suggestion] : SuggestedFixes(d))
        fixes += fmt::format("{}: {}\n", code, suggestion);
    if (OslArousedLoaded())
        fixes += "Compatibility: With OSL Aroused 2.9.2+, turn off Enable SOS so it does not fight SPS for the player's angle. OSL 2.9.0 may use the legacy SPS FOMOD option instead.\n";
    else if (SloArousedLoaded())
        fixes += "Compatibility: Turn off Use SOS in SLO Aroused NG so it does not fight SPS for the player's angle.\n";
    else if (d.classicArousedPluginLoaded)
        fixes += "Compatibility: Turn off Enable SOS in SexLab Aroused Redux so it does not fight SPS for the player's angle.\n";
    const bool ppaLoaded = ::GetModuleHandleW(L"AccuratePenetration.dll") != nullptr;
    SPS::Diagnostics::SupportReportInput report;
    report.version = kVersion;
    report.runtimeVersion = runtimeVersion;
    report.skseVersion = skseVersion;
    report.components = {
        LoadedDllVersion(L"SKSEMenuFramework.dll"),
        LoadedDllVersion(L"OSLAroused.dll"),
        LoadedDllVersion(L"SexlabArousedNG.dll"),
        LoadedDllVersion(L"hdtsmp64.dll"),
        LoadedDllVersion(L"cbp.dll"),
        LoadedDllVersion(L"SexLabUtil.dll"),
        LoadedDllVersion(L"OStim.dll"),
        SosAeNativeModuleName() ? LoadedDllVersion(SosAeNativeModuleName()) : "not loaded"
    };
    report.diagnostics = std::move(d);
    report.ownership = ownership;
    report.position = position;
    report.recovery = recovery;
    report.scenes = {
        sceneController.State().sexLab.active.load(),
        sceneController.State().sexLab.connected.load(),
        SexLabRoleName(sceneController.State().sexLab.role.load()),
        sceneController.State().sexLab.roleValid.load(),
        sceneController.State().ostim.active.load(),
        sceneController.State().ostim.connected.load(),
        OStimRoleName(sceneController.State().ostim.role.load()),
        sceneController.State().ostim.roleValid.load()
    };
    report.activity = activity;
    report.apiStats = apiStats;
    report.settings = s;
    report.activeAPIRequester = activeAPIRequest ? activeAPIRequest->requester : "none";
    report.arousalProvider = ArousalProviderName();
    report.positionBackend = PositionBackendName();
    report.lastBendMethod = BendMethodName(position.lastMethod);
    report.fixes = std::move(fixes);
    report.arousal = arousalController.Value();
    report.arousalConnected = arousalController.Connected();
    report.positionBackendReady = PositionBackendAvailable();
    report.smpSilent = softRecovery.SmpSilent();
    report.ppaLoaded = ppaLoaded;
    report.apiVersion = SPS::API::kVersion;
    report.externalResetNotices = externalResetNotices.load();
    report.ownerRestorations = ownerRestorations.load();
    report.nowMs = NowMs();
    const auto* vm = SPS::Runtime::VM();
    return SPS::Diagnostics::FormatSupportReport(report) + fmt::format(
        "\nPapyrus: Dispatch={} VMOverstressed={}\n", PapyrusStatusText(), vm && vm->overstressed);
}

bool WriteTextFile(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    stream << text;
    return stream.good();
}

void FinishDebugCapture(std::uint64_t generation) {
    if (generation != debugCaptureGeneration.load()) return;
    debugCaptureUntilMs.store(0);
    std::string events;
    {
        std::scoped_lock lock(debugCaptureLock);
        for (const auto& line : debugCaptureLines) events += line + "\n";
    }
    const auto text = BuildReport() + "\n30-second debug capture\n" +
        (events.empty() ? "No events were recorded.\n" : events);
    if (WriteTextFile(kCaptureReport, text))
        Record(fmt::format("Debug capture saved to {}", kCaptureReport));
    else
        Record("SPS-012: Could not save the debug capture file", true);
}

void StartDebugCapture() {
    const auto now = NowMs();
    const auto generation = debugCaptureGeneration.fetch_add(1) + 1;
    debugCaptureStartedMs.store(now);
    debugCaptureUntilMs.store(now + 30000);
    {
        std::scoped_lock lock(debugCaptureLock);
        debugCaptureLines.clear();
        debugCaptureLines.emplace_back("[+0.0s] CAPTURE: Started. Reproduce the problem now.");
    }
    CaptureState("capture start");
    debugCaptureThread = std::jthread([generation](std::stop_token token) {
        for (int i = 0; i < 30 && !token.stop_requested(); ++i)
            std::this_thread::sleep_for(std::chrono::seconds(1));
        if (!token.stop_requested()) {
            if (auto* tasks = SKSE::GetTaskInterface())
                tasks->AddTask([generation] { FinishDebugCapture(generation); });
        }
    });
    Record("30-second debug capture started; reproduce the problem now");
}

void TestPhysicsState(bool cbpc) {
    const int action = cbpc ? 1 : 0;
    const bool retryingCompletedHandoff = pendingQuickAction.load() == action &&
        !ownershipController.Read().pending && playerContext.physics.known.load() &&
        playerContext.physics.usingCBPC.load() == cbpc;
    if (!retryingCompletedHandoff && !SetOwner(cbpc, true)) {
        const bool newlyQueued = pendingQuickAction.exchange(action) != action;
        if (newlyQueued || pendingQuickActionUntilMs.load() == 0)
            pendingQuickActionUntilMs.store(NowMs() + 15000);
        activeManualPhysicsTest.store(-1);
        manualPhysicsTestUntilMs.store(0);
        if (newlyQueued)
            Record(fmt::format("{} physics test queued; waiting for script execution or the physics handoff",
                cbpc ? "Erect" : "Soft"));
        return;
    }
    if (ownershipController.Read().pending) {
        const bool newlyQueued = pendingQuickAction.exchange(action) != action;
        if (newlyQueued || pendingQuickActionUntilMs.load() == 0)
            pendingQuickActionUntilMs.store(NowMs() + 15000);
        activeManualPhysicsTest.store(-1);
        manualPhysicsTestUntilMs.store(0);
        if (newlyQueued)
            Record(fmt::format("{} physics test handoff queued; waiting for completion",
                cbpc ? "Erect" : "Soft"));
        return;
    }
    pendingQuickAction.store(-1);
    pendingQuickActionUntilMs.store(0);
    activeManualPhysicsTest.store(cbpc ? 1 : 0);
    // Start the visible test period after the Papyrus handoff completes. On a
    // busy new game that handoff can take several seconds, so using the time
    // captured before SetOwner made the advertised ten-second test much shorter.
    const auto testStartedMs = NowMs();
    manualPhysicsTestUntilMs.store(testStartedMs + 10000);
    if (!cbpc) {
        playerContext.recovery.softConfirmationDueMs.store(testStartedMs + 250);
        RequestSoftRecovery("the soft physics test", true, true);
    }
    Record(fmt::format("{} physics test active for 10 seconds",
        cbpc ? "Erect" : "Soft"));
    CaptureState(cbpc ? "manual erect test" : "manual soft test");
}

void RepairPhysics() {
    const bool retryingQueuedRepair = pendingQuickAction.load() == 2;
    manualPhysicsTestUntilMs.store(0);
    activeManualPhysicsTest.store(-1);
    ResetPositionRecovery();
    playerContext.physics.retryAfterMs.store(0);
    playerContext.position.appliedBend.store(-1);
    if (!retryingQueuedRepair) Record("Physics repair requested");
    if (!PapyrusReadyForDispatch()) {
        const bool newlyQueued = pendingQuickAction.exchange(2) != 2;
        if (newlyQueued || pendingQuickActionUntilMs.load() == 0)
            pendingQuickActionUntilMs.store(NowMs() + 15000);
        if (newlyQueued)
            Record(fmt::format("Repair queued; waiting for script execution ({})", PapyrusStatusText()));
        return;
    }
    const bool completedQueuedRepair = retryingQueuedRepair &&
        !ownershipController.Read().pending && playerContext.physics.known.load() &&
        NowMs() >= playerContext.physics.retryAfterMs.load();
    if (!completedQueuedRepair)
        Evaluate(true);
    if (ownershipController.Read().pending || !playerContext.physics.known.load() ||
        NowMs() < playerContext.physics.retryAfterMs.load()) {
        const bool newlyQueued = pendingQuickAction.exchange(2) != 2;
        if (newlyQueued || pendingQuickActionUntilMs.load() == 0)
            pendingQuickActionUntilMs.store(NowMs() + 15000);
        if (newlyQueued)
            Record("Repair is waiting for a usable player physics state");
        return;
    }
    pendingQuickAction.store(-1);
    pendingQuickActionUntilMs.store(0);
    const auto repairedAt = NowMs();
    playerContext.recovery.postSwitchVerificationDueMs.store(repairedAt + 1000);
    playerContext.recovery.postSwitchVerificationUntilMs.store(repairedAt + 11000);
    if (!playerContext.physics.usingCBPC.load()) {
        RequestSoftRecovery("a manual repair", true, true);
    }
    Record("Repair applied; final handoff check queued");
    RefreshDiagnostics();
    CaptureState("manual repair");
}

void ProcessPendingQuickAction() {
    const int action = pendingQuickAction.load();
    if (action < 0) return;
    const auto now = NowMs();
    if (now >= pendingQuickActionUntilMs.load()) {
        pendingQuickAction.store(-1);
        pendingQuickActionUntilMs.store(0);
        const auto* reason = SPS::Runtime::PapyrusWaitReason(papyrusDispatchAllowedAfterMs.load(), now);
        Record(fmt::format("SPS-020: Requested quick fix timed out ({})",
            reason ? reason : "physics handoff incomplete"), true);
        return;
    }
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    if (action != 2 && (!copy.enabled || AnySceneHasPriority(copy) || ActiveAPIRequest())) {
        // A queued test must not re-request its owner on every tick after a
        // scene/API request has superseded it.
        pendingQuickAction.store(-1);
        pendingQuickActionUntilMs.store(0);
        activeManualPhysicsTest.store(-1);
        manualPhysicsTestUntilMs.store(0);
        Record("Queued physics test cancelled because another control source has priority");
        return;
    }
    if (!PapyrusReadyForDispatch()) return;

    // Leave the action marked as pending during the attempt so a failure keeps
    // the original 15-second deadline instead of extending it forever.
    if (action == 2)
        RepairPhysics();
    else
        TestPhysicsState(action == 1);
}

// ---------------------------------------------------------------------------
// Menu. The control panel (frame, Dashboard, theme and widgets) lives in
// src/menu. The pages below still draw themselves and move there one at a time:
//   Erection - when SPS switches to erect physics and how fast.
//   Angles   - where the shaft points.
//   Scenes   - what happens during SexLab and OStim scenes.
//   NPCs     - which NPCs get full SPS physics.
//   Help     - setup check, tests, support report and technical details.
// They read and write the panel's draft, so an edit is applied and saved once,
// when the control is let go.
// ---------------------------------------------------------------------------
namespace Menu {

using ImGuiMCP::ImVec2;
using ImGuiMCP::ImVec4;

const ImVec4 kAccent(0.45F, 0.80F, 1.0F, 1.0F);
const ImVec4 kGood(0.40F, 0.90F, 0.50F, 1.0F);
const ImVec4 kWarn(1.0F, 0.78F, 0.25F, 1.0F);
const ImVec4 kBad(1.0F, 0.42F, 0.38F, 1.0F);
const ImVec4 kMuted(0.64F, 0.66F, 0.70F, 1.0F);

const ImVec4& LevelColor(int level) {
    return level >= 2 ? kGood : level == 1 ? kWarn : kBad;
}

void Title(const char* title, const std::string& subtitle) {
    ImGuiMCP::SetWindowFontScale(1.35F);
    ImGuiMCP::TextColored(kAccent, "%s", title);
    ImGuiMCP::SetWindowFontScale(1.0F);
    if (!subtitle.empty()) {
        ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, kMuted);
        ImGuiMCP::TextWrapped("%s", subtitle.c_str());
        ImGuiMCP::PopStyleColor();
    }
    ImGuiMCP::Spacing();
}

void Note(const std::string& text) {
    ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, kMuted);
    ImGuiMCP::TextWrapped("%s", text.c_str());
    ImGuiMCP::PopStyleColor();
}

void Warn(const std::string& text) {
    ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, kWarn);
    ImGuiMCP::TextWrapped("%s", text.c_str());
    ImGuiMCP::PopStyleColor();
}

void Error(const std::string& text) {
    ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_Text, kBad);
    ImGuiMCP::TextWrapped("%s", text.c_str());
    ImGuiMCP::PopStyleColor();
}

// A rounded, lightly shaded panel that grows to fit its content. EndCard must
// always follow BeginCard, whatever BeginCard returned.
void BeginCard(const char* id) {
    ImGuiMCP::PushStyleColor(ImGuiMCP::ImGuiCol_ChildBg, ImVec4(1.0F, 1.0F, 1.0F, 0.035F));
    ImGuiMCP::PushStyleVar(ImGuiMCP::ImGuiStyleVar_ChildRounding, 6.0F);
    (void)ImGuiMCP::BeginChild(id, ImVec2(0.0F, 0.0F),
        ImGuiMCP::ImGuiChildFlags_Border | ImGuiMCP::ImGuiChildFlags_AutoResizeY |
        ImGuiMCP::ImGuiChildFlags_AlwaysUseWindowPadding);
}

void EndCard() {
    ImGuiMCP::EndChild();
    ImGuiMCP::PopStyleVar();
    ImGuiMCP::PopStyleColor();
    ImGuiMCP::Spacing();
}

// Two-column layout: label on the left, control on the right.
bool BeginRows(const char* id) {
    if (!ImGuiMCP::BeginTable(id, 2, ImGuiMCP::ImGuiTableFlags_SizingStretchProp)) return false;
    ImGuiMCP::TableSetupColumn("label", 0, 0.40F);
    ImGuiMCP::TableSetupColumn("control", 0, 0.60F);
    return true;
}

void EndRows() { ImGuiMCP::EndTable(); }

// Starts a row and leaves the cursor in the control column at full width.
void Row(const char* label, const char* tip = nullptr) {
    ImGuiMCP::TableNextRow();
    ImGuiMCP::TableSetColumnIndex(0);
    ImGuiMCP::AlignTextToFramePadding();
    ImGuiMCP::Text("%s", label);
    if (tip && tip[0] != '\0') {
        ImGuiMCP::SameLine();
        ImGuiMCP::TextDisabled("(?)");
        if (ImGuiMCP::IsItemHovered()) ImGuiMCP::SetTooltip("%s", tip);
    }
    ImGuiMCP::TableSetColumnIndex(1);
    ImGuiMCP::SetNextItemWidth(-1.0F);
}

// A read-only row with a coloured value. level: 2 good, 1 waiting/optional, 0 problem.
void StatusRow(const char* label, const std::string& value, int level) {
    ImGuiMCP::TableNextRow();
    ImGuiMCP::TableSetColumnIndex(0);
    ImGuiMCP::TextColored(kMuted, "%s", label);
    ImGuiMCP::TableSetColumnIndex(1);
    ImGuiMCP::TextColored(LevelColor(level), "%s", value.c_str());
}

}  // namespace Menu

std::string SceneRoleText() {
    const auto& scenes = sceneController.State();
    if (scenes.ostim.active.load())
        return scenes.ostim.roleValid.load() ? fmt::format("OStim: {}", OStimRoleName(scenes.ostim.role.load())) :
            std::string("OStim running - checking the role");
    if (scenes.sexLab.active.load())
        return scenes.sexLab.roleValid.load() ? fmt::format("SexLab: {}", SexLabRoleName(scenes.sexLab.role.load())) :
            std::string("SexLab running - checking the role");
    return "No scene running";
}

int SceneRoleLevel() {
    const auto& scenes = sceneController.State();
    if (scenes.ostim.active.load()) return scenes.ostim.roleValid.load() ? 2 : 1;
    if (scenes.sexLab.active.load()) return scenes.sexLab.roleValid.load() ? 2 : 1;
    return 2;
}

bool OslArousalWritesReady() {
    return OslArousedLoaded() && !SloArousedLoaded() && !ClassicArousedLoaded();
}

// ---- Erection ---------------------------------------------------------------
void __stdcall RenderErection() {
    Settings copy = SPS::Menu::DraftSettings();
    const auto ownership = ownershipController.Read();
    bool changed = false;
    const bool automatic = copy.mode == 0;

    Menu::Title("Erection", "When SPS switches to erect physics, and how fast the angle moves.");
    if (!automatic)
        Menu::Warn("Physics mode is not Automatic (Dashboard), so arousal is not used. The timing below still applies.");

    SectionHeading("WHEN");
    ImGuiMCP::BeginDisabled(!automatic);
    if (Menu::BeginRows("##sps-erection-when")) {
        Menu::Row("Erect at arousal", "SPS switches to erect physics once arousal reaches this value.");
        if (ImGuiMCP::SliderFloat("##sps-threshold", &copy.threshold, 0, 100, "%.0f")) {
            // Keep the rising start below the erect value, but only while that
            // feature is on; otherwise this would rewrite a hidden value.
            if (copy.arousalBasedErection && copy.threshold <= copy.erectionStartArousal)
                copy.erectionStartArousal = std::max(0.0F, copy.threshold - 1.0F);
            changed = true;
        }
        Menu::Row("Soft return gap", "Arousal must fall this far below the erect value before SPS goes soft again. Widen it if the shaft flickers.");
        changed |= ImGuiMCP::SliderFloat("##sps-hysteresis", &copy.hysteresis, 0, 25, "%.0f");
        Menu::Row("Rise with arousal", "The angle follows arousal from a start value up to the erect value, instead of rising all at once.");
        ImGuiMCP::BeginDisabled(!copy.positionControl);
        changed |= ImGuiMCP::Checkbox("##sps-arousal-based", &copy.arousalBasedErection);
        ImGuiMCP::EndDisabled();
        Menu::Row("Start rising at");
        ImGuiMCP::BeginDisabled(!copy.arousalBasedErection || !copy.positionControl);
        if (ImGuiMCP::SliderFloat("##sps-rise-start", &copy.erectionStartArousal, 0.0F, 99.0F, "%.0f")) {
            if (copy.erectionStartArousal >= copy.threshold)
                copy.threshold = std::min(100.0F, copy.erectionStartArousal + 1.0F);
            changed = true;
        }
        ImGuiMCP::EndDisabled();
        Menu::EndRows();
    }
    ImGuiMCP::EndDisabled();
    const float softBelow = std::max(0.0F, copy.threshold - copy.hysteresis);
    if (automatic) {
        Menu::Note(copy.arousalBasedErection && copy.positionControl ?
            fmt::format("Rises between {:.0f} and {:.0f} arousal, soft again below {:.0f}.",
                copy.erectionStartArousal, copy.threshold, softBelow) :
            fmt::format("Erect at {:.0f} arousal, soft again below {:.0f}.", copy.threshold, softBelow));
    }

    SectionHeading("HOW FAST");
    if (Menu::BeginRows("##sps-erection-speed")) {
        Menu::Row("Rise time", "Time for the full climb from the lowest to the highest angle.");
        float erectionSeconds = copy.erectionDurationMs / 1000.0F;
        if (ImGuiMCP::SliderFloat("##sps-rise-time", &erectionSeconds, 0.5F, 30.0F, "%.1f s")) {
            copy.erectionDurationMs = static_cast<int>(std::lround(erectionSeconds * 1000.0F));
            // Any duration is a timed rise, so the slider replaces the old toggle.
            copy.gradualErection = true;
            changed = true;
        }
        Menu::Row("Fall time", "Time for the full fall back to the lowest angle.");
        float softeningSeconds = copy.softeningDurationMs / 1000.0F;
        if (ImGuiMCP::SliderFloat("##sps-fall-time", &softeningSeconds, 0.5F, 30.0F, "%.1f s")) {
            copy.softeningDurationMs = static_cast<int>(std::lround(softeningSeconds * 1000.0F));
            copy.gradualErection = true;
            changed = true;
        }
        Menu::EndRows();
    }
    // The graph binds 19 positions (SOSBend-9 to SOSBend9): 18 even steps.
    Menu::Note(fmt::format("18 even steps: about {:.2f} s each going up, {:.2f} s each going down.",
        (copy.erectionDurationMs / 1000.0F) / 18.0F, (copy.softeningDurationMs / 1000.0F) / 18.0F));
    ImGuiMCP::BeginDisabled(!ownership.known || !ownership.usingCBPC);
    if (ImGuiMCP::Button("Preview rise and fall")) {
        const int target = copy.erectBend;
        const int riseMs = copy.erectionDurationMs;
        if (auto* tasks = SKSE::GetTaskInterface())
            tasks->AddTask([target, riseMs] {
                playerContext.position.appliedBend.store(-1);
                StartBendAnimation(0, target, riseMs, false);
            });
        Record("Previewing the angle timing");
    }
    ImGuiMCP::EndDisabled();
    if (!ownership.known || !ownership.usingCBPC) {
        ImGuiMCP::SameLine();
        ImGuiMCP::TextColored(Menu::kMuted, "Available while erect.");
    }

    SectionHeading("REALISTIC TIMING");
    if (Menu::BeginRows("##sps-erection-realistic")) {
        Menu::Row("Realistic timing", "Erections last 5 to 30 game minutes, a different length each time. "
            "When arousal reaches 100 the timer starts, and when it ends arousal goes back to 0.");
        changed |= ImGuiMCP::Checkbox("##sps-realistic", &copy.realisticTiming);
        Menu::EndRows();
    }
    if (copy.realisticTiming) {
        const float scale = GameTimeScale();
        Menu::Note(fmt::format("At your game's time speed: {:.0f} to {:.0f} real seconds.",
            SPS::Controllers::RealisticTiming::RealMs(SPS::Controllers::RealisticTiming::kErection.shortest, scale) / 1000.0,
            SPS::Controllers::RealisticTiming::RealMs(SPS::Controllers::RealisticTiming::kErection.longest, scale) / 1000.0));
        if (!OslArousalWritesReady())
            Menu::Note("Your arousal mod's value cannot be changed by SPS. The shaft still goes soft and rests, but arousal stays as it is.");
    }

    SectionHeading("RANDOM ERECTIONS");
    if (Menu::BeginRows("##sps-erection-random")) {
        Menu::Row("Allow random erections", "Now and then the player becomes erect for a while, whatever the arousal.");
        changed |= ImGuiMCP::Checkbox("##sps-random", &copy.randomErections);
        ImGuiMCP::BeginDisabled(!copy.randomErections);
        Menu::Row("Shortest gap");
        changed |= ImGuiMCP::SliderInt("##sps-random-min", &copy.randomErectionMinMinutes, 1, 120, "%d min");
        Menu::Row("Longest gap");
        changed |= ImGuiMCP::SliderInt("##sps-random-max", &copy.randomErectionMaxMinutes, 1, 240, "%d min");
        ImGuiMCP::BeginDisabled(copy.realisticTiming);
        Menu::Row("Lasts", copy.realisticTiming ? "Realistic timing picks the length." : "How long a random erection lasts.");
        changed |= ImGuiMCP::SliderInt("##sps-random-duration", &copy.randomErectionDurationSeconds, 5, 600, "%d s");
        ImGuiMCP::EndDisabled();
        ImGuiMCP::EndDisabled();
        Menu::EndRows();
    }

    if (changed) SPS::Menu::EditSettings(copy);
}

// ---- Angles -----------------------------------------------------------------
void __stdcall RenderAngles() {
    Settings copy = SPS::Menu::DraftSettings();
    const auto ownership = ownershipController.Read();
    bool changed = false;
    const bool softAngleAvailable = SoftAngleControlAvailable(copy.bendMethod);

    Menu::Title("Angles", "Where the shaft points when soft, when erect and during scenes.");
    if (!copy.positionControl)
        Menu::Warn("Angle control is off (Advanced, below). Physics switching still works.");

    SectionHeading("POSITIONS");
    ImGuiMCP::BeginDisabled(!copy.positionControl);
    if (Menu::BeginRows("##sps-angles")) {
        Menu::Row("Erect angle", "0 points straight out. 20 is the highest position the skeleton offers.");
        changed |= ImGuiMCP::SliderInt("##sps-erect-angle", &copy.erectBend, 0, 20);
        Menu::Row("Soft angle", "0 keeps the normal hanging position.");
        if (softAngleAvailable) {
            // One slider: 0 already means "leave the hanging pose alone". The flag
            // is only written on an edit, so it never lands in the INI unasked.
            int softAngle = copy.flaccidBend;
            if (ImGuiMCP::SliderInt("##sps-soft-angle", &softAngle, 0, 20,
                softAngle == 0 ? "0 (normal hanging)" : "%d")) {
                copy.flaccidBend = softAngle;
                copy.flaccidAngleControl = softAngle > 0;
                changed = true;
            }
        } else {
            ImGuiMCP::AlignTextToFramePadding();
            ImGuiMCP::TextColored(Menu::kMuted, "Needs SOS AE or the SPS pose angle");
        }
        Menu::Row("Own angle in scenes", "Use a different erect angle during SexLab and OStim scenes.");
        const bool sceneAngleChanged = ImGuiMCP::Checkbox("##sps-scene-angle-on", &copy.useSexLabBend);
        changed |= sceneAngleChanged;
        if (sceneAngleChanged && copy.useSexLabBend) copy.sexLabOverride = true;
        Menu::Row("Scene erect angle");
        ImGuiMCP::BeginDisabled(!copy.useSexLabBend);
        changed |= ImGuiMCP::SliderInt("##sps-scene-angle", &copy.sexLabBend, 0, 20);
        ImGuiMCP::EndDisabled();
        Menu::EndRows();
    }
    ImGuiMCP::EndDisabled();
    if (!softAngleAvailable)
        Menu::Note("Legacy SOS and TNG keep their own hanging pose.");

    ImGuiMCP::Spacing();
    ImGuiMCP::BeginDisabled(!copy.positionControl || !ownership.known);
    if (ImGuiMCP::Button("Reapply angle")) {
        ResetPositionRecovery();
        playerContext.position.appliedBend.store(-1);
        if (auto* tasks = SKSE::GetTaskInterface())
            tasks->AddTask([] { ApplyRequestedBend(true, true, false); });
    }
    ImGuiMCP::EndDisabled();
    ImGuiMCP::SameLine();
    ImGuiMCP::TextColored(Menu::kMuted, "Only needed if the angle looks stale.");

    ImGuiMCP::Spacing();
    if (ImGuiMCP::CollapsingHeader("Advanced")) {
        // Everything here has a working default; collapsed so the page stays short.
        if (Menu::BeginRows("##sps-angles-advanced")) {
            Menu::Row("Let SPS control the angle", "Off leaves the angle to SOS, TNG or your other mods. Physics switching still works.");
            changed |= ImGuiMCP::Checkbox("##sps-position-control", &copy.positionControl);
            ImGuiMCP::BeginDisabled(!copy.positionControl);
            // Choice -> Position/Method: 0 stages (1), 1 automatic (2), 2 pose (3).
            // Automatic must not write 3 (the experimental pose angle, which the
            // animation graph overwrites every frame).
            Menu::Row("Method");
            const char* bendMethods[]{ "SOS / TNG animation stages", "Choose automatically (recommended)",
                "SPS pose angle (experimental)" };
            int methodChoice = copy.bendMethod == SPS::Runtime::kBendMethodEvents ? 0 :
                copy.bendMethod == SPS::Runtime::kBendMethodPose ? 2 : 1;
            if (ImGuiMCP::Combo("##sps-method", &methodChoice, bendMethods, 3)) {
                copy.bendMethod = methodChoice == 0 ? SPS::Runtime::kBendMethodEvents :
                    methodChoice == 2 ? SPS::Runtime::kBendMethodPose : SPS::Runtime::kBendMethodAutomatic;
                changed = true;
            }
            Menu::Row("Smooth angle changes");
            changed |= ImGuiMCP::Checkbox("##sps-animate", &copy.animatePosition);
            Menu::Row("Stop repeated bouncing", "Pauses automatic angle repairs for a moment if the angle keeps being reset.");
            changed |= ImGuiMCP::Checkbox("##sps-bounce", &copy.bounceGuard);
            ImGuiMCP::EndDisabled();
            Menu::EndRows();
        }
        if (copy.bendMethod == SPS::Runtime::kBendMethodPose)
            Menu::Warn("Experimental: writes the base bone directly. The SOS/TNG animation usually overwrites it, so the angle may not move.");
        else
            Menu::Note("SOS/TNG animation stages: 19 positions, SOSBend-9 to SOSBend9. Timing and other rarely changed values are in the settings file.");
    }

    if (changed) SPS::Menu::EditSettings(copy);
}

// ---- Scenes -----------------------------------------------------------------
void RenderFutaSection(const SPS::Runtime::ManagedNpcStatus& managed) {
    const bool sosAe = SosAeNativeLoaded();
    const bool sexLab = PluginLoaded({ "SexLab.esm" });
    if (!sosAe && !sexLab) {
        Menu::Note("Needs Schlongs of Skyrim AE or SexLab P+.");
        return;
    }
    if (SPS::Runtime::SexLabClassicLoaded())
        Menu::Note("Classic SexLab has no futa override or sex lookup, so those parts are off. Install SexLab P+ for them.");
    Menu::Note("Shows the schlong and SexLab sex of you and your managed NPCs. Make futa uses SexLab's own futa "
        "override; SPS remembers it in this save and re-applies it if SexLab forgets.");
    std::vector<std::pair<std::uint32_t, std::string>> people{ { SPS::API::kPlayerFormID, "Player" } };
    for (const auto& actor : managed.actors) people.emplace_back(actor.formID, actor.name);
    for (const auto& [formID, name] : people) {
        Menu::BeginCard(fmt::format("##sps-futa-card-{:08X}", formID).c_str());
        ImGuiMCP::TextColored(Menu::kAccent, "%s", name.c_str());
        const auto identity = SPS::Runtime::ReadActorIdentity(formID);
        if (!identity || !identity->known) {
            ImGuiMCP::TextColored(Menu::kMuted, "Reading...");
            Menu::EndCard();
            continue;
        }
        const std::string schlong = !identity->sosRead ? "SOS AE not detected" :
            identity->addon.empty() ? "No schlong" :
            fmt::format("{} (size {})", identity->addon, identity->rank);
        const std::string sex = !identity->sexLabRead ? "SexLab not detected" :
            fmt::format("{}{}", SPS::Runtime::SexLabSexName(identity->sex),
                identity->sex == 2 && identity->baseSex != 2 ? " (forced)" :
                identity->baseSex != identity->sex ?
                    fmt::format(" (base: {})", SPS::Runtime::SexLabSexName(identity->baseSex)) : "");
        if (Menu::BeginRows(fmt::format("##sps-futa-rows-{:08X}", formID).c_str())) {
            Menu::StatusRow("Schlong", schlong, 2);
            Menu::StatusRow("SexLab sex", sex + (identity->rememberedFuta ? ", remembered in this save" : ""), 2);
            Menu::EndRows();
        }
        if (identity->sexLabRead) {
            const bool forced = identity->rememberedFuta || (identity->sex == 2 && identity->baseSex != 2);
            if (SPS::Runtime::FutaEligible(*identity) && identity->sex != 2) {
                if (ImGuiMCP::Button(fmt::format("Make futa in SexLab###sps-futa-{:08X}", formID).c_str()))
                    SPS::Runtime::RequestFuta(formID, true);
            } else if (forced) {
                if (ImGuiMCP::Button(fmt::format("Undo futa###sps-unfuta-{:08X}", formID).c_str()))
                    SPS::Runtime::RequestFuta(formID, false);
            } else if (identity->baseSex != 0 && identity->baseSex != 1) {
                if (identity->sex != 2) {
                    if (ImGuiMCP::Button(fmt::format("Force futa in SexLab###sps-forcefuta-{:08X}", formID).c_str()))
                        SPS::Runtime::RequestFuta(formID, true);
                    Menu::Note(fmt::format("SexLab's base sex for this character is {}. Forcing futa overrides it; creature animations may no longer match.",
                        SPS::Runtime::SexLabSexName(identity->baseSex)));
                }
            } else if (identity->sosRead && identity->addon.empty()) {
                Menu::Note("No futa button: give them a schlong in SOS first.");
            }
        }
        Menu::EndCard();
    }
}

void __stdcall RenderScenes() {
    Settings copy = SPS::Menu::DraftSettings();
    bool changed = false;

    Diagnostics d;
    { std::scoped_lock lock(diagnosticsLock); d = diagnostics; }
    const bool sexLabLoaded = d.sexLabModuleLoaded && d.sexLabPluginLoaded;
    const bool ostimLoaded = d.ostimPluginLoaded;
    const bool ppaLoaded = ::GetModuleHandleW(L"AccuratePenetration.dll") != nullptr;
    const auto& scenes = sceneController.State();

    Menu::Title("Scenes", "What SPS does during SexLab and OStim scenes. Normal gameplay is not affected.");

    Menu::BeginCard("##sps-scenes-status");
    if (Menu::BeginRows("##sps-scenes-status-rows")) {
        Menu::StatusRow("SexLab", sexLabLoaded ? (scenes.sexLab.connected.load() ? "Ready" : "Still loading") :
            "Not installed (optional)", sexLabLoaded ? (scenes.sexLab.connected.load() ? 2 : 1) : 1);
        Menu::StatusRow("OStim", ostimLoaded ? (d.ostimRoleBridgePresent ? "Ready" : "SPS OStim bridge missing") :
            "Not installed (optional)", ostimLoaded ? (d.ostimRoleBridgePresent ? 2 : 0) : 1);
        Menu::StatusRow("PPA", ppaLoaded ? (PPAOwnsPosition() ? "Lining up the current scene" : "Ready") :
            "Not installed (optional)", ppaLoaded ? 2 : 1);
        Menu::StatusRow("Current role", SceneRoleText(), SceneRoleLevel());
        Menu::EndRows();
    }
    Menu::EndCard();
    if (ostimLoaded && !d.ostimRoleBridgePresent)
        Menu::Error("OStim is installed, but the optional SPS OStim bridge is missing. Rerun the SPS installer and tick OStim.");

    SectionHeading("FRAMEWORKS");
    if (Menu::BeginRows("##sps-scenes-frameworks")) {
        Menu::Row("Manage SexLab scenes");
        changed |= ImGuiMCP::Checkbox("##sps-sexlab", &copy.sexLabOverride);
        Menu::Row("Follow the SexLab role", "Erect when the player's penis is used, the receiving choice below otherwise.");
        ImGuiMCP::BeginDisabled(!copy.sexLabOverride);
        changed |= ImGuiMCP::Checkbox("##sps-sexlab-role", &copy.sexLabRoleSwitching);
        ImGuiMCP::EndDisabled();
        Menu::Row("Manage OStim scenes");
        changed |= ImGuiMCP::Checkbox("##sps-ostim", &copy.ostimOverride);
        Menu::Row("Follow the OStim role", "Erect when the player's penis is used, the receiving choice below otherwise.");
        ImGuiMCP::BeginDisabled(!copy.ostimOverride);
        changed |= ImGuiMCP::Checkbox("##sps-ostim-role", &copy.ostimRoleSwitching);
        ImGuiMCP::EndDisabled();
        Menu::EndRows();
    }

    SectionHeading("WHEN RECEIVING");
    const bool anyRoleSwitching = (copy.sexLabOverride && copy.sexLabRoleSwitching) ||
        (copy.ostimOverride && copy.ostimRoleSwitching);
    if (Menu::BeginRows("##sps-scenes-receiving")) {
        Menu::Row("Receiving / bottom", "What happens when the player is not the one using their penis.");
        ImGuiMCP::BeginDisabled(!anyRoleSwitching);
        const char* bottomBehaviors[]{
            "Keep the state from before the scene (recommended)",
            "Follow live arousal",
            "Always stay soft (SMP)",
            "Always stay erect (CBPC)"
        };
        changed |= ImGuiMCP::Combo("##sps-bottom", &copy.sexLabBottomBehavior, bottomBehaviors, 4);
        ImGuiMCP::EndDisabled();
        Menu::EndRows();
    }
    Menu::Note("When the player's penis is used, SPS always uses erect physics. The scene angle is on the Angles page.");
    if (ppaLoaded)
        Menu::Note("PPA lines up the live angle during its scenes; SPS only decides soft or erect.");

    SectionHeading("SEXLAB FUTA");
    RenderFutaSection(SPS::Runtime::ReadManagedNpcStatus());

    if (changed) SPS::Menu::EditSettings(copy);
}

// ---- NPCs -------------------------------------------------------------------
void __stdcall RenderNPCs() {
    Settings copy = SPS::Menu::DraftSettings();
    bool changed = false;

    Menu::Title("NPCs", "Pick NPCs for full SPS physics. Everyone else keeps their arousal mod's behaviour.");
    if (!copy.enabled)
        Menu::Warn("SPS is turned off on the Dashboard, so NPC control is off.");

    const auto managed = SPS::Runtime::ReadManagedNpcStatus();
    // Registry access is game-thread-only: the menu queues an intent by FormID.
    const auto queueAdd = [](std::uint32_t formID) {
        if (auto* tasks = SKSE::GetTaskInterface())
            tasks->AddTask([formID] {
                if (!SPS::Runtime::QueueManagedNpcAdd(formID))
                    Record(fmt::format("Could not queue managed NPC {:08X}", formID), true);
            });
    };
    const auto queueRemove = [](std::uint32_t formID) {
        if (auto* tasks = SKSE::GetTaskInterface())
            tasks->AddTask([formID] { SPS::Runtime::QueueManagedNpcRemove(formID); });
    };

    if (Menu::BeginRows("##sps-npcs-main")) {
        Menu::Row("Managed NPCs", "A managed NPC switches soft or erect from its own arousal, goes erect when its penis is used in a scene, and is remembered in this save.");
        changed |= ImGuiMCP::Checkbox("##sps-managed", &copy.managedNpcEnabled);
        Menu::Row("Allow up to 8", "The default limit is 1. Each managed NPC runs its own physics handoffs.");
        ImGuiMCP::BeginDisabled(!copy.managedNpcEnabled);
        changed |= ImGuiMCP::Checkbox("##sps-managed-eight", &copy.managedNpcUpToEight);
        ImGuiMCP::EndDisabled();
        Menu::EndRows();
    }
    if (copy.managedNpcUpToEight)
        Menu::Warn("Several managed NPCs at once can cost frame rate and script time, especially in busy scenes. Not tested with more than two.");
    else if (managed.actors.size() > managed.capacity)
        Menu::Warn(fmt::format("{} NPCs are managed but the limit is {}. Remove the extras; none can be added until you do.",
            managed.actors.size(), managed.capacity));

    SectionHeading(fmt::format("MANAGED  {} / {}", managed.actors.size(), managed.capacity).c_str());
    if (managed.actors.empty())
        Menu::Note("No NPC is managed yet. Pick one from Nearby below, or look at one and press Add NPC in crosshair.");

    struct ManagedSliderState { float value{ 0.0F }; bool editing{ false }; };
    static std::unordered_map<std::uint32_t, ManagedSliderState> managedSliders;
    std::erase_if(managedSliders, [&managed](const auto& item) {
        return std::none_of(managed.actors.begin(), managed.actors.end(),
            [formID = item.first](const auto& actor) { return actor.formID == formID; });
    });
    const bool oslReady = OslArousalWritesReady();
    for (const auto& actor : managed.actors) {
        Menu::BeginCard(fmt::format("##sps-npc-card-{:08X}", actor.formID).c_str());
        ImGuiMCP::TextColored(Menu::kAccent, "%s", actor.name.c_str());
        ImGuiMCP::SameLine();
        ImGuiMCP::TextColored(Menu::kMuted, "%s", actor.physics.c_str());
        ImGuiMCP::SameLine();
        if (ImGuiMCP::SmallButton(fmt::format("Remove###sps-managed-remove-{:08X}", actor.formID).c_str()))
            queueRemove(actor.formID);
        if (Menu::BeginRows(fmt::format("##sps-npc-rows-{:08X}", actor.formID).c_str())) {
            Menu::Row("Arousal", oslReady ? "Drag to set arousal. Applied when you let go." : nullptr);
            if (oslReady) {
                auto& slider = managedSliders[actor.formID];
                if (!slider.editing && actor.arousal) slider.value = *actor.arousal;
                if (ImGuiMCP::SliderFloat(fmt::format("##sps-managed-arousal-{:08X}", actor.formID).c_str(),
                        &slider.value, 0.0F, 100.0F, "%.0f"))
                    slider.editing = true;
                if (ImGuiMCP::IsItemDeactivatedAfterEdit()) {
                    const auto formID = actor.formID;
                    const auto value = slider.value;
                    if (auto* tasks = SKSE::GetTaskInterface()) {
                        tasks->AddTask([formID, value] {
                            if (!SPS::Runtime::QueueManagedNpcArousalWrite(formID, value))
                                Record(fmt::format("Could not queue an OSL arousal write for managed NPC {:08X}", formID), true);
                        });
                    }
                    slider.editing = false;
                }
            } else {
                const auto text = actor.arousal ? fmt::format("{:.0f} / 100", *actor.arousal) : std::string("Waiting...");
                ImGuiMCP::ProgressBar(actor.arousal ? *actor.arousal / 100.0F : 0.0F, Menu::ImVec2(-1.0F, 0.0F), text.c_str());
            }
            Menu::EndRows();
        }
        // This NPC's own settings, separate from the player's. A local copy is
        // kept while dragging; the file is written when the control is released.
        if (ImGuiMCP::CollapsingHeader(fmt::format("Settings###sps-managed-opt-{:08X}", actor.formID).c_str())) {
            struct OptionState { SPS::Runtime::ManagedNpcOptions value; bool editing{ false }; };
            static std::unordered_map<std::uint32_t, OptionState> optionStates;
            auto& state = optionStates[actor.formID];
            if (!state.editing) state.value = actor.options;
            auto& o = state.value;
            bool edited = false, released = false;
            const auto track = [&](bool changedNow) {
                edited |= changedNow;
                released |= ImGuiMCP::IsItemDeactivatedAfterEdit();
            };
            if (Menu::BeginRows(fmt::format("##sps-npc-opt-rows-{:08X}", actor.formID).c_str())) {
                Menu::Row("Erect at arousal");
                track(ImGuiMCP::SliderFloat(fmt::format("##sps-o-at-{:08X}", actor.formID).c_str(),
                    &o.erectAt, 0.0F, 100.0F, "%.0f"));
                Menu::Row("Erect angle");
                track(ImGuiMCP::SliderInt(fmt::format("##sps-o-ang-{:08X}", actor.formID).c_str(), &o.angle, 1, 20));
                Menu::Row("Rise with arousal");
                if (ImGuiMCP::Checkbox(fmt::format("##sps-o-follow-{:08X}", actor.formID).c_str(), &o.followArousal)) {
                    edited = true;
                    released = true;
                }
                Menu::Row("Rise time");
                track(ImGuiMCP::SliderInt(fmt::format("##sps-o-rise-{:08X}", actor.formID).c_str(), &o.riseSeconds, 1, 30, "%d s"));
                Menu::Row("Fall time");
                track(ImGuiMCP::SliderInt(fmt::format("##sps-o-fall-{:08X}", actor.formID).c_str(), &o.fallSeconds, 1, 30, "%d s"));
                Menu::EndRows();
            }
            if (edited) state.editing = !released;
            if (edited || released) {
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    const auto formID = actor.formID;
                    const auto value = o;
                    const bool save = released;
                    tasks->AddTask([formID, value, save] { SPS::Runtime::SetManagedNpcOptions(formID, value, save); });
                }
            }
        }
        Menu::EndCard();
    }
    if (!managed.rejection.empty())
        Menu::Warn(fmt::format("Could not do that: {}", managed.rejection));

    if (ImGuiMCP::Button("Add NPC in crosshair")) {
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([] {
                const auto target = SPS::Runtime::ResolveManagedNpcTarget();
                if (!target) Record("No NPC in the crosshair to manage", true);
                else if (!SPS::Runtime::QueueManagedNpcAdd(target))
                    Record(fmt::format("Could not queue managed NPC {:08X}", target), true);
            });
        }
    }
    ImGuiMCP::SameLine();
    ImGuiMCP::BeginDisabled(managed.actors.empty());
    if (ImGuiMCP::Button("Remove all"))
        for (const auto& actor : managed.actors) queueRemove(actor.formID);
    ImGuiMCP::EndDisabled();

    SectionHeading("NEARBY");
    const bool atLimit = managed.actors.size() >= managed.capacity;
    if (!copy.managedNpcEnabled || !copy.enabled)
        Menu::Note("Turn on Managed NPCs to see who is nearby.");
    else if (managed.nearby.empty())
        Menu::Note("Nobody in range. Move closer to the NPC you want.");
    else if (ImGuiMCP::BeginTable("##sps-nearby", 3,
            ImGuiMCP::ImGuiTableFlags_SizingStretchProp | ImGuiMCP::ImGuiTableFlags_RowBg)) {
        ImGuiMCP::TableSetupColumn("name", 0, 0.55F);
        ImGuiMCP::TableSetupColumn("distance", 0, 0.15F);
        ImGuiMCP::TableSetupColumn("action", 0, 0.30F);
        for (const auto& candidate : managed.nearby) {
            ImGuiMCP::TableNextRow();
            ImGuiMCP::TableSetColumnIndex(0);
            ImGuiMCP::AlignTextToFramePadding();
            ImGuiMCP::Text("%s", candidate.name.c_str());
            ImGuiMCP::TableSetColumnIndex(1);
            ImGuiMCP::AlignTextToFramePadding();
            ImGuiMCP::TextColored(Menu::kMuted, "%.0f m", candidate.distance / 70.0F);  // ~70 units per metre
            ImGuiMCP::TableSetColumnIndex(2);
            if (candidate.managed) {
                ImGuiMCP::AlignTextToFramePadding();
                ImGuiMCP::TextColored(Menu::kGood, "Managed");
            } else if (!candidate.unavailable.empty()) {
                ImGuiMCP::AlignTextToFramePadding();
                ImGuiMCP::TextColored(Menu::kMuted, "%s", candidate.unavailable.c_str());
            } else {
                ImGuiMCP::BeginDisabled(atLimit);
                if (ImGuiMCP::SmallButton(fmt::format("Manage###sps-managed-add-{:08X}", candidate.formID).c_str()))
                    queueAdd(candidate.formID);
                ImGuiMCP::EndDisabled();
            }
        }
        ImGuiMCP::EndTable();
    }
    if (atLimit && !managed.nearby.empty() && copy.managedNpcEnabled)
        Menu::Warn(fmt::format("Limit reached ({}). Remove one to manage another.", managed.capacity));

    // Kept outside the collapsible section so the safety rule always applies.
    if (!copy.basicNpcProviderSosDisabled && copy.basicNpcEnabled) { copy.basicNpcEnabled = false; changed = true; }

    ImGuiMCP::Spacing();
    if (ImGuiMCP::CollapsingHeader("Other NPCs (simple poses)")) {
        Menu::Note("Poses other nearby NPCs soft or erect from their arousal, without switching their physics. "
            "Turn off Enable SOS in OSL Aroused first so the two do not fight.");
        if (Menu::BeginRows("##sps-basic-rows")) {
            Menu::Row("OSL's SOS control is off", "Confirms you turned off Enable SOS in OSL Aroused.");
            changed |= ImGuiMCP::Checkbox("##sps-basic-confirm", &copy.basicNpcProviderSosDisabled);
            Menu::Row("Pose other NPCs", "NPCs wait during scenes. Turning this off leaves their last pose.");
            ImGuiMCP::BeginDisabled(!copy.basicNpcProviderSosDisabled);
            changed |= ImGuiMCP::Checkbox("##sps-basic", &copy.basicNpcEnabled);
            ImGuiMCP::EndDisabled();
            Menu::EndRows();
        }
        const auto npc = SPS::Runtime::ReadBasicNpcStatus();
        Menu::Note(fmt::format("{}  -  nearby: {} / {}", npc.state, npc.tracked,
            SPS::Controllers::BasicNpcPool::kCapacity));

        ImGuiMCP::BeginDisabled(!oslReady);
        struct SliderState { float value{ 0.0F }; bool editing{ false }; };
        static std::unordered_map<std::uint32_t, SliderState> npcSliders;
        std::erase_if(npcSliders, [&npc](const auto& item) {
            return std::none_of(npc.actors.begin(), npc.actors.end(),
                [formID = item.first](const auto& actor) { return actor.formID == formID; });
        });
        if (!oslReady) npcSliders.clear();
        if (!npc.actors.empty() && Menu::BeginRows("##sps-basic-arousal")) {
            for (const auto& actor : npc.actors) {
                auto& slider = npcSliders[actor.formID];
                if (!slider.editing && actor.arousal) slider.value = *actor.arousal;
                Menu::Row(actor.name.c_str());
                if (ImGuiMCP::SliderFloat(fmt::format("##OSL NPC arousal {:08X}", actor.formID).c_str(),
                        &slider.value, 0.0F, 100.0F, "%.0f"))
                    slider.editing = true;
                if (ImGuiMCP::IsItemDeactivatedAfterEdit()) {
                    // The basic NPC pool is game-thread-only: queue the write by ID.
                    const auto formID = actor.formID;
                    const auto value = slider.value;
                    if (auto* tasks = SKSE::GetTaskInterface()) {
                        tasks->AddTask([formID, value] {
                            if (!SPS::Runtime::QueueBasicNpcOslArousalWrite(formID, value,
                                    papyrusDispatchAllowedAfterMs.load()))
                                Record(fmt::format("Could not queue an OSL arousal write for NPC {:08X}", formID), true);
                        });
                    }
                    slider.editing = false;
                }
            }
            Menu::EndRows();
        }
        ImGuiMCP::EndDisabled();
        if (!oslReady) Menu::Note("Arousal test sliders need OSL Aroused, with no other arousal mod taking priority.");
        else if (npc.actors.empty()) Menu::Note("No eligible NPC nearby yet.");
    }

    if (ImGuiMCP::CollapsingHeader("Technical details##sps-npcs")) {
        const auto npc = SPS::Runtime::ReadBasicNpcStatus();
        Menu::Note(fmt::format("Managed NPCs: {} (limit {})", managed.state, managed.capacity));
        if (!managed.actors.empty())
            Menu::Note(fmt::format("Commands sent: {} physics changes, {} poses applied, {} deferred, {} failed, {} blocked. "
                "These count commands, so check the NPC in game for visible motion.",
                managed.switched, managed.applied, managed.deferred, managed.failed, managed.blocked));
        Menu::Note(fmt::format("Simple poses: waiting {}, in scenes {}, pending {}; {} completed, {} scene deferrals, "
            "{} failed or expired, {} waiting for a bridge or free slot.",
            npc.waiting, npc.inScene, npc.pending, npc.completed, npc.deferred, npc.failed, npc.blocked));
    }

    if (changed) SPS::Menu::EditSettings(copy);
}

// ---- Help -------------------------------------------------------------------
void __stdcall RenderHelp() {
    Diagnostics d;
    { std::scoped_lock lock(diagnosticsLock); d = diagnostics; }
    Settings copy = SPS::Menu::DraftSettings();
    bool changed = false;
    const auto ownership = ownershipController.Read();
    const auto position = positionController.Read();
    const bool coreReady = CoreReady(d, copy);

    Menu::Title("Help", "Check the setup, test each physics state, and make a report if something still goes wrong.");

    // ---- Setup check
    Menu::BeginCard("##sps-help-setup");
    if (Menu::BeginRows("##sps-help-setup-rows")) {
        Menu::StatusRow("Setup", d.checkedAtMs == 0 ? "Not checked yet" :
            (coreReady ? "Everything looks good" : "Something needs attention"),
            d.checkedAtMs == 0 ? 1 : (coreReady ? 2 : 0));
        Menu::EndRows();
    }
    const auto suggestions = SuggestedFixes(d);
    if (!(suggestions.size() == 1 && suggestions.front().first == "SPS-000")) {
        for (const auto& item : suggestions) {
            ImGuiMCP::Bullet();
            ImGuiMCP::TextWrapped("%s", item.second.c_str());
        }
    }
    const auto activity = activityLog.Read();
    if (!activity.lastError.empty())
        Menu::Error(fmt::format("Most recent problem: {}", activity.lastError));
    if (ImGuiMCP::SmallButton("Check setup again"))
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask(RefreshDiagnostics);
    Menu::EndCard();
    if (OslArousedLoaded())
        Menu::Warn("OSL Aroused 2.9.2+: turn off Enable SOS so OSL does not fight SPS for the player's angle.");
    else if (SloArousedLoaded())
        Menu::Warn("SLO Aroused NG: turn off Use SOS so SLO does not fight SPS for the player's angle.");
    else if (d.classicArousedPluginLoaded)
        Menu::Warn("SexLab Aroused Redux: turn off Enable SOS so Redux does not fight SPS for the player's angle.");
    if (d.sosPhysicsManagerLoaded)
        Menu::Error("SOS Physics Manager is enabled. Disable it: it controls the same schlong physics as SPS.");
    if (d.gpuSmpPhysicsLoaded)
        Menu::Warn("GPU SMP Physics NG is loaded. If SMP is not proven on the shaft, open its menu and keep the schlong XML files with hdtSMP64.");
    if (d.physicsEditorLoaded)
        Menu::Warn("Physics Editor is installed. Disable its schlong controls if SPS changes unexpectedly.");
    if (d.autoPhysicsResetLoaded)
        Menu::Warn("Auto Physics Reset is running. Turn off its load, cell or scene resets if the state changes unexpectedly.");

    // ---- Test and repair
    SectionHeading("TEST AND REPAIR");
    if (ImGuiMCP::Button("Test soft (10 s)"))
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] { TestPhysicsState(false); });
    ImGuiMCP::SameLine();
    if (ImGuiMCP::Button("Test erect (10 s)"))
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] { TestPhysicsState(true); });
    ImGuiMCP::SameLine();
    if (ImGuiMCP::Button("Repair physics"))
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask(RepairPhysics);
    const int queuedAction = pendingQuickAction.load();
    if (queuedAction >= 0) {
        const char* queuedName = queuedAction == 0 ? "soft test" : (queuedAction == 1 ? "erect test" : "repair");
        Menu::Warn(fmt::format("Waiting for the game to run the {}...", queuedName));
    } else if (activeManualPhysicsTest.load() >= 0 && NowMs() < manualPhysicsTestUntilMs.load()) {
        const auto remaining = std::max<std::int64_t>(0, manualPhysicsTestUntilMs.load() - NowMs());
        ImGuiMCP::TextColored(Menu::kGood, "%s test running (%lld s left)",
            activeManualPhysicsTest.load() == 1 ? "Erect" : "Soft", (remaining + 999) / 1000);
    }
    Menu::Note("A test forces one state for 10 seconds, then normal control resumes. Repair reapplies the state SPS expects.");
    if (position.automaticSuspended) {
        Menu::Warn("Angle repair paused after repeated failures.");
        if (ImGuiMCP::SmallButton("Try angle repair again")) {
            ResetPositionRecovery();
            playerContext.position.appliedBend.store(-1);
        }
    }

    // ---- Support report
    SectionHeading("SUPPORT REPORT");
    Menu::Note("For a problem you can repeat: start recording, close the menu, make it happen, then come back and save the report.");
    if (DebugCaptureActive()) {
        const auto remaining = std::max<std::int64_t>(0, debugCaptureUntilMs.load() - NowMs());
        Menu::Warn(fmt::format("Recording... make the problem happen now ({} s left)", (remaining + 999) / 1000));
    } else if (ImGuiMCP::Button("Record 30 seconds")) {
        StartDebugCapture();
    }
    if (!DebugCaptureActive()) ImGuiMCP::SameLine();
    if (ImGuiMCP::Button("Copy report")) {
        const auto report = BuildReport();
        ImGuiMCP::SetClipboardText(report.c_str());
        Record("Diagnostic report copied to the clipboard");
    }
    ImGuiMCP::SameLine();
    if (ImGuiMCP::Button("Save report")) {
        if (WriteTextFile(kReport, BuildReport()))
            Record(fmt::format("Diagnostic report saved to {}", kReport));
        else
            Record("SPS-012: Could not save the diagnostic report file", true);
    }
    Menu::Note("The report has SPS settings, detected mods and file names. It does not include your Windows user name, save name or full paths.");

    // ---- Settings file
    SectionHeading("SETTINGS FILE");
    if (ImGuiMCP::Button("Open settings file")) OpenSettingsFile();
    ImGuiMCP::SameLine();
    // Queued so it runs in order with an edit that is still being saved.
    if (ImGuiMCP::Button("Reload settings"))
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask(ReloadSettingsFromDisk);
    ImGuiMCP::SameLine();
    if (ImGuiMCP::Button("Restore recommended")) { UseRecommendedSettings(copy); changed = true; }
    Menu::Note("Rarely changed values live only in the file; Reload applies your edits without restarting. "
        "Restore recommended changes SPS settings only.");

    // ---- Details, closed by default
    ImGuiMCP::Spacing();
    if (ImGuiMCP::CollapsingHeader("Recovery options")) {
        if (Menu::BeginRows("##sps-help-recovery")) {
            Menu::Row("Refresh physics after loading", "Recommended. Rebuilds the soft physics a few seconds after a save loads.");
            changed |= ImGuiMCP::Checkbox("##sps-reset-load", &copy.resetSMPAfterLoad);
            Menu::Row("Refresh after outfit changes", "Recommended. Reconnects physics after armour or the schlong changes.");
            changed |= ImGuiMCP::Checkbox("##sps-equip-recovery", &copy.equipmentChangeRecovery);
            Menu::EndRows();
        }
    }

    if (ImGuiMCP::CollapsingHeader("Detected components")) {
        if (Menu::BeginRows("##sps-help-components")) {
            const auto providerName = ArousalProviderName();
            if (copy.mode != 0 && (!d.oslModuleLoaded || !d.oslPluginLoaded))
                Menu::StatusRow("Arousal mod", "Not installed - not needed in this mode", 2);
            else
                Menu::StatusRow("Arousal mod", d.oslModuleLoaded && d.oslPluginLoaded ?
                    (arousalController.Connected() ? fmt::format("{} - ready", providerName) : fmt::format("{} - still checking", providerName)) :
                    std::string("Missing"), d.oslModuleLoaded && d.oslPluginLoaded ? (arousalController.Connected() ? 2 : 1) : 0);
            // "Commands accepted": neither engine can be read back, so never "ready".
            Menu::StatusRow("Soft physics", !d.fsmpModuleLoaded ? "Faster HDT-SMP is missing" :
                (!d.fsmpActorApiAvailable ? "FSMP is too old - update to 4.0.1+" :
                    (!d.fsmpBridgePresent ? "SPS FSMP bridge is missing - reinstall SPS" :
                        (ownership.smpConnected ? "SMP - in control, commands accepted" : "SMP found - not in control right now"))),
                !d.fsmpModuleLoaded || !d.fsmpActorApiAvailable || !d.fsmpBridgePresent ? 0 : (ownership.smpConnected ? 2 : 1));
            Menu::StatusRow("Erect physics", d.cbpcModuleLoaded ? (ownership.cbpcConnected ? "CBPC - in control, commands accepted" : "CBPC found - not in control right now") :
                "CBPC is missing", d.cbpcModuleLoaded ? (ownership.cbpcConnected ? 2 : 1) : 0);
            if (ownership.smpDriftDetections > 0)
                Menu::StatusRow("SMP drift", fmt::format("Recovered {} time(s); {} of 6 bones had resumed",
                    ownership.smpDriftDetections, ownership.lastDynamicBonesBefore), 1);
            Menu::StatusRow("Schlong bones", d.playerBonesFound == 6 ? std::string("All 6 physics bones found") :
                fmt::format("Only {}/6 physics bones found", d.playerBonesFound), d.playerBonesFound == 6 ? 2 : 0);
            const bool positionBackendFound = PositionBackendAvailable();
            Menu::StatusRow("Angle control", positionBackendFound ? fmt::format("{} - ready", PositionBackendName()) :
                std::string("Not available - physics switching still works"), positionBackendFound ? 2 : 1);
            Menu::StatusRow(d.sexLabClassic ? "SexLab (classic)" : "SexLab P+", d.sexLabModuleLoaded && d.sexLabPluginLoaded ?
                (sceneController.State().sexLab.connected.load() ? "Ready" : "Found - still checking") : "Not installed",
                d.sexLabModuleLoaded && d.sexLabPluginLoaded ? (sceneController.State().sexLab.connected.load() ? 2 : 1) : 1);
            if (d.sexLabModuleLoaded && d.sexLabPluginLoaded && d.sexLabClassic)
                Menu::StatusRow("SexLab role support", "Classic SexLab: scenes only, roles use your setting", 1);
            else if (d.sexLabModuleLoaded && d.sexLabPluginLoaded)
                Menu::StatusRow("SexLab role support", d.sexLabRoleBridgePresent ? "Ready" : "Missing - reinstall SPS",
                    d.sexLabRoleBridgePresent ? 2 : 0);
            Menu::StatusRow("OStim", d.ostimPluginLoaded ? (d.ostimRoleBridgePresent ? "Ready" : "Bridge missing - rerun the installer") :
                "Not installed", d.ostimPluginLoaded ? (d.ostimRoleBridgePresent ? 2 : 0) : 1);
            const bool ppaLoaded = ::GetModuleHandleW(L"AccuratePenetration.dll") != nullptr;
            Menu::StatusRow("PPA", ppaLoaded ? (PPAOwnsPosition() ? "Lining up the current scene" : "Ready") : "Not installed",
                ppaLoaded ? 2 : 1);
            if (d.softBodyPhysicsLoaded)
                Menu::StatusRow("Soft Body Physics", SoftBodyPhysicsCovers() ?
                    "Found - swings the soft shaft while SMP does not answer" :
                    "Found - steps aside while SMP or CBPC moves the shaft", 2);
            Menu::StatusRow("SOFTBODY", d.softbodyLoaded ? "Ready - automatic scene reload recovery" : "Not installed",
                d.softbodyLoaded ? 2 : 1);
            Menu::EndRows();
        }
    }

    if (ImGuiMCP::CollapsingHeader("Physics files")) {
        if (Menu::BeginRows("##sps-help-files")) {
            Menu::StatusRow("SMP XML", d.compatibleXmlFiles > 0 ? fmt::format("Ready - {} compatible", d.compatibleXmlFiles) :
                std::string("No compatible file found"), d.compatibleXmlFiles > 0 ? 2 : 0);
            Menu::StatusRow("CBPC bone list", d.compatibleCbpcMaps > 0 ? "Ready" : "Missing Gen01-Gen06 bones",
                d.compatibleCbpcMaps > 0 ? 2 : 0);
            Menu::StatusRow("CBPC movement", d.compatibleCbpcParameters > 0 ? "Ready" : "Missing",
                d.compatibleCbpcParameters > 0 ? 2 : 0);
            Menu::EndRows();
        }
        Menu::Note(fmt::format("SMP XML: {}", d.xmlSummary));
        Menu::Note(fmt::format("CBPC bones: {}", d.cbpcMapSummary));
        Menu::Note(fmt::format("CBPC movement: {}", d.cbpcParameterSummary));
        if (d.compatibleXmlFiles > 1)
            Menu::Warn("More than one compatible SMP XML is visible. The schlong mesh decides which one is used.");
    }

    if (ImGuiMCP::CollapsingHeader("Technical activity")) {
        if (Menu::BeginRows("##sps-help-tech")) {
            Menu::StatusRow("Mod API", fmt::format("Ready - {} mod(s) controlling physics now", apiRegistry.Count()), 2);
            Menu::StatusRow("Physics handoff", ownership.pending ?
                (ownership.pendingCBPC ? "Queued for CBPC" : "Queued for SMP") : "None pending", ownership.pending ? 1 : 2);
            Menu::StatusRow("Physics changes", fmt::format("{} done, {} failed, {} restorations",
                ownership.successes, ownership.failures, ownerRestorations.load()), ownership.failures > 0 ? 1 : 2);
            Menu::StatusRow("Angle", fmt::format("requested {}, applied {} ({}), {} applications",
                position.requestedBend, position.appliedBend, BendMethodName(position.lastMethod), position.repairs), 2);
            Menu::StatusRow("Gradual erection", position.animating ? fmt::format("Moving: {}/{}", position.appliedBend,
                position.animationTargetBend) : std::string("Not moving"), position.animating ? 1 : 2);
            Menu::StatusRow("Angle repair", position.automaticSuspended ? "Paused after failures" :
                (NowMs() < position.guardUntilMs ? "Waiting for bouncing to stop" : "Ready"),
                position.automaticSuspended ? 0 : (NowMs() < position.guardUntilMs ? 1 : 2));
            Menu::EndRows();
        }
    }

    if (ImGuiMCP::CollapsingHeader("Recent activity")) {
        Menu::Note(fmt::format("Last action: {}", activity.lastAction));
        for (const auto& entry : activity.recent) {
            ImGuiMCP::Bullet();
            ImGuiMCP::TextWrapped("%s", entry.c_str());
        }
    }

    if (ImGuiMCP::CollapsingHeader("Extra logging")) {
        if (Menu::BeginRows("##sps-help-logging")) {
            Menu::Row("Write more detail to the log", "Only while investigating a problem: it makes a much larger log file.");
            if (ImGuiMCP::Checkbox("##sps-verbose", &copy.verboseLogging)) {
                changed = true;
                Record(copy.verboseLogging ? "Verbose logging enabled" : "Verbose logging disabled");
            }
            Menu::EndRows();
        }
    }

    if (changed) SPS::Menu::EditSettings(copy);
}

// Game thread. Everything the panel shows live, so its drawing never reads the game.
SPS::Menu::Snapshot TakeMenuSnapshot() {
    using Level = SPS::Menu::Snapshot::Level;
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    Diagnostics d;
    { std::scoped_lock lock(diagnosticsLock); d = diagnostics; }
    const auto ownership = ownershipController.Read();
    const auto position = positionController.Read();
    const auto now = NowMs();
    const auto* player = RE::PlayerCharacter::GetSingleton();
    const bool playerLoaded = player && player->Is3DLoaded();
    const bool checked = d.checkedAtMs > 0;

    SPS::Menu::Snapshot live;
    if (!copy.enabled) live.status = "Turned off";
    else if (!playerLoaded) live.status = "Waiting for a loaded game";
    else if (!checked) live.status = "Checking setup";
    else if (!CoreReady(d, copy)) { live.status = "Needs attention"; live.statusLevel = Level::problem; }
    else if (!ownership.known) live.status = "Waiting for the player";
    else { live.status = "Ready"; live.statusLevel = Level::good; }

    // SPS also reconfirms the current owner from time to time; that is not a switch.
    const bool switching = ownership.pending && (!ownership.known || ownership.pendingCBPC != ownership.usingCBPC);
    live.physics = switching ? (ownership.pendingCBPC ? "Switching to erect" : "Switching to soft") :
        !ownership.known ? "Not decided yet" : ownership.usingCBPC ? "Erect (CBPC)" : "Soft (SMP)";
    live.physicsLevel = ownership.known && !switching ? Level::good : Level::waiting;
    live.scene = SceneRoleText();
    live.sceneLevel = SceneRoleLevel() == 2 ? Level::good : Level::waiting;

    const auto arousal = arousalController.Reading();
    live.arousalValid = arousal.has_value();
    live.arousal = arousal.value_or(0.0F);
    live.arousalWritable = OslArousalWritesReady();
    live.appliedAngle = position.appliedBend;
    live.targetAngle = position.animationTargetBend;
    live.angleMoving = position.animating;
    live.setupChecked = checked && playerLoaded;
    live.bonesFound = d.playerBonesFound;

    live.queuedAction = pendingQuickAction.load();
    if (const auto until = manualPhysicsTestUntilMs.load(); now < until) {
        live.activeTest = activeManualPhysicsTest.load();
        live.testUntilMs = until;
    }
    live.recordingUntilMs = debugCaptureUntilMs.load();
    live.randomUntilMs = playerContext.spontaneous.randomUntilMs.load();
    live.randomSeconds = static_cast<int>(playerContext.spontaneous.randomLengthMs.load() / 1000);
    const auto erection = erectionTimer.Read();
    live.erectionUntilMs = erection.untilMs;
    live.erectionSeconds = static_cast<int>(erection.lengthMs / 1000);

    if (checked) {
        for (auto& [code, text] : SuggestedFixes(d)) {
            // Without a loaded player there are no bones to find yet.
            if (code == "SPS-000" || (code == "SPS-005" && !playerLoaded)) continue;
            if (live.warnings++ == 0) live.firstWarning = std::move(text);
        }
    }
    live.lastAction = activityLog.Read().lastAction;
    live.saveFailed = settingsSaveFailed.load();
    return live;
}

namespace Classic {
#include "menu/ClassicMenu.inc"
}  // namespace Classic

void RegisterMenu() {
    if (!SKSEMenuFramework::IsInstalled()) { Record("SKSE Menu Framework not found", true); return; }
    if (!GetMenuFrameworkModule()) { Record("SKSE Menu Framework is installed but did not load", true); return; }
    // Written by the installer's "Classic menu" choice.
    std::error_code error;
    if (std::filesystem::exists(kClassicMenuMarker, error)) {
        Classic::RegisterMenu();
        return;
    }
    using SPS::Menu::Page;
    SPS::Menu::Host host;
    host.name = kName;
    host.version = kVersion;
    host.prefsPath = kMenuPrefs;
    host.readSettings = [] { std::scoped_lock lock(settingsLock); return settings; };
    host.nowMs = [] { return NowMs(); };
    host.queue = [](std::function<void()> task) {
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask(std::move(task));
    };
    host.applySettings = SaveSettingsAndApply;
    host.takeSnapshot = TakeMenuSnapshot;
    host.writeArousal = RequestPlayerOslArousalWrite;
    host.testSoft = [] { TestPhysicsState(false); };
    host.testErect = [] { TestPhysicsState(true); };
    host.repair = RepairPhysics;
    host.refresh = [] { QueryArousal(true); QuerySexLab(); QuerySexLabRole(); QueryOStimRole(); Evaluate(); };
    const auto old = [&host](Page page) -> auto& { return host.oldPages[static_cast<std::size_t>(page)]; };
    old(Page::erection) = RenderErection;
    old(Page::angles) = RenderAngles;
    old(Page::scenes) = RenderScenes;
    old(Page::npcs) = RenderNPCs;
    old(Page::help) = RenderHelp;
    if (const char* missing = SPS::Menu::Register(host)) {
        logger::warn("SKSE Menu Framework is too old for the new menu ({} is missing); using the classic menu", missing);
        Classic::RegisterMenu();
    }
}

class ModEventSink final : public RE::BSTEventSink<SKSE::ModCallbackEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* event, RE::BSTEventSource<SKSE::ModCallbackEvent>*) override {
        if (!event) return RE::BSEventNotifyControl::kContinue;
        const std::string_view name = event->eventName.c_str();
        // Extended Hook* events go only to Papyrus registrations. The native
        // SKSE event carries the unprefixed name and thread ID in strArg.
        if (SPS::Core::IsSexLabThreadEvent(name)) {
            const bool playerThread = SPS::Core::MatchesPlayerSceneThread(
                event->strArg.c_str(), sceneController.State().sexLab.threadID.load());
            if (playerThread) {
                ++sceneController.State().sexLab.roleGeneration;
                sceneController.State().sexLab.roleQueryPending.store(false);
                sceneController.State().sexLab.roleRetryAfterMs.store(NowMs() + 350);
                if (SoftbodyLoaded() && SPS::Core::IsSexLabPhysicsReloadEvent(name))
                    ScheduleExternalOwnerRepair(3000, "the player's SOFTBODY scene reload");
            }
            // Unknown/new threads are checked through the player bridge; NPC
            // events never reset the player's role or schedule physics work.
            if (playerThread || sceneController.State().sexLab.threadID.load() < 0)
                if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] { QuerySexLab(); });
            return RE::BSEventNotifyControl::kContinue;
        }
        const bool softbodyReloadEvent = name == "OStim_Start" || name == "OStim_SceneChanged" ||
            name == "ostim_start" || name == "ostim_scenechanged" ||
            ((name == "ostim_thread_start" || name == "ostim_thread_scenechanged") && event->numArg == 0.0F);
        if (softbodyReloadEvent && SoftbodyLoaded())
            ScheduleExternalOwnerRepair(3000, "the player's SOFTBODY scene reload");

        if (name == "ostim_start") {
            sceneController.State().ostim.active.store(true);
            sceneController.State().ostim.connected.store(true);
            sceneController.State().ostim.endedMs.store(0);
            sceneController.State().ostim.entryStateValid.store(playerContext.physics.known.load());
            sceneController.State().ostim.entryCBPC.store(playerContext.physics.usingCBPC.load());
            sceneController.State().ostim.roleGeneration.fetch_add(1);
            sceneController.State().ostim.role.store(0);
            sceneController.State().ostim.roleValid.store(false);
            sceneController.State().ostim.roleQueryPending.store(false);
            sceneController.State().ostim.roleRetryAfterMs.store(0);
            Record("OStim player scene started");
            if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] {
                QueryOStimRole();
                Evaluate();
            });
        } else if (name == "ostim_scenechanged") {
            sceneController.State().ostim.connected.store(true);
            sceneController.State().ostim.roleGeneration.fetch_add(1);
            sceneController.State().ostim.roleValid.store(false);
            sceneController.State().ostim.roleQueryPending.store(false);
            sceneController.State().ostim.roleRetryAfterMs.store(0);
            if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] {
                QueryOStimRole();
                Evaluate();
            });
        } else if (name == "ostim_end") {
            sceneController.State().ostim.active.store(false);
            sceneController.State().ostim.connected.store(true);
            sceneController.State().ostim.endedMs.store(NowMs());
            sceneController.State().ostim.entryStateValid.store(false);
            sceneController.State().ostim.roleGeneration.fetch_add(1);
            sceneController.State().ostim.role.store(0);
            sceneController.State().ostim.roleValid.store(false);
            sceneController.State().ostim.roleQueryPending.store(false);
            ResetPPASceneTracking(2000);
            if (!playerContext.physics.known.load() || !playerContext.physics.usingCBPC.load()) {
                playerContext.recovery.softConfirmationDueMs.store(NowMs() + 250);
                ScheduleSoftPoseResetAfterScene(NowMs());
            }
            Record("OStim player scene ended");
            if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] { Evaluate(); });
        } else if (name == "OSLA_ActorArousalUpdated" && event->sender == RE::PlayerCharacter::GetSingleton()) {
            // OSL already supplies the updated player value in numArg. Using it
            // directly avoids a query -> update event -> query feedback loop.
            const float reading = event->numArg;
            if (auto* tasks = SKSE::GetTaskInterface())
                tasks->AddTask([reading] { arousalController.AcceptExternalReading(reading); });
        } else if (name == "sla_UpdateComplete") {
            // SLO Aroused NG reports a completed update globally. Querying its
            // OSL compatibility stub is cheap and avoids waiting for the next poll.
            if (auto* tasks = SKSE::GetTaskInterface())
                tasks->AddTask([] { QueryArousal(true); });
        } else if (name == "SexLabDisabled") {
            sceneController.State().sexLab.threadID.store(-1);
            ++sceneController.State().sexLab.queryGeneration;
            sceneController.State().sexLab.queryPending.store(false);
            sceneController.State().sexLab.endedMs.store(0);
            sceneController.State().sexLab.active.store(false);
            sceneController.State().sexLab.valid.store(false);
            sceneController.State().sexLab.entryStateValid.store(false);
            sceneController.State().sexLab.roleGeneration.fetch_add(1);
            sceneController.State().sexLab.role.store(0);
            sceneController.State().sexLab.roleValid.store(false);
            sceneController.State().sexLab.roleQueryPending.store(false);
            sceneController.State().sexLab.lastTopMs.store(0);
            sceneController.State().sexLab.bottomCandidateSinceMs.store(0);
            ResetPPASceneTracking(2000);
            if (!playerContext.physics.known.load() || !playerContext.physics.usingCBPC.load()) {
                playerContext.recovery.softConfirmationDueMs.store(NowMs() + 250);
                ScheduleSoftPoseResetAfterScene(NowMs());
            }
        } else if (name == "SexLabEnabled" || name == "SexLabGameLoaded") {
            if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] { QuerySexLab(); RefreshDiagnostics(); });
        }
        return RE::BSEventNotifyControl::kContinue;
    }
};

class NpcLoadedSink final : public RE::BSTEventSink<RE::TESObjectLoadedEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(const RE::TESObjectLoadedEvent* event,
        RE::BSTEventSource<RE::TESObjectLoadedEvent>*) override {
        if (event) {
            SPS::Runtime::InvalidateBasicNpc(event->formID);
            SPS::Runtime::InvalidateManagedNpc(event->formID);
        }
        return RE::BSEventNotifyControl::kContinue;
    }
};
class NiNodeSink final : public RE::BSTEventSink<SKSE::NiNodeUpdateEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(const SKSE::NiNodeUpdateEvent* event, RE::BSTEventSource<SKSE::NiNodeUpdateEvent>*) override {
        const auto now = NowMs();
        bool enabled = false;
        { std::scoped_lock lock(settingsLock); enabled = settings.equipmentChangeRecovery; }
        // Ignore node updates while SPS's own ownership transaction is in flight.
        // A reset transaction takes 4-6 s, longer than its 3 s ignore window, so
        // the node update the reset itself causes used to land after the window,
        // wait for the transaction and start another reset when it completed: a
        // self-sustaining chain of SMP resets, each re-baking SMP's rest frame
        // from whatever pose the shaft had (2026-11-24 log). Armour changes are
        // still caught by EquipEventSink, and completion extends the window.
        if (event && event->reference == RE::PlayerCharacter::GetSingleton() &&
            now >= playerContext.recovery.ignoreNodeEventsUntilMs.load() &&
            !ownershipController.Read().pending) {
            playerBonesRefreshDueMs.store(now + 1500);
            if (enabled)
                playerContext.recovery.nodeRefreshDueMs.store(now + 750);
        }
        return RE::BSEventNotifyControl::kContinue;
    }
};

class EquipEventSink final : public RE::BSTEventSink<RE::TESEquipEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* event,
        RE::BSTEventSource<RE::TESEquipEvent>*) override {
        if (!event || !event->actor) return RE::BSEventNotifyControl::kContinue;
        auto* changedArmor = RE::TESForm::LookupByID<RE::TESObjectARMO>(event->baseObject);
        if (!changedArmor) return RE::BSEventNotifyControl::kContinue;
        const bool canAffectShaft = ArmorCanAffectShaft(changedArmor);

        if (event->actor.get() != RE::PlayerCharacter::GetSingleton()) {
            // Managed NPCs had no equipment recovery: a strip or outfit change
            // lets FSMP rebuild a dynamic shaft under an NPC SPS keeps on CBPC.
            // Ask the NPC driver to re-assert its current owner (no reset).
            if (canAffectShaft) {
                // The registry is game-thread state, so it is read in the task.
                const auto formID = event->actor->GetFormID();
                if (auto* tasks = SKSE::GetTaskInterface())
                    tasks->AddTask([formID] { SPS::Runtime::NotifyManagedNpcEquipment(formID); });
            }
            return RE::BSEventNotifyControl::kContinue;
        }

        bool enabled = false;
        { std::scoped_lock lock(settingsLock); enabled = settings.equipmentChangeRecovery; }
        playerBonesRefreshDueMs.store(NowMs() + 1500);
        // Rings, amulets, helmets, boots and the like never touch the genital
        // mesh; each of them used to start a full SMP rest rebuild (twice).
        if (!canAffectShaft) return RE::BSEventNotifyControl::kContinue;
        lastShaftEquipChangeMs.store(NowMs());
        if (enabled) {
            // Some armour managers replace the genital mesh without emitting
            // an SKSE NiNode update. Debounce paired equip/unequip events and
            // run the same owner recovery after the replacement nodes settle.
            // Unequipping rebuilds the body nodes later than equipping, so it
            // waits longer. The latest event always wins the debounce.
            playerContext.recovery.nodeRefreshDueMs.store(NowMs() + (event->equipped ? 2000 : 2500));
            equipSecondResetPending.store(true);
        }
        return RE::BSEventNotifyControl::kContinue;
    }
};

class MenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* event,
        RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override {
        SPS::Runtime::UpdateExecutionClock();
        if (event && !event->opening && event->menuName == RE::Console::MENU_NAME &&
            playerContext.physics.known.load() && !playerContext.physics.usingCBPC.load()) {
            // A manual "smp reset" is typed in the console and sends SPS no event.
            // Sample the soft shaft afterwards so the log shows what that reset
            // changed, for comparison with SPS's own rebuild samples.
            shaftSampleStartMs.store(NowMs());
            Record("Console closed while soft; sampling the shaft for 15 s (compare with a manual smp reset)");
        }
        if (!event || event->menuName != RE::SleepWaitMenu::MENU_NAME)
            return RE::BSEventNotifyControl::kContinue;

        auto* calendar = RE::Calendar::GetSingleton();
        if (!calendar) return RE::BSEventNotifyControl::kContinue;
        if (event->opening) {
            playerContext.spontaneous.sleepWaitStartedHours.store(calendar->GetHoursPassed());
            return RE::BSEventNotifyControl::kContinue;
        }

        const float started = playerContext.spontaneous.sleepWaitStartedHours.exchange(-1.0F);
        bool allowMorning = false;
        bool realistic = false;
        { std::scoped_lock lock(settingsLock); allowMorning = settings.morningErections; realistic = settings.realisticTiming; }
        const float restedHours = started >= 0.0F ? calendar->GetHoursPassed() - started : 0.0F;
        if (realistic && restedHours > 0.0F) {
            // Realistic lengths are game time, so sleeping or waiting uses them up.
            const float scale = GameTimeScale();
            const auto passed = static_cast<std::int64_t>(restedHours * 3600000.0 / (scale > 0.0F ? scale : 20.0F));
            erectionTimer.Advance(passed);
            if (const auto until = playerContext.spontaneous.randomUntilMs.load(); until > 0)
                playerContext.spontaneous.randomUntilMs.store(std::max<std::int64_t>(1, until - passed));
        }
        if (allowMorning && restedHours >= 3.0F) {
            playerContext.spontaneous.morningDueMs.store(NowMs() + 1500);
            Record(fmt::format("Morning erection queued after resting for {:.1f} hours", restedHours));
        }
        return RE::BSEventNotifyControl::kContinue;
    }
};

void ResetTransientTimers() {
    softRecovery.ResetSession();
    lastShaftEquipChangeMs.store(0);
    SPS::Runtime::ResetActorIdentities();
    SPS::Runtime::ResetBasicNpcs();
    SPS::Runtime::ResetManagedNpcs();
    SPS::Runtime::ResetApiActorReads();
    SPS::Runtime::ResetActorBridgeRequests();
    SPS::Runtime::ResetPhysicsOperations();
    ownershipController.ResetSession();
    erectionTimer.Reset();
    externalResetNotified.store(false);
    heldBendUntilMs.store(0);
    recoveryController.ResetTransient();
    diagnosticsRefreshDueMs.store(0);
    playerBonesRefreshDueMs.store(0);
    equipSecondResetPending.store(false);
    erectMeshSecondCheck.store(false);
    manualPhysicsTestUntilMs.store(0);
    activeManualPhysicsTest.store(-1);
    pendingQuickAction.store(-1);
    pendingQuickActionUntilMs.store(0);
    playerArousalWriteRequested.store(false);
    playerArousalWriteInFlight.store(false);
    playerArousalWriteFromTimer.store(false);
}

ModEventSink modEventSink;
NiNodeSink niNodeSink;
NpcLoadedSink npcLoadedSink;
EquipEventSink equipEventSink;
MenuSink menuSink;

void OnMessage(SKSE::MessagingInterface::Message* message) {
    if (message->type == SKSE::MessagingInterface::kPreLoadGame) {
        // Any callback still queued belongs to the old game state. Give the VM
        // time to finish rebuilding before SPS sends another scripted request.
        SPS::Runtime::PauseExecutionClock();
        InvalidatePapyrusQueries(3000);
        sceneController.ResetSession();
        arousalController.ResetReading();
        sceneController.State().sexLab.valid.store(false);
        sceneController.State().sexLab.roleValid.store(false);
        sceneController.State().sexLab.lastTopMs.store(0);
        sceneController.State().sexLab.bottomCandidateSinceMs.store(0);
        sceneController.State().ostim.active.store(false);
        sceneController.State().ostim.role.store(0);
        sceneController.State().ostim.roleValid.store(false);
        sceneController.State().ostim.entryStateValid.store(false);
        playerContext.spontaneous.randomNextMs.store(0);
        playerContext.spontaneous.randomUntilMs.store(0);
        playerContext.spontaneous.randomManualTest.store(false);
        playerContext.spontaneous.refractoryUntilMs.store(0);
        playerContext.spontaneous.morningDueMs.store(0);
        playerContext.spontaneous.morningActive.store(false);
        playerContext.spontaneous.sleepWaitStartedHours.store(-1.0F);
        CancelErectionAnimation();
        ResetTransientTimers();
        return;
    }
    if (message->type == SKSE::MessagingInterface::kDataLoaded) {
        // The load order and Data files are final from here on.
        SPS::Runtime::FreezeCompatibilityCache();
        Load();
        RegisterMenu();
        RegisterPPAAPI();
        if (auto* source = SKSE::GetModCallbackEventSource()) source->AddEventSink(&modEventSink);
        if (auto* source = SKSE::GetNiNodeUpdateEventSource()) source->AddEventSink(&niNodeSink);
        if (auto* source = RE::ScriptEventSourceHolder::GetSingleton()) source->AddEventSink(&equipEventSink);
        if (auto* source = RE::ScriptEventSourceHolder::GetSingleton()) source->AddEventSink(&npcLoadedSink);
        if (auto* ui = RE::UI::GetSingleton()) ui->AddEventSink(&menuSink);
        RefreshDiagnostics();
        return;
    }
    if (message->type == SKSE::MessagingInterface::kPostLoadGame ||
        message->type == SKSE::MessagingInterface::kNewGame) {
        // PreLoadGame already invalidated callbacks from the previous save.
        // A shorter post-load gate still lets the new VM finish binding while
        // avoiding an unnecessary multi-second delay before the first arousal
        // query and physics decision.
        SPS::Runtime::UpdateExecutionClock();
        InvalidatePapyrusQueries(1000);
        SPS::Runtime::HoldPositionPapyrusFallback(NowMs() + 10000);
        sceneController.ResetSession();
        ClearAPIRequests();
        ResetTransientTimers();
        StartPolling();
        arousalController.ResetReading();
        sceneController.State().sexLab.valid.store(false);
        sceneController.State().sexLab.entryStateValid.store(false);
        sceneController.State().sexLab.role.store(0);
        sceneController.State().sexLab.roleValid.store(false);
        sceneController.State().sexLab.lastTopMs.store(0);
        sceneController.State().sexLab.bottomCandidateSinceMs.store(0);
        sceneController.State().ostim.active.store(false);
        sceneController.State().ostim.connected.store(false);
        sceneController.State().ostim.endedMs.store(0);
        sceneController.State().ostim.entryStateValid.store(false);
        sceneController.State().ostim.role.store(0);
        sceneController.State().ostim.roleValid.store(false);
        playerContext.spontaneous.randomNextMs.store(0);
        playerContext.spontaneous.randomUntilMs.store(0);
        playerContext.spontaneous.randomManualTest.store(false);
        playerContext.spontaneous.refractoryUntilMs.store(0);
        playerContext.spontaneous.morningDueMs.store(0);
        playerContext.spontaneous.morningActive.store(false);
        playerContext.spontaneous.sleepWaitStartedHours.store(-1.0F);
        CancelErectionAnimation();
        // The live genital skeleton can be replaced a few seconds after the
        // save has loaded. Replay an already-selected erect angle once after
        // that late replacement, without changing the user's physics mode.
        playerContext.recovery.erectMeshReplayDueMs.store(NowMs() + 5000);
        diagnosticsRefreshDueMs.store(NowMs() + 2000);
        ResetPPASceneTracking(2000);
        playerContext.physics.known.store(false);
        playerContext.recovery.startupReconcileDueMs.store(NowMs() + 1000);
        playerContext.recovery.startupReconcileUntilMs.store(NowMs() + 30000);
        ScheduleLoadSMPReset();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([] {
                Settings copy;
                { std::scoped_lock lock(settingsLock); copy = settings; }
                if (copy.mode == 0)
                    QueryArousal(true);
                else
                    ClearArousalError();
                QuerySexLab();
            });
        }
    }
}
}

extern "C" __declspec(dllexport) const SPS::API::InterfaceV1* __cdecl
SchlongPhysicsSwapper_GetAPI_V1() {
    static const SPS::API::InterfaceV1 api{
        SPS::API::kVersion,
        sizeof(SPS::API::InterfaceV1),
        Mod::APIGetCapabilities,
        Mod::APIIsActorSupported,
        Mod::APIGetState,
        Mod::APIRequestPhysics,
        Mod::APIReleasePhysics,
        Mod::APINotifyPhysicsReset,
        Mod::APIRegisterStateListener,
        Mod::APIUnregisterStateListener
    };
    return &api;
}

extern "C" __declspec(dllexport) const SPS::API::InterfaceV2* __cdecl
SchlongPhysicsSwapper_GetAPI_V2() {
    static const SPS::API::InterfaceV2 api{
        SPS::API::kVersionV2,
        sizeof(SPS::API::InterfaceV2),
        Mod::APIGetCapabilitiesV2,
        Mod::APIIsActorSupported,
        Mod::APIGetState,
        Mod::APIRequestPhysics,
        Mod::APIReleasePhysics,
        Mod::APINotifyPhysicsReset,
        Mod::APIRegisterStateListener,
        Mod::APIUnregisterStateListener,
        Mod::APIGetArousal,
        Mod::APIGetErectThreshold
    };
    return &api;
}

extern "C" __declspec(dllexport) const SPS::API::InterfaceV3* __cdecl
SchlongPhysicsSwapper_GetAPI_V3() {
    static const SPS::API::InterfaceV3 api{
        SPS::API::kVersionV3,
        sizeof(SPS::API::InterfaceV3),
        Mod::APIGetCapabilitiesV3,
        Mod::APIIsActorSupported,
        Mod::APIGetState,
        Mod::APIRequestPhysics,
        Mod::APIReleasePhysics,
        Mod::APINotifyPhysicsReset,
        Mod::APIRegisterStateListener,
        Mod::APIUnregisterStateListener,
        Mod::APIGetArousal,
        Mod::APIGetErectThreshold,
        Mod::APIGetActorArousal,
        Mod::APIIsActorInScene
    };
    return &api;
}

extern "C" __declspec(dllexport) const SPS::API::InterfaceV4* __cdecl
SchlongPhysicsSwapper_GetAPI_V4() {
    static const SPS::API::InterfaceV4 api{
        SPS::API::kVersionV4,
        sizeof(SPS::API::InterfaceV4),
        Mod::APIGetCapabilitiesV4,
        Mod::APIIsActorSupported,
        Mod::APIGetState,
        Mod::APIRequestPhysics,
        Mod::APIReleasePhysics,
        Mod::APINotifyPhysicsReset,
        Mod::APIRegisterStateListener,
        Mod::APIUnregisterStateListener,
        Mod::APIGetArousal,
        Mod::APIGetErectThreshold,
        Mod::APIGetActorArousal,
        Mod::APIIsActorInScene,
        Mod::APIGetActorSceneRole,
        Mod::APIRequestRiseHold,
        Mod::APIReleaseRiseHold,
        Mod::APIRegisterActorEventListener,
        Mod::APIUnregisterActorEventListener
    };
    return &api;
}

extern "C" __declspec(dllexport) const SPS::API::InterfaceV5* __cdecl
SchlongPhysicsSwapper_GetAPI_V5() {
    static const SPS::API::InterfaceV5 api{
        SPS::API::kVersionV5,
        sizeof(SPS::API::InterfaceV5),
        Mod::APIGetCapabilitiesV5,
        Mod::APIIsActorSupported,
        Mod::APIGetState,
        Mod::APIRequestPhysics,
        Mod::APIReleasePhysics,
        Mod::APINotifyPhysicsReset,
        Mod::APIRegisterStateListener,
        Mod::APIUnregisterStateListener,
        Mod::APIGetArousal,
        Mod::APIGetErectThreshold,
        Mod::APIGetActorArousal,
        Mod::APIIsActorInScene,
        Mod::APIGetActorSceneRole,
        Mod::APIRequestRiseHold,
        Mod::APIReleaseRiseHold,
        Mod::APIRegisterActorEventListener,
        Mod::APIUnregisterActorEventListener,
        Mod::APIGetActorState,
        Mod::APIGetAnyActorSceneRole,
        Mod::APIRegisterNpcEventListener,
        Mod::APIUnregisterNpcEventListener
    };
    return &api;
}

extern "C" __declspec(dllexport) const SPS::API::InterfaceV6* __cdecl
SchlongPhysicsSwapper_GetAPI_V6() {
    static const SPS::API::InterfaceV6 api{
        SPS::API::kVersionV6,
        sizeof(SPS::API::InterfaceV6),
        Mod::APIGetCapabilitiesV6,
        Mod::APIIsActorSupported,
        Mod::APIGetState,
        Mod::APIRequestPhysics,
        Mod::APIReleasePhysics,
        Mod::APINotifyPhysicsReset,
        Mod::APIRegisterStateListener,
        Mod::APIUnregisterStateListener,
        Mod::APIGetArousal,
        Mod::APIGetErectThreshold,
        Mod::APIGetActorArousal,
        Mod::APIIsActorInScene,
        Mod::APIGetActorSceneRole,
        Mod::APIRequestRiseHold,
        Mod::APIReleaseRiseHold,
        Mod::APIRegisterActorEventListener,
        Mod::APIUnregisterActorEventListener,
        Mod::APIGetActorState,
        Mod::APIGetAnyActorSceneRole,
        Mod::APIRegisterNpcEventListener,
        Mod::APIUnregisterNpcEventListener,
        Mod::APIGetActorSchlong
    };
    return &api;
}

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    Mod::runtimeVersion = skse->RuntimeVersion().string(".");
    Mod::skseVersion = REL::Version::unpack(skse->SKSEVersion()).string(".");
    // CommonLib's own log setup and spdlog's file sink both take the log path as
    // a narrow string (path::string()). That throws for a Documents path the
    // system code page cannot represent, which would crash Skyrim during plugin
    // load. SPS replaces the default logger anyway, so CommonLib's is disabled
    // and SPS opens the file itself through a wide path.
    SKSE::Init(skse, SKSE::InitInfo{ .log = false });
    static std::ofstream logStream;
    if (auto dir = SKSE::log::log_directory()) {
        std::error_code ec;
        std::filesystem::create_directories(*dir, ec);
        logStream.open(*dir / L"SchlongPhysicsSwapper.log",
            std::ios::out | std::ios::trunc | std::ios::binary);
    }
    std::shared_ptr<spdlog::sinks::sink> sink = logStream.is_open()
        ? std::shared_ptr<spdlog::sinks::sink>(
            std::make_shared<spdlog::sinks::ostream_sink_mt>(logStream, true))
        : std::shared_ptr<spdlog::sinks::sink>(std::make_shared<spdlog::sinks::null_sink_mt>());
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("global", std::move(sink)));
    spdlog::set_level(spdlog::level::info);
    spdlog::flush_on(spdlog::level::info);
    Mod::ConfigureControllers();
    // Per-save list of actors the user made futa in SexLab (co-save "SPSW").
    SPS::Runtime::RegisterActorIdentitySerialization();
    if (!SKSE::GetPapyrusInterface()->Register([](RE::BSScript::IVirtualMachine* vm) {
            return SPS::Runtime::RegisterPhysicsBridge(vm) && SPS::Runtime::RegisterActorBridgeGuards(vm) &&
                SPS::Runtime::SosPose::RegisterPoseAngleNatives(vm) &&
                SPS::Runtime::RegisterActorIdentityNatives(vm);
        })) {
        logger::critical("SPS physics bridge registration failed");
        return false;
    }
    SKSE::GetMessagingInterface()->RegisterListener(Mod::OnMessage);
    logger::info("Schlong Physics Swapper {} loaded", Mod::kVersion);
    return true;
}
