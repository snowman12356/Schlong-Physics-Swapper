// The 2.3.0.6 menu (six separate pages), kept as the installer's "Classic menu"
// choice and as the fallback for a framework too old for the control panel.
// Included by plugin.cpp inside namespace Classic.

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

// ---- Overview ---------------------------------------------------------------
void __stdcall RenderOverview() {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const Settings previous = copy;
    const auto ownership = ownershipController.Read();
    bool changed = false;

    Diagnostics d;
    { std::scoped_lock lock(diagnosticsLock); d = diagnostics; }
    const bool healthChecked = d.checkedAtMs > 0;
    const bool coreReady = CoreReady(d, copy);

    Menu::Title("Schlong Physics Swapper",
        fmt::format("Version {}. Soft physics (SMP) when relaxed, erect physics (CBPC) when aroused, switched for you.", kVersion));

    Menu::BeginCard("##sps-overview-status");
    if (Menu::BeginRows("##sps-overview-status-rows")) {
        Menu::StatusRow("SPS", !copy.enabled ? "Turned off" : !healthChecked ? "Checking setup..." :
            (coreReady ? (ownership.known ? "Ready" : "Waiting for the player") : "Needs attention - see Help"),
            !copy.enabled || !healthChecked || !ownership.known ? 1 : (coreReady ? 2 : 0));
        Menu::StatusRow("Physics", ownership.known ?
            (ownership.usingCBPC ? "Erect (CBPC)" : "Soft (SMP)") : "Not decided yet", ownership.known ? 2 : 1);
        const char* modeStatus[]{ "Automatic - follows arousal", "Always soft (SMP)", "Always erect (CBPC)" };
        Menu::StatusRow("Mode", modeStatus[std::clamp(copy.mode, 0, 2)], 2);
        ImGuiMCP::TableNextRow();
        ImGuiMCP::TableSetColumnIndex(0);
        ImGuiMCP::AlignTextToFramePadding();
        ImGuiMCP::TextColored(Menu::kMuted, "Arousal");
        ImGuiMCP::TableSetColumnIndex(1);
        // Live arousal that can also be dragged: it follows the arousal mod while
        // untouched, and writes the real OSL Aroused value when released (the
        // old separate "test arousal" slider on the Erection page).
        static float playerArousalSlider{ 0.0F };
        static bool playerArousalEditing{ false };
        if (!playerArousalEditing && arousalController.Valid()) playerArousalSlider = arousalController.Value();
        const std::string suffix = copy.mode == 0 ? fmt::format("(erect at {:.0f})", copy.threshold) :
            std::string("(not used in this mode)");
        if (OslArousalWritesReady()) {
            // The value is printed by the slider; the suffix is literal text, so
            // any '%' in it would need escaping (it has none).
            const std::string format = "%.0f / 100  " + suffix;
            ImGuiMCP::SetNextItemWidth(-1.0F);
            if (ImGuiMCP::SliderFloat("##sps-overview-arousal", &playerArousalSlider, 0.0F, 100.0F, format.c_str()))
                playerArousalEditing = true;
            if (ImGuiMCP::IsItemDeactivatedAfterEdit()) {
                RequestPlayerOslArousalWrite(playerArousalSlider);
                playerArousalEditing = false;
            }
            if (ImGuiMCP::IsItemHovered() && !playerArousalEditing)
                ImGuiMCP::SetTooltip("Drag to set arousal. Applied when you let go.");
        } else {
            const auto arousalText = arousalController.Valid() ?
                fmt::format("{:.0f} / 100  {}", arousalController.Value(), suffix) :
                std::string("Waiting for the arousal mod");
            ImGuiMCP::ProgressBar(arousalController.Valid() ? arousalController.Value() / 100.0F : 0.0F,
                Menu::ImVec2(-1.0F, 0.0F), arousalText.c_str());
        }
        Menu::StatusRow("Scene", SceneRoleText(), SceneRoleLevel());
        Menu::EndRows();
    }
    Menu::EndCard();

    SectionHeading("MAIN SWITCH");
    if (Menu::BeginRows("##sps-overview-main")) {
        Menu::Row("Enable SPS", "Turn SPS off to leave the schlong to your other mods.");
        changed |= ImGuiMCP::Checkbox("##sps-enabled", &copy.enabled);
        Menu::Row("Physics mode");
        const char* modes[]{ "Automatic - follow arousal", "Always soft - use SMP", "Always erect - use CBPC" };
        changed |= ImGuiMCP::Combo("##sps-mode", &copy.mode, modes, 3);
        Menu::EndRows();
    }
    if (copy.mode == 0)
        Menu::Note("SPS goes erect when arousal reaches the value on the Erection page. No arousal mod is needed in the other modes.");
    else
        Menu::Note(copy.mode == 1 ? "The player stays soft (SMP) until you change the mode." :
                                     "The player stays erect (CBPC) until you change the mode.");

    SectionHeading("PAGES");
    const char* guide[][2]{
        { "Erection", "when SPS goes erect, and how fast" },
        { "Angles", "where the shaft points when soft, erect and in scenes" },
        { "Scenes", "SexLab and OStim behaviour, and SexLab futa" },
        { "NPCs", "give chosen NPCs full SPS physics" },
        { "Help", "setup check, tests, support report and settings file" },
    };
    for (const auto& [page, text] : guide) {
        ImGuiMCP::Bullet();
        ImGuiMCP::TextColored(Menu::kAccent, "%s", page);
        ImGuiMCP::SameLine();
        ImGuiMCP::TextColored(Menu::kMuted, "- %s", text);
    }
    ImGuiMCP::Spacing();
    if (ImGuiMCP::SmallButton("Refresh status"))
        if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask([] { QueryArousal(true); QuerySexLab(); QuerySexLabRole(); QueryOStimRole(); Evaluate(); });

    if (changed) SaveSettingsAndApply(copy, previous);
}

// ---- Erection ---------------------------------------------------------------
void __stdcall RenderErection() {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const Settings previous = copy;
    const auto ownership = ownershipController.Read();
    bool changed = false;
    const bool automatic = copy.mode == 0;

    Menu::Title("Erection", "When SPS switches to erect physics, and how fast the angle moves.");
    if (!automatic)
        Menu::Warn("Physics mode is not Automatic (Overview), so arousal is not used. The timing below still applies.");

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

    if (changed) SaveSettingsAndApply(copy, previous);
}

// ---- Angles -----------------------------------------------------------------
void __stdcall RenderAngles() {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const Settings previous = copy;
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

    if (changed) SaveSettingsAndApply(copy, previous);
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
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const Settings previous = copy;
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

    if (changed) SaveSettingsAndApply(copy, previous);
}

// ---- NPCs -------------------------------------------------------------------
void __stdcall RenderNPCs() {
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const Settings previous = copy;
    bool changed = false;

    Menu::Title("NPCs", "Pick NPCs for full SPS physics. Everyone else keeps their arousal mod's behaviour.");
    if (!copy.enabled)
        Menu::Warn("SPS is turned off on the Overview page, so NPC control is off.");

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

    if (changed) SaveSettingsAndApply(copy, previous);
}

// ---- Help -------------------------------------------------------------------
void __stdcall RenderHelp() {
    Diagnostics d;
    { std::scoped_lock lock(diagnosticsLock); d = diagnostics; }
    Settings copy;
    { std::scoped_lock lock(settingsLock); copy = settings; }
    const Settings previous = copy;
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
    if (ImGuiMCP::Button("Reload settings")) ReloadSettingsFromDisk();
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

    if (changed) SaveSettingsAndApply(copy, previous);
}

void RegisterMenu() {
    if (!SKSEMenuFramework::IsInstalled()) { Record("SKSE Menu Framework not found", true); return; }
    SKSEMenuFramework::SetSection(kName);
    SKSEMenuFramework::AddSectionItem("Overview", RenderOverview);
    SKSEMenuFramework::AddSectionItem("Erection", RenderErection);
    SKSEMenuFramework::AddSectionItem("Angles", RenderAngles);
    SKSEMenuFramework::AddSectionItem("Scenes", RenderScenes);
    SKSEMenuFramework::AddSectionItem("NPCs", RenderNPCs);
    SKSEMenuFramework::AddSectionItem("Help", RenderHelp);
}
