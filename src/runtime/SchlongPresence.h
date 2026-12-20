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

}
