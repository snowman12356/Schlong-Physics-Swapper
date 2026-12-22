#include "SchlongPresence.h"

#include "ActorIdentity.h"
#include "Compatibility.h"

#include <SKSE/SKSE.h>
#include <algorithm>
#include <filesystem>
#include <string_view>

namespace SPS::Runtime {
namespace {

using API::SchlongState;
using Controllers::SchlongReading;

// The load order and Data files are fixed once the game has loaded its data,
// so each is looked up once: this is asked every frame.
struct Installed {
    bool sosAeScript{ false };
    bool sosAe{ false };
    RE::TESFaction* classicFaction{ nullptr };
    RE::BGSKeyword* tngGentlewoman{ nullptr };
    bool tng{ false };
};

const Installed& Frameworks()
{
    static const Installed installed = [] {
        Installed out;
        std::error_code error;
        auto* data = RE::TESDataHandler::GetSingleton();
        out.sosAeScript = std::filesystem::exists("Data/Scripts/SOSAE_SKSE.pex", error);
        out.sosAe = out.sosAeScript && SosAeNativeLoaded();
        // An SOS AE whose DLL did not load leaves the faction unused, so it is
        // not treated as classic SOS (that would answer a false "none").
        if (data && !out.sosAeScript && LegacySosLoaded())
            out.classicFaction = data->LookupForm<RE::TESFaction>(0x00AFF8, "Schlongs of Skyrim.esp");
        if (data && TngLoaded()) {
            out.tng = true;
            out.tngGentlewoman = data->LookupForm<RE::BGSKeyword>(0xFF8, "TheNewGentleman.esp");
        }
        return out;
    }();
    return installed;
}

// TNG's own test for covering an actor (Core::NeedsBlock): the worn skin has
// the genital slot (52), and a female also carries TNG_Gentlewoman. The skin
// does not change when armour covers it.
SchlongState ReadTng(RE::Actor* actor, const RE::BGSKeyword* gentlewoman)
{
    const auto* npc = actor->GetActorBase();
    const auto* skin = actor->GetSkin();
    if (!npc || !skin) return SchlongState::Unknown;
    if (!skin->HasPartOf(RE::BGSBipedObjectForm::BipedObjectSlot::kModPelvisSecondary)) return SchlongState::None;
    if (npc->GetSex() != RE::SEX::kFemale) return SchlongState::HasSchlong;
    if (!gentlewoman) return SchlongState::Unknown;
    return npc->HasKeyword(gentlewoman) ? SchlongState::HasSchlong : SchlongState::None;
}

// Substring, because FSMP prefixes the names of bones it adds itself, and without
// case, because the engine's string pool keeps the first spelling it saw.
bool IsShaftBone(std::string_view name)
{
    constexpr std::string_view kTag = "[gen0";
    return std::search(name.begin(), name.end(), kTag.begin(), kTag.end(), [](char a, char b) {
        return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
    }) != name.end();
}

}  // namespace

Controllers::SchlongDecision ReadActorSchlong(RE::Actor* actor, std::string& addonName)
{
    addonName.clear();
    if (!actor) return {};
    const auto& installed = Frameworks();

    SchlongReading sosAe, classic, tng;
    if (installed.sosAe) {
        sosAe.installed = true;
        const auto identity = ReadActorIdentity(actor->GetFormID());
        sosAe.ready = identity && identity->known && identity->sosRead;
        if (sosAe.ready) {
            sosAe.state = identity->addon.empty() ? SchlongState::None : SchlongState::HasSchlong;
            addonName = identity->addon;
        }
    } else if (installed.sosAeScript) {
        sosAe.installed = true;  // installed but unreadable: Unknown
    }
    if (installed.classicFaction) {
        classic.installed = true;
        classic.state = actor->IsInFaction(installed.classicFaction) ? SchlongState::HasSchlong : SchlongState::None;
    }
    if (installed.tng) {
        tng.installed = true;
        tng.state = ReadTng(actor, installed.tngGentlewoman);
    }
    const auto decision = Controllers::DecideSchlong(sosAe, classic, tng);
    if (decision.source != API::SchlongSource::SosAe || decision.state != SchlongState::HasSchlong) addonName.clear();
    return decision;
}

ShaftMesh ReadShaftMesh(RE::Actor* actor)
{
    auto* root = actor && actor->Is3DLoaded() ? actor->Get3D(false) : nullptr;
    if (!root) return ShaftMesh::Unknown;
    bool anySkinned = false;
    bool found = false;
    RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* geometry) {
        const auto* skin = geometry ? geometry->GetGeometryRuntimeData().skinInstance.get() : nullptr;
        if (!skin || !skin->bones || !skin->skinData) return RE::BSVisit::BSVisitControl::kContinue;
        anySkinned = true;
        const auto count = skin->skinData->GetBoneCount();
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto* bone = skin->bones[i];
            if (bone && IsShaftBone(bone->name.c_str())) {
                found = true;
                return RE::BSVisit::BSVisitControl::kStop;
            }
        }
        return RE::BSVisit::BSVisitControl::kContinue;
    });
    return found ? ShaftMesh::Present : anySkinned ? ShaftMesh::Absent : ShaftMesh::Unknown;
}

}
