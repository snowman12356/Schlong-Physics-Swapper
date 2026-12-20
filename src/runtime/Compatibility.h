#pragma once

#include <REL/Version.h>

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace RE {
class Actor;
class TESFaction;
}

namespace SPS::Runtime {

bool ModuleLoaded(const wchar_t* name);
std::optional<REL::Version> LoadedDllVersionValue(const wchar_t* name);
std::string LoadedDllVersion(const wchar_t* name);
bool PluginLoaded(std::initializer_list<std::string_view> names);
bool FsmpActorApiAvailable();
bool SloArousedLoaded();
bool OslArousedLoaded();
std::optional<float> ReadOslArousal(RE::Actor* actor);
bool ClassicArousedLoaded();
std::string ArousalProviderName();
// The sla_Arousal faction shared by SexLab Aroused Redux and SLO Aroused NG.
// Found by form ID: the game does not keep faction editor IDs unless another
// plugin (powerofthree's Tweaks) is set to load them.
RE::TESFaction* ArousalFaction();
// SLO Aroused NG's current value through its native export. Empty when the DLL
// is absent or too old, so the caller falls back to the faction rank, which SLO
// only rewrites on its own update (30 s by default).
std::optional<float> ReadSloArousal(RE::Actor* actor);
const wchar_t* SosAeNativeModuleName();
bool SosAeNativeLoaded();
bool TngLoaded();
bool LegacySosLoaded();
bool SoftbodyLoaded();  // GT SOFTBODY (HDT SMP Object)
// Soft Body Physics (SBP), a plugin of Skyrim Runtime Extender. Not GT SOFTBODY.
// It swings the shaft bones itself, but lets go as soon as anything else moves
// them and only returns after about 10 s without outside movement.
bool SoftBodyPhysicsLoaded();
// SexLab.esm is loaded but SexLab P+'s SexlabRegistry script is not: the original
// SexLab Framework 1.6x, which lacks the interaction, futa and registry calls
// SPS_SexLabBridge makes. SPS then only follows scene start and end.
bool SexLabClassicLoaded();
bool PositionBackendAvailable();
std::string PositionBackendName();
// True when Data/Scripts/SPS_PositionBridge.pex exists. Cached once frozen.
bool PositionBridgeScriptPresent();
// Called at kDataLoaded. The load order and Data files cannot change for the
// rest of the process, so plugin/file checks are computed once from then on
// instead of hitting the (MO2 virtual) filesystem on every call.
void FreezeCompatibilityCache();

}
