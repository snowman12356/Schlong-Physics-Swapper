#include "menu/Catalog.h"
#include "menu/MenuPrefs.h"
#include "menu/SettingsDraft.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using SPS::Core::Settings;
int failures = 0;

void Expect(bool condition, std::string_view name)
{
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << name << '\n';
    }
}

// Every field the menu can write, each moved away from its default.
Settings Changed()
{
    Settings s;
    s.enabled = !s.enabled;
    s.basicNpcEnabled = !s.basicNpcEnabled;
    s.basicNpcProviderSosDisabled = !s.basicNpcProviderSosDisabled;
    s.managedNpcEnabled = !s.managedNpcEnabled;
    s.managedNpcUpToEight = !s.managedNpcUpToEight;
    s.threshold = 45.0F;
    s.hysteresis = 9.0F;
    s.mode = 1;
    s.erectBend = 3;
    s.flaccidAngleControl = !s.flaccidAngleControl;
    s.flaccidBend = 4;
    s.sexLabOverride = !s.sexLabOverride;
    s.sexLabRoleSwitching = !s.sexLabRoleSwitching;
    s.sexLabBottomBehavior = 2;
    s.ostimOverride = !s.ostimOverride;
    s.ostimRoleSwitching = !s.ostimRoleSwitching;
    s.resetSMPAfterLoad = !s.resetSMPAfterLoad;
    s.positionControl = !s.positionControl;
    s.bendMethod = 3;
    s.animatePosition = !s.animatePosition;
    s.gradualErection = !s.gradualErection;
    s.arousalBasedErection = !s.arousalBasedErection;
    s.erectionStartArousal = 31.0F;
    s.erectionDurationMs = 7000;
    s.softeningDurationMs = 9000;
    s.realisticTiming = !s.realisticTiming;
    s.randomErections = !s.randomErections;
    s.randomErectionMinMinutes = 7;
    s.randomErectionMaxMinutes = 77;
    s.randomErectionDurationSeconds = 33;
    s.equipmentChangeRecovery = !s.equipmentChangeRecovery;
    s.bounceGuard = !s.bounceGuard;
    s.useSexLabBend = !s.useSexLabBend;
    s.sexLabBend = 2;
    s.verboseLogging = !s.verboseLogging;
    return s;
}

void TestCatalog()
{
    using namespace SPS::Menu;
    const Settings defaults;
    Settings reset = Changed();
    std::set<std::string_view> ids;
    for (const auto& entry : Entries()) {
        Expect(ids.insert(entry.id).second, std::string("duplicate id ") + entry.id);
        Expect(entry.label[0] && entry.tip[0] && entry.section[0], std::string("text missing for ") + entry.id);
        if (!entry.IsSetting()) continue;
        Expect(entry.assign && entry.show, std::string("incomplete setting ") + entry.id);
        Expect(!entry.same(defaults, Changed()), std::string("change not seen for ") + entry.id);
        Expect(!entry.show(defaults).empty(), std::string("no default text for ") + entry.id);
        entry.assign(reset, defaults);
        Expect(entry.same(reset, defaults), std::string("reset failed for ") + entry.id);
    }
    // Resetting every entry must reach every field the menu can write. This
    // fails when a control is added to the menu but not to the catalogue.
    Expect(reset == defaults, "every menu setting is covered by a catalogue reset");

    Settings legacy;
    legacy.bendMethod = 0;
    Expect(Find("method")->same(legacy, defaults), "stored methods 0 and 2 are both automatic");
    for (int choice = 0; choice < 3; ++choice)
        Expect(MethodChoice(StoredMethod(choice)) == choice, "method choice survives the round trip");
    Expect(StoredMethod(0) == 2, "automatic is never stored as the experimental pose angle");
    Expect(Find("no-such-setting") == nullptr, "unknown id finds nothing");
    Expect(PageFromId("npcs") == Page::npcs, "page id round trip");
    Expect(PageFromId("gone") == Page::dashboard, "unknown page falls back to the Dashboard");
}

void TestSearch()
{
    using namespace SPS::Menu;
    Expect(Search("").empty() && Search("   ").empty(), "an empty search finds nothing");
    const auto erect = Search("ERECT at");
    Expect(!erect.empty() && std::string_view(erect.front()->id) == "threshold", "label match comes first, any case");
    bool byTip = false;
    for (const auto* entry : Search("flickers")) byTip |= std::string_view(entry->id) == "hysteresis";
    Expect(byTip, "tooltip text is searched");
    Expect(Search("zzzz").empty(), "nonsense finds nothing");
}

void TestDescribe()
{
    using SPS::Menu::DescribeChange;
    Settings before, after;
    Expect(DescribeChange(before, after).empty(), "no change has no text");
    after.threshold = 45.0F;
    Expect(DescribeChange(before, after) == "Erect at arousal: 60 to 45", "one change is named with both values");
    after.hysteresis = 8.0F;
    Expect(DescribeChange(before, after) == "Erect at arousal: 60 to 45 and 1 more", "further changes are counted");
}

void TestDraft()
{
    using SPS::Menu::SettingsDraft;
    Settings live;
    SettingsDraft draft;
    Expect(draft.Read() == SettingsDraft::State::saved && !draft.CanUndo(), "a new draft is clean");
    Expect(!draft.TakeReady(false), "nothing to hand over without an edit");

    Settings edit = draft.View(live);
    edit.threshold = 50.0F;
    draft.Edit(edit);
    Expect(!draft.TakeReady(true), "a held control is not handed over");
    edit.threshold = 40.0F;
    draft.Edit(edit);
    Expect(draft.Read() == SettingsDraft::State::editing, "a held control shows as unsaved");
    const auto ticket = draft.TakeReady(false);
    Expect(ticket.has_value(), "releasing the control hands the edit over");
    Expect(!draft.TakeReady(false), "an edit is handed over once");
    Expect(draft.View(live).threshold == 40.0F, "the menu keeps the edit while it is queued");

    const auto value = draft.Begin(*ticket);
    Expect(value && value->threshold == 40.0F, "the last value of the drag is applied");
    const Settings previous = live;
    live = *value;
    draft.Finish(*ticket, previous);
    Expect(draft.Read() == SettingsDraft::State::saved, "a finished edit is saved");
    Expect(draft.CanUndo(), "a finished edit can be undone");

    draft.RequestUndo();
    const auto undoTicket = draft.TakeReady(false);
    const auto undone = undoTicket ? draft.Begin(*undoTicket) : std::nullopt;
    Expect(undone && undone->threshold == 60.0F, "undo restores the value from before the drag");
    draft.Finish(*undoTicket, live);
    live = *undone;
    Expect(!draft.CanUndo(), "an undo is not itself undoable");

    // A new edit made while the first is still queued replaces it.
    edit = draft.View(live);
    edit.mode = 1;
    draft.Edit(edit);
    const auto first = draft.TakeReady(false);
    edit.mode = 2;
    draft.Edit(edit);
    Expect(!draft.Begin(*first), "a replaced hand-over does nothing");
    const auto second = draft.TakeReady(false);
    Expect(second && draft.Begin(*second)->mode == 2, "the newer edit is applied");

    // A new edit made while the first is being applied is kept.
    edit.mode = 0;
    draft.Edit(edit);
    draft.Finish(*second, live);
    Expect(draft.Read() == SettingsDraft::State::editing && draft.View(live).mode == 0, "a later edit is not lost");
    const auto third = draft.TakeReady(false);
    draft.Finish(*third, live);
    Expect(draft.CanUndo(), "undo available before an outside reload");
    draft.ForgetUndo();
    Expect(!draft.CanUndo(), "an outside reload drops the undo step");

    draft.Edit(live);
    const auto same = draft.TakeReady(false);
    draft.Discard(*same);
    Expect(draft.Read() == SettingsDraft::State::saved && !draft.CanUndo(), "an edit without a change leaves no undo step");
}

void TestPrefs()
{
    using namespace SPS::Menu;
    const auto folder = fs::temp_directory_path() / ("sps-menu-tests-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto file = folder / "menu.ini";
    Expect(LoadPrefs(file) == Prefs{}, "a missing file gives the defaults");
    Prefs prefs;
    prefs.uiScale = 1.25F;
    prefs.animations = false;
    prefs.page = "npcs";
    prefs.sections["erection.when"] = false;
    prefs.sections["angles.advanced"] = true;
    Expect(SavePrefs(file, prefs), "preferences are written");
    Expect(LoadPrefs(file) == prefs, "preferences survive a save and load");
    std::ofstream(file, std::ios::trunc) << "[Menu]\nScale=90\nPage=gone\n";
    Expect(LoadPrefs(file).uiScale == kMaximumUiScale, "an extreme size is pulled back into range");
    std::error_code ec;
    fs::remove_all(folder, ec);
}

}

int main()
{
    TestCatalog();
    TestSearch();
    TestDescribe();
    TestDraft();
    TestPrefs();
    if (failures) {
        std::cerr << failures << " menu model check(s) failed\n";
        return 1;
    }
    std::cout << "Menu model tests passed\n";
    return 0;
}
