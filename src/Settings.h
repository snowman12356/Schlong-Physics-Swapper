#pragma once

namespace SPS::Core {

struct Settings {
    bool enabled{ true };
    bool basicNpcEnabled{ false };
    bool basicNpcProviderSosDisabled{ false };
    // One fully managed NPC, per Stage 3. Separate from the basic bridge flag:
    // enrolling an NPC transfers responsibility rather than adding behaviour.
    bool managedNpcEnabled{ false };
    // Raises the managed NPC limit from 1 to 8. Off by default.
    bool managedNpcUpToEight{ false };
    float threshold{ 60.0F };
    float hysteresis{ 5.0F };
    int mode{ 0 };  // 0 automatic, 1 force SMP, 2 force CBPC
    int erectBend{ 14 };
    bool flaccidAngleControl{ false };
    int flaccidBend{ 0 };
    // INI only, on by default (owner-verified 2026-11-26: looks better and stops the
    // post-fall shaft regrowth): do not send the SOSFlaccid resting clip after a
    // clean rest rebuild. Set [Debug] ProbeSkipPostBakeFlaccid=0 to send it again.
    bool probeSkipPostBakeFlaccid{ true };
    int pollMs{ 1000 };
    bool sexLabOverride{ true };
    bool sexLabRoleSwitching{ true };
    int sexLabBottomBehavior{ 0 };  // 0 keep entry, 1 live arousal, 2 SMP, 3 CBPC
    int sexLabUnknownRole{ 3 };  // 0 keep current, 1 SMP, 2 CBPC, 3 automatic (default): keep current, CBPC on classic SexLab
    int sceneEndDelayMs{ 1500 };
    bool ostimOverride{ true };
    bool ostimRoleSwitching{ true };
    int switchCooldownMs{ 750 };
    bool resetSMPAfterLoad{ true };
    int loadResetDelayMs{ 10000 };
    bool positionControl{ true };
    int bendMethod{ 2 };  // 0 native, 1 animation event, 2 automatic, 3 SPS pose angle
    // Degrees at bend 20 for the SPS pose angle. The tilt is applied on top of
    // the captured base pose, so this only sets how far from neutral it travels.
    float poseAngleDegrees{ 45.0F };
    bool animatePosition{ true };
    bool gradualErection{ true };
    bool arousalBasedErection{ false };
    float erectionStartArousal{ 20.0F };
    int erectionDurationMs{ 8000 };
    int softeningDurationMs{ 8000 };
    bool randomErections{ false };
    int randomErectionMinMinutes{ 15 };
    int randomErectionMaxMinutes{ 45 };
    int randomErectionDurationSeconds{ 60 };
    bool randomErectionSafeMoments{ true };
    bool spontaneousRefractory{ true };
    int refractoryMinutes{ 5 };
    // Erection lengths and rest in game minutes, picked anew each time. Arousal at
    // its maximum starts a timer that ends with arousal back at 0. Off by default.
    bool realisticTiming{ false };
    bool morningErections{ false };
    int morningErectionDurationSeconds{ 90 };
    bool equipmentChangeRecovery{ true };
    bool bounceGuard{ true };
    bool useSexLabBend{ false };
    int sexLabBend{ 14 };
    int settleDelayMs{ 350 };
    int maxBendFailures{ 3 };
    bool verboseLogging{ false };

    bool operator==(const Settings&) const = default;
};

}
