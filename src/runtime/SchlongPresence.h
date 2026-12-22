#pragma once

#include "controllers/SchlongPresence.h"

#include <cstdint>
#include <string>

namespace RE {
class Actor;
}

namespace SPS::Runtime {

// Backing for the V6 API. Game thread only, no Papyrus. SOS AE comes from the
// identity cache; classic SOS and TNG are read from the actor's forms.
Controllers::SchlongDecision ReadActorSchlong(RE::Actor* actor, std::string& addonName);

// Whether the actor's third-person body currently carries a mesh skinned to the
// shaft bones. The bones themselves are part of the skeleton and stay when an
// outfit takes the schlong away; FSMP then has nothing to move and reports 0/6.
// Absent needs at least one other skinned mesh; a body that is only partly loaded
// can still read as Absent, so callers must look again. Game thread only.
enum class ShaftMesh { Unknown, Absent, Present };
ShaftMesh ReadShaftMesh(RE::Actor* actor);

}
