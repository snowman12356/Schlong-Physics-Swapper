#include "Panel.h"

#include "FrameworkExports.h"
#include "SettingsDraft.h"
#include "Theme.h"
#include "Widgets.h"
#include "pages/Pages.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>

namespace SPS::Menu {

using namespace ImGuiMCP;
namespace Draw = ImGuiMCP::ImDrawListManager;

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kSnapshotInterval = std::chrono::milliseconds(100);
constexpr std::int64_t kAbandonedAfterMs = 500;

Host host;
SettingsDraft draft;

// Menu thread only.
Prefs prefs;
Prefs savedPrefs;
char searchText[64]{};
std::string shownAction;
std::string seenAction;

// Shared with the game thread.
std::mutex sharedLock;
std::shared_ptr<const Snapshot> snapshot;
std::optional<std::string> newNote;
std::atomic<bool> snapshotQueued{ false };
std::atomic<std::int64_t> lastFrameMs{ 0 };
Clock::time_point snapshotAsked{};

std::int64_t SteadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// Game thread.
void ApplyTicket(std::uint64_t ticket)
{
    const auto value = draft.Begin(ticket);
    if (!value) return;
    const auto previous = host.readSettings();
    if (*value == previous) {
        // Dragged back to where it was: nothing to save or undo.
        draft.Discard(ticket);
        return;
    }
    host.applySettings(*value, previous);
    draft.Finish(ticket, previous);
    auto note = DescribeChange(previous, *value);
    std::scoped_lock lock(sharedLock);
    newNote = note.empty() ? std::string("Settings changed") : std::move(note);
}

void RequestSnapshot()
{
    const auto now = Clock::now();
    if (now - snapshotAsked < kSnapshotInterval || snapshotQueued.exchange(true)) return;
    snapshotAsked = now;
    host.queue([] {
        auto next = std::make_shared<const Snapshot>(host.takeSnapshot());
        {
            std::scoped_lock lock(sharedLock);
            snapshot = std::move(next);
        }
        snapshotQueued.store(false);
    });
}

void SavePrefsIfChanged()
{
    if (prefs == savedPrefs || IsAnyItemActive()) return;
    savedPrefs = prefs;
    host.queue([copy = prefs] { (void)SavePrefs(host.prefsPath, copy); });
}

void OpenPage(Page page)
{
    prefs.page = InfoOf(page).id;
    searchText[0] = '\0';
}

void JumpTo(const Entry& entry)
{
    OpenPage(entry.page);
    prefs.sections[SectionKey(entry.page, entry.section)] = true;
    Ui::Highlight(entry.id);
}

const char* IconOf(Page page)
{
    constexpr std::array icons{ Theme::kIconDashboard, Theme::kIconErection, Theme::kIconAngles, Theme::kIconScenes,
        Theme::kIconNpcs, Theme::kIconHelp, Theme::kIconSettings };
    static_assert(icons.size() == kPageCount);
    return icons[static_cast<std::size_t>(page)];
}

// ---- Top strip ----------------------------------------------------------------
void DrawTopStrip(const Core::Settings& settings)
{
    const float spacing = Ui::Em(Theme::kItemSpacingX);
    const float top = GetCursorPosY();
    const float left = GetCursorPosX(), right = left + GetContentRegionAvail().x;
    const bool searching = searchText[0] != '\0';
    const char* clearText = Ui::Icon(Theme::kIconClose).empty() ? "x" : "";
    const float clear = searching ? Ui::ButtonWidth(clearText, Theme::kIconClose) + spacing : 0.0F;
    const float box = std::clamp((right - left) * Theme::kSearchShare, Ui::Em(Theme::kSearchMinimumWidth),
        Ui::Em(Theme::kSearchWidth));

    // The name gives way first, then the version disappears.
    const char* state = settings.enabled ? "ON" : "OFF";
    const float room = right - left - box - clear - Ui::PillWidth(state) - spacing * 2.0F;
    const auto name = Ui::Fit(host.name, std::max(0.0F, room));
    const float nameWidth = CalcTextSize(name.c_str()).x;
    AlignTextToFramePadding();
    Ui::Label(name, Theme::kAccent);
    SameLine(0.0F, spacing);
    if (nameWidth + spacing + CalcTextSize(host.version).x <= room) {
        Ui::Label(host.version, Theme::kTextMuted);
        SameLine(0.0F, spacing);
    }
    SetCursorPosY(top + (GetFrameHeight() - GetFontSize()) * 0.5F - Ui::Em(Theme::kPillPaddingY));
    Ui::Pill(state, settings.enabled ? Ui::Tone::good : Ui::Tone::warn);

    SameLine();
    SetCursorPosX(right - box - clear);
    SetCursorPosY(top);
    SetNextItemWidth(box);
    const auto hint = Ui::Icon(Theme::kIconSearch) + "Search settings";
    (void)InputTextWithHint("##search", hint.c_str(), searchText, sizeof(searchText));
    if (searching) {
        SameLine(0.0F, spacing);
        SetCursorPosY(top);
        if (Ui::Button("clear-search", clearText, Theme::kIconClose, Ui::ButtonKind::quiet)) searchText[0] = '\0';
        Ui::Tooltip("Clear the search");
    }
}

// ---- Page list ----------------------------------------------------------------
void DrawPageButton(Page page, bool active, bool iconsOnly, bool warn)
{
    const auto& info = InfoOf(page);
    PushID(info.id);
    const bool pressed = [&] {
        for (const int color : { ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive })
            PushStyleColor(color, Theme::kClear);
        const bool result = Button("##page", ImVec2{ GetContentRegionAvail().x, 0.0F });
        PopStyleColor(3);
        return result;
    }();
    const bool hovered = IsItemHovered();
    if (iconsOnly) Ui::Tooltip(info.label);
    const float lit = Ui::Animate("##lit", active ? 1.0F : hovered ? 0.5F : 0.0F);
    const float marker = Ui::Animate("##marker", active ? 1.0F : 0.0F);

    const auto minimum = GetItemRectMin(), maximum = GetItemRectMax();
    auto* list = GetWindowDrawList();
    const float rounding = Ui::Em(Theme::kRounding);
    Draw::AddRectFilled(list, minimum, maximum, GetColorU32(Theme::Fade(Theme::kRaised, lit)), rounding, 0);
    const float inset = (maximum.y - minimum.y) * 0.5F * (1.0F - marker * 0.6F);
    if (marker > 0.1F)
        Draw::AddRectFilled(list, ImVec2{ minimum.x, minimum.y + inset },
            ImVec2{ minimum.x + Ui::Em(Theme::kSidebarMarker), maximum.y - inset }, GetColorU32(Theme::kAccent),
            Ui::Em(Theme::kSidebarMarker) * 0.5F, 0);

    const auto icon = Ui::Icon(IconOf(page));
    const auto color = GetColorU32(Theme::Mix(Theme::kTextMuted, active ? Theme::kAccent : Theme::kText, lit));
    const float y = minimum.y + (maximum.y - minimum.y - GetFontSize()) * 0.5F;
    const float column = Ui::Em(Theme::kIconColumn);
    const float columnStart = iconsOnly ? minimum.x + (maximum.x - minimum.x - column) * 0.5F :
        minimum.x + Ui::Em(Theme::kSidebarMarker);
    // Without icons in the font the first letter stands in on a narrow list.
    const std::string sign = !icon.empty() ? IconOf(page) : iconsOnly ? std::string(info.label, 1) : std::string();
    if (!sign.empty())
        Draw::AddText(list, ImVec2{ columnStart + (column - CalcTextSize(sign.c_str()).x) * 0.5F, y }, color, sign.c_str());
    if (!iconsOnly) {
        const float textX = columnStart + (sign.empty() ? Ui::Em(Theme::kFramePaddingX) : column);
        Draw::AddText(list, ImVec2{ textX, y }, color, info.label);
    }
    if (warn) {
        const float dot = Ui::Em(Theme::kChangedDot);
        Draw::AddCircleFilled(list, ImVec2{ maximum.x - dot * 2.5F, minimum.y + dot * 2.5F }, dot,
            GetColorU32(Theme::kWarn), 0);
    }
    PopID();
    if (pressed) OpenPage(page);
}

// ---- Search results -------------------------------------------------------------
void DrawSearchResults()
{
    const auto found = Search(searchText);
    Ui::Heading("Search", found.empty() ? "Nothing matches. Try another word." : "Pick a result to go to it.");
    const Entry* chosen = nullptr;
    for (const auto* entry : found) {
        PushID(entry->id);
        Ui::BeginCard("##result");
        if (Ui::Button("go", entry->label, IconOf(entry->page), Ui::ButtonKind::quiet)) chosen = entry;
        SameLine();
        AlignTextToFramePadding();
        Ui::Label(std::string(InfoOf(entry->page).label) + ", " + entry->section, Theme::kTextMuted);
        Ui::Note(entry->tip);
        Ui::EndCard();
        PopID();
    }
    if (chosen) JumpTo(*chosen);
}

// ---- Status bar ----------------------------------------------------------------
void DrawStatusStrip(const Snapshot* live)
{
    AlignTextToFramePadding();
    const bool failed = live && live->saveFailed;
    switch (draft.Read()) {
    case SettingsDraft::State::editing: Ui::Label("Unsaved", Theme::kWarn); break;
    case SettingsDraft::State::saving: Ui::Label("Saving...", Theme::kWarn); break;
    default:
        Ui::Label(failed ? "Could not save" : "Saved", failed ? Theme::kBad : Theme::kGood);
        break;
    }
    Ui::Tooltip(failed ? "The settings file could not be written. Check that SchlongPhysicsSwapper.ini is not read-only. "
                         "The change works until you quit." :
        "Changes are saved as soon as you let go of a control.");

    const std::size_t warnings = live ? live->warnings : 0;
    const std::string warningText = std::to_string(warnings) + (warnings == 1 ? " warning" : " warnings");
    const float undoWidth = Ui::ButtonWidth("Undo", Theme::kIconUndo);
    const float warningWidth = warnings ? Ui::ButtonWidth(warningText, Theme::kIconWarning) : 0.0F;
    const float spacing = Ui::Em(Theme::kItemSpacingX);
    SameLine(0.0F, spacing * 2.0F);
    const float right = GetCursorPosX() + GetContentRegionAvail().x;
    const float buttons = right - undoWidth - (warnings ? warningWidth + spacing : 0.0F);
    const float room = buttons - spacing * 2.0F - GetCursorPosX();
    if (!shownAction.empty() && room > Ui::Em(4.0F)) {
        Ui::Label(Ui::Fit(shownAction, room), Theme::kTextMuted);
        Ui::Tooltip(shownAction);
        SameLine();
    }
    SetCursorPosX(buttons);
    BeginDisabled(!draft.CanUndo());
    if (Ui::Button("undo", "Undo", Theme::kIconUndo, Ui::ButtonKind::quiet)) draft.RequestUndo();
    EndDisabled();
    Ui::Tooltip("Takes back the last settings change.", {},
        draft.CanUndo() ? nullptr : "There is no change to take back.");
    if (warnings) {
        SameLine(0.0F, spacing);
        if (Ui::Button("warnings", warningText, Theme::kIconWarning, Ui::ButtonKind::quiet)) OpenPage(Page::help);
        Ui::Tooltip(live->firstWarning);
    }
}

void UpdateShownAction(const Snapshot* live)
{
    // Whichever came last: an SPS event, or a change made in this menu.
    if (live && live->lastAction != seenAction) {
        seenAction = live->lastAction;
        shownAction = seenAction;
    }
    std::scoped_lock lock(sharedLock);
    if (newNote) shownAction = std::move(*newNote);
    newNote.reset();
}

void DrawPanel()
{
    const auto settings = DraftSettings();
    auto edited = settings;
    std::shared_ptr<const Snapshot> live;
    {
        std::scoped_lock lock(sharedLock);
        live = snapshot;
    }
    UpdateShownAction(live.get());

    const auto page = PageFromId(prefs.page);
    const float strip = GetFrameHeight() + GetStyle()->WindowPadding.y * 2.0F;
    const float spacing = Ui::Em(Theme::kItemSpacingY);
    const bool iconsOnly = GetContentRegionAvail().x < Ui::Em(Theme::kSidebarIconsBelow);
    constexpr int fixed = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NavFlattened;
    constexpr int padded = ImGuiChildFlags_AlwaysUseWindowPadding;

    PushStyleColor(ImGuiCol_ChildBg, Theme::kPanel);
    (void)BeginChild("##top", ImVec2{ 0.0F, strip }, padded, fixed);
    DrawTopStrip(settings);
    EndChild();

    const float body = std::max(Ui::Em(4.0F), GetContentRegionAvail().y - strip - spacing);
    const float sidebar = Ui::Em(iconsOnly ? Theme::kSidebarIconWidth : Theme::kSidebarWidth) +
        GetStyle()->WindowPadding.x;
    (void)BeginChild("##pages", ImVec2{ sidebar, body }, padded, ImGuiWindowFlags_NavFlattened);
    for (std::size_t i = 0; i < kPageCount; ++i) {
        const auto item = static_cast<Page>(i);
        DrawPageButton(item, item == page && !searchText[0], iconsOnly,
            item == Page::help && live && live->warnings > 0);
    }
    EndChild();
    PopStyleColor();

    SameLine();
    // Each page keeps its own scroll position, and fades in when it is opened.
    const bool searching = searchText[0] != '\0';
    const std::string contentId = std::string("##content-") + (searching ? "search" : InfoOf(page).id);
    static std::string shownContent;
    if (shownContent != contentId) {
        shownContent = contentId;
        Ui::RestartAnimation("##page-fade", 0.0F);
    }
    PushStyleVar(ImGuiStyleVar_Alpha, GetStyle()->Alpha * std::clamp(Ui::Animate("##page-fade", 1.0F), 0.05F, 1.0F));
    (void)BeginChild(contentId.c_str(), ImVec2{ 0.0F, body }, padded, ImGuiWindowFlags_NavFlattened);
    if (searching) {
        DrawSearchResults();
    } else if (const auto old = host.oldPages[static_cast<std::size_t>(page)]) {
        old();
    } else {
        PageContext context{ edited, prefs, live.get(), host, OpenPage };
        if (page == Page::settings) DrawMenuSettings(context);
        else DrawDashboard(context);
    }
    EndChild();
    PopStyleVar();
    if (edited != settings) draft.Edit(edited);

    PushStyleColor(ImGuiCol_ChildBg, Theme::kPanel);
    (void)BeginChild("##status", ImVec2{ 0.0F, strip }, padded, fixed);
    DrawStatusStrip(live.get());
    EndChild();
    PopStyleColor();
}

void __stdcall RenderPanel()
{
    lastFrameMs.store(SteadyMs());
    RequestSnapshot();
    {
        const Theme::Scope theme(prefs.uiScale);
        Ui::BeginFrame(prefs.animations);
        PushStyleColor(ImGuiCol_ChildBg, Theme::kBackground);
        (void)BeginChild("##sps-panel", ImVec2{ 0.0F, 0.0F },
            ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NavFlattened);
        PopStyleColor();
        DrawPanel();
        EndChild();
    }
    if (const auto ticket = draft.TakeReady(IsAnyItemActive())) host.queue([id = *ticket] { ApplyTicket(id); });
    SavePrefsIfChanged();
}

}

std::string SectionKey(Page owner, const char* title)
{
    std::string key = std::string(InfoOf(owner).id) + ".";
    for (const char* c = title; *c; ++c) {
        const auto letter = static_cast<unsigned char>(*c);
        if (std::isalnum(letter)) key.push_back(static_cast<char>(std::tolower(letter)));
        else if (key.back() != '-' && key.back() != '.') key.push_back('-');
    }
    return key;
}

bool BeginSection(PageContext& page, Page owner, const char* title, bool openAtFirst)
{
    const auto key = SectionKey(owner, title);
    const auto stored = page.prefs.sections.find(key);
    bool open = stored == page.prefs.sections.end() ? openAtFirst : stored->second;
    if (Ui::SectionHeader(title, open)) {
        open = !open;
        page.prefs.sections[key] = open;
        PushID(key.c_str());
        Ui::RestartAnimation("##open", 0.0F);
        PopID();
    }
    if (!open) return false;
    PushID(key.c_str());
    PushStyleVar(ImGuiStyleVar_Alpha, GetStyle()->Alpha * std::clamp(Ui::Animate("##open", 1.0F), 0.05F, 1.0F));
    Ui::BeginCard("##card");
    return true;
}

void EndSection()
{
    Ui::EndCard();
    PopStyleVar();
    PopID();
}

const char* Register(const Host& source)
{
    for (const char* name : kFrameworkExports)
        if (!GetMenuFrameworkFunction<void*>(name)) return name;
    host = source;
    prefs = savedPrefs = LoadPrefs(host.prefsPath);
    SKSEMenuFramework::SetSection(host.name);
    SKSEMenuFramework::AddSectionItem("Control panel", RenderPanel);
    return nullptr;
}

Core::Settings DraftSettings()
{
    return draft.View(host.readSettings());
}

void EditSettings(const Core::Settings& value)
{
    draft.Edit(value);
}

void SettingsReplaced()
{
    draft.ForgetUndo();
}

void ApplyAbandonedEdit()
{
    if (draft.Read() != SettingsDraft::State::editing || SteadyMs() - lastFrameMs.load() < kAbandonedAfterMs) return;
    if (const auto ticket = draft.TakeReady(false)) ApplyTicket(*ticket);
}

}
