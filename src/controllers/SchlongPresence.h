#pragma once

#include "SPSAPI.h"

namespace SPS::Controllers {

// What one installed framework says about an actor.
struct SchlongReading {
    bool installed{ false };
    bool ready{ true };  // false: installed, not read for this actor yet
    API::SchlongState state{ API::SchlongState::Unknown };
};

struct SchlongDecision {
    bool ready{ true };
    API::SchlongState state{ API::SchlongState::Unknown };
    API::SchlongSource source{ API::SchlongSource::None };
};

// Any framework that sees a schlong wins. "None" needs every installed one to
// say so, because a consumer turns itself off on None.
[[nodiscard]] constexpr SchlongDecision DecideSchlong(
    const SchlongReading& sosAe, const SchlongReading& sosClassic, const SchlongReading& tng)
{
    using API::SchlongSource;
    using API::SchlongState;
    const SchlongReading readings[]{ sosAe, sosClassic, tng };
    constexpr SchlongSource sources[]{ SchlongSource::SosAe, SchlongSource::SosClassic, SchlongSource::TNG };
    bool pending = false, unknown = false;
    SchlongSource none = SchlongSource::None;
    for (int i = 0; i < 3; ++i) {
        const auto& reading = readings[i];
        if (!reading.installed) continue;
        if (!reading.ready) pending = true;
        else if (reading.state == SchlongState::HasSchlong) return { true, SchlongState::HasSchlong, sources[i] };
        else if (reading.state == SchlongState::None) none = sources[i];
        else unknown = true;
    }
    if (pending) return { false };
    if (unknown || none == SchlongSource::None) return {};
    return { true, SchlongState::None, none };
}

}
