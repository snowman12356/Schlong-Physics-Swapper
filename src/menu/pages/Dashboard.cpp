#include "Pages.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace SPS::Menu {

namespace {

using Clock = std::chrono::steady_clock;

Ui::Tone ToneOf(Snapshot::Level level)
{
    return level == Snapshot::Level::good ? Ui::Tone::good : level == Snapshot::Level::waiting ? Ui::Tone::warn :
        Ui::Tone::bad;
}

void PillOnLine(const std::string& text, Ui::Tone tone)
{
    Ui::SameLineIfRoom(Ui::PillWidth(text));
    Ui::Pill(text, tone);
}

int Seconds(std::int64_t milliseconds)
{
    return static_cast<int>((std::max<std::int64_t>(0, milliseconds) + 999) / 1000);
}

// The value the player just dragged to. The arousal mod answers a moment later;
// until then the bar shows the requested value instead of jumping back.
struct ArousalEdit {
    int value{ 0 };
    bool dragging{ false };
    bool sent{ false };
    Clock::time_point sentAt{};
    Clock::time_point drawnAt{};
};

void DrawArousal(PageContext& page, const Snapshot& live)
{
    static ArousalEdit edit;
    const auto& draft = page.draft;
    const bool automatic = draft.mode == 0;
    const int reading = static_cast<int>(std::lround(live.arousal));
    const auto now = Clock::now();
    // The menu was closed or on another page in between. A drag that was never
    // let go must not set arousal now, perhaps in another save.
    if (now - edit.drawnAt > std::chrono::milliseconds(500)) edit = {};
    edit.drawnAt = now;
    if (edit.sent && ((live.arousalValid && std::abs(reading - edit.value) <= 1) ||
                         now - edit.sentAt > std::chrono::seconds(3)))
        edit.sent = false;
    const bool own = edit.dragging || edit.sent;
    if (!own) edit.value = reading;

    const float softBelow = std::max(0.0F, draft.threshold - draft.hysteresis);
    const std::array marks{ Ui::BarMark{ softBelow }, Ui::BarMark{ draft.threshold } };
    Ui::Bar bar{ .id = "arousal", .label = "Arousal" };
    bar.value = static_cast<float>(edit.value);
    bar.known = live.arousalValid || own;
    bar.text = bar.known ? std::to_string(edit.value) + " / 100" :
        live.arousalWritable ? "No reading yet" : "Waiting for the arousal mod";
    if (automatic) {
        bar.marks = marks;
        bar.tone = bar.value >= draft.threshold ? Ui::Tone::good :
            bar.value < softBelow ? Ui::Tone::dim : Ui::Tone::accent;
    } else {
        bar.tone = Ui::Tone::muted;
    }

    if (live.arousalWritable) {
        if (Ui::LiveBar(bar, edit.value)) edit.dragging = true;
        Ui::Tooltip("The player's live arousal. Drag to set it in OSL Aroused; it is applied when you let go.");
    } else {
        Ui::StatusBar(bar);
        Ui::Tooltip(Find("arousal")->tip);
    }
    Ui::HighlightTarget("arousal");
    if (edit.dragging && !ImGuiMCP::IsAnyItemActive()) {
        edit.dragging = false;
        edit.sent = true;
        edit.sentAt = now;
        page.host.queue([write = page.host.writeArousal, value = static_cast<float>(edit.value)] { write(value); });
    }
    Ui::Note(!automatic ? "Not used: the physics mode below is not Automatic." :
        "Erect at " + std::to_string(std::lround(draft.threshold)) + ", soft again below " +
            std::to_string(std::lround(softBelow)) + ".");
}

void DrawAngle(const PageContext& page, const Snapshot& live)
{
    Ui::Bar bar{ .id = "angle", .label = "Angle stage", .maximum = 20.0F };
    const std::array target{ Ui::BarMark{ static_cast<float>(live.targetAngle) } };
    bar.known = page.draft.positionControl && live.appliedAngle >= 0;
    bar.value = static_cast<float>(std::max(0, live.appliedAngle));
    if (!page.draft.positionControl) bar.text = "Left to your other mods";
    else if (live.appliedAngle < 0) bar.text = "Not set yet";
    else if (live.angleMoving) {
        bar.text = std::to_string(live.appliedAngle) + " / 20, moving to " + std::to_string(live.targetAngle);
        bar.marks = target;
    } else {
        bar.text = std::to_string(live.appliedAngle) + " / 20";
    }
    Ui::StatusBar(bar);
    Ui::Tooltip(Find("angle-stage")->tip);
    Ui::HighlightTarget("angle-stage");
}

void DrawBones(const Snapshot& live)
{
    Ui::Bar bar{ .id = "bones", .label = "Physics bones", .maximum = 6.0F };
    bar.known = live.setupChecked;
    bar.value = static_cast<float>(live.bonesFound);
    bar.text = live.setupChecked ? std::to_string(live.bonesFound) + " / 6" : "Checking";
    bar.tone = live.bonesFound == 6 ? Ui::Tone::good : Ui::Tone::bad;
    Ui::StatusBar(bar);
    Ui::Tooltip(Find("bones")->tip);
    Ui::HighlightTarget("bones");
}

void DrawCountdown(const char* id, const char* label, std::int64_t leftMs, int totalSeconds)
{
    if (leftMs <= 0) return;
    Ui::Gap();
    Ui::Bar bar{ .id = id, .label = label };
    bar.maximum = static_cast<float>(std::max<std::int64_t>(leftMs, totalSeconds * 1000LL));
    bar.value = static_cast<float>(leftMs);
    bar.text = std::to_string(Seconds(leftMs)) + " s left";
    Ui::StatusBar(bar);
}

void DrawStatus(PageContext& page)
{
    if (!page.live) {
        Ui::Note("Waiting for the game to answer...");
        return;
    }
    const auto& live = *page.live;
    Ui::Pill(live.status, ToneOf(live.statusLevel));
    PillOnLine(live.physics, live.physicsLevel == Snapshot::Level::good ? Ui::Tone::accent : ToneOf(live.physicsLevel));
    PillOnLine(live.scene, live.sceneLevel == Snapshot::Level::good ? Ui::Tone::muted : ToneOf(live.sceneLevel));
    Ui::Gap();
    DrawArousal(page, live);
    Ui::Gap();
    DrawAngle(page, live);
    Ui::Gap();
    DrawBones(live);

    const auto now = page.host.nowMs();
    if (live.activeTest >= 0)
        DrawCountdown("test", live.activeTest == 1 ? "Erect test" : "Soft test", live.testUntilMs - now, 10);
    DrawCountdown("recording", "Recording for the support report", live.recordingUntilMs - now, 30);
    DrawCountdown("random", "Random erection", live.randomUntilMs - now, live.randomSeconds);
    DrawCountdown("erection", "Erection timer", live.erectionUntilMs - now, live.erectionSeconds);
}

void DrawMain(PageContext& page)
{
    auto& draft = page.draft;
    if (Ui::BeginRows("##rows")) {
        (void)Ui::ToggleRow(draft, "enabled", draft.enabled);
        (void)Ui::DropdownRow(draft, "mode", draft.mode, kModeNames,
            draft.enabled ? nullptr : "Does nothing while SPS is turned off.");
        Ui::EndRows();
    }
    if (!draft.enabled) Ui::Note("SPS is off. Your other mods control the schlong.", Ui::Tone::warn);
    else if (draft.mode == 1) Ui::Note("The player stays soft (SMP) until you change the mode.");
    else if (draft.mode == 2) Ui::Note("The player stays erect (CBPC) until you change the mode.");
}

void ActionButton(PageContext& page, const char* entry, void (*action)(), Ui::ButtonKind kind, bool first = false)
{
    const auto* info = Find(entry);
    if (!first) Ui::SameLineIfRoom(Ui::ButtonWidth(info->label));
    if (Ui::Button(entry, info->label, nullptr, kind)) page.host.queue(action);
    Ui::Tooltip(info->tip);
    Ui::HighlightTarget(entry);
}

void DrawQuickActions(PageContext& page)
{
    ActionButton(page, "test-soft", page.host.testSoft, Ui::ButtonKind::primary, true);
    ActionButton(page, "test-erect", page.host.testErect, Ui::ButtonKind::primary);
    ActionButton(page, "repair", page.host.repair, Ui::ButtonKind::primary);
    ActionButton(page, "refresh", page.host.refresh, Ui::ButtonKind::quiet);
    if (page.live && page.live->queuedAction >= 0) {
        const char* names[]{ "soft test", "erect test", "repair" };
        Ui::Note(std::string("Waiting for the game to run the ") + names[std::min(page.live->queuedAction, 2)] + "...",
            Ui::Tone::warn);
    }
}

void DrawWarning(PageContext& page)
{
    if (!page.live || page.live->warnings == 0) return;
    Ui::BeginCard("##warning");
    Ui::Note(Ui::Icon(Theme::kIconWarning) + page.live->firstWarning, Ui::Tone::warn);
    const auto more = page.live->warnings - 1;
    if (Ui::Button("open-help", more == 0 ? std::string("Open Help") :
            "Open Help (" + std::to_string(more) + " more)", nullptr, Ui::ButtonKind::quiet))
        page.open(Page::help);
    Ui::EndCard();
}

}

void DrawDashboard(PageContext& page)
{
    Ui::Heading("Dashboard", "Soft physics when relaxed, erect physics when aroused.");
    DrawWarning(page);
    if (BeginSection(page, Page::dashboard, "Status")) {
        DrawStatus(page);
        EndSection();
    }
    if (BeginSection(page, Page::dashboard, "Main")) {
        DrawMain(page);
        EndSection();
    }
    if (BeginSection(page, Page::dashboard, "Quick actions")) {
        DrawQuickActions(page);
        EndSection();
    }
}

}
