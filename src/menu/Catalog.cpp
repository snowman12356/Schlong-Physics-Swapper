#include "Catalog.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace SPS::Menu {

namespace {

using Core::Settings;

constexpr std::array<PageInfo, kPageCount> kPages{ {
    { "dashboard", "Dashboard" },
    { "erection", "Erection" },
    { "angles", "Angles" },
    { "scenes", "Scenes" },
    { "npcs", "NPCs" },
    { "help", "Help" },
    { "settings", "Settings" },
} };

template <auto... Members>
bool Same(const Settings& a, const Settings& b)
{
    return ((a.*Members == b.*Members) && ...);
}

template <auto... Members>
void Assign(Settings& to, const Settings& from)
{
    ((to.*Members = from.*Members), ...);
}

template <auto Member>
std::string ShowToggle(const Settings& value)
{
    return value.*Member ? "On" : "Off";
}

template <auto Member>
std::string ShowNumber(const Settings& value)
{
    return std::to_string(std::lround(static_cast<float>(value.*Member)));
}

template <auto Member>
std::string ShowMinutes(const Settings& value)
{
    return std::to_string(value.*Member) + " min";
}

template <auto Member>
std::string ShowSeconds(const Settings& value)
{
    return std::to_string(value.*Member) + " s";
}

template <auto Member>
std::string ShowMilliseconds(const Settings& value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f s", static_cast<double>(value.*Member) / 1000.0);
    return text;
}

template <std::size_t Count>
std::string NameAt(const std::array<const char*, Count>& names, int index)
{
    return names[static_cast<std::size_t>(std::clamp(index, 0, static_cast<int>(Count) - 1))];
}

std::string ShowMode(const Settings& value) { return NameAt(kModeNames, value.mode); }
std::string ShowReceiving(const Settings& value) { return NameAt(kReceivingNames, value.sexLabBottomBehavior); }
std::string ShowMethod(const Settings& value) { return NameAt(kMethodNames, MethodChoice(value.bendMethod)); }
std::string ShowSoftAngle(const Settings& value)
{
    return value.flaccidAngleControl && value.flaccidBend > 0 ? std::to_string(value.flaccidBend) :
        std::string("0 (normal hanging)");
}

// The stored values 0 and 2 both mean automatic, so they are not a difference.
bool SameMethod(const Settings& a, const Settings& b)
{
    return MethodChoice(a.bendMethod) == MethodChoice(b.bendMethod);
}

template <auto Member>
constexpr Entry Toggle(const char* id, Page page, const char* section, const char* label, const char* tip)
{
    return { id, page, section, label, tip, &Same<Member>, &Assign<Member>, &ShowToggle<Member> };
}

template <auto Member>
constexpr Entry Number(const char* id, Page page, const char* section, const char* label, const char* tip)
{
    return { id, page, section, label, tip, &Same<Member>, &Assign<Member>, &ShowNumber<Member> };
}

constexpr Entry Action(const char* id, Page page, const char* section, const char* label, const char* tip)
{
    return { id, page, section, label, tip };
}

const std::array kEntries{
    // Dashboard
    Action("arousal", Page::dashboard, "Status", "Arousal",
        "The player's live arousal from your arousal mod."),
    Action("angle-stage", Page::dashboard, "Status", "Angle stage",
        "The angle SPS last applied, from 0 (straight out) to 20 (highest)."),
    Action("bones", Page::dashboard, "Status", "Physics bones",
        "How many of the six shaft bones SPS found on the player. All six are needed."),
    Toggle<&Settings::enabled>("enabled", Page::dashboard, "Main", "Enable SPS",
        "Turn SPS off to leave the schlong to your other mods."),
    Entry{ "mode", Page::dashboard, "Main", "Physics mode",
        "Automatic goes erect when arousal reaches the value on the Erection page. The other two ignore arousal and need no arousal mod.",
        &Same<&Settings::mode>, &Assign<&Settings::mode>, &ShowMode },
    Action("test-soft", Page::dashboard, "Quick actions", "Test soft",
        "Forces soft physics (SMP) for 10 seconds, then normal control resumes. Close the menu to watch it."),
    Action("test-erect", Page::dashboard, "Quick actions", "Test erect",
        "Forces erect physics (CBPC) for 10 seconds, then normal control resumes. Close the menu to watch it."),
    Action("repair", Page::dashboard, "Quick actions", "Repair physics",
        "Applies the physics state SPS expects again. Use it when the shaft looks stuck or stiff."),
    Action("refresh", Page::dashboard, "Quick actions", "Refresh status",
        "Reads arousal and the current scene again now."),

    // Erection
    Number<&Settings::threshold>("threshold", Page::erection, "When", "Erect at arousal",
        "SPS switches to erect physics once arousal reaches this value."),
    Number<&Settings::hysteresis>("hysteresis", Page::erection, "When", "Soft return gap",
        "Arousal must fall this far below the erect value before SPS goes soft again. Widen it if the shaft flickers."),
    Toggle<&Settings::arousalBasedErection>("rise-with-arousal", Page::erection, "When", "Rise with arousal",
        "The angle follows arousal from a start value up to the erect value, instead of rising all at once."),
    Number<&Settings::erectionStartArousal>("rise-start", Page::erection, "When", "Start rising at",
        "The arousal at which the angle starts to rise."),
    Entry{ "rise-time", Page::erection, "How fast", "Rise time",
        "Time for the full climb from the lowest to the highest angle.",
        &Same<&Settings::erectionDurationMs, &Settings::gradualErection>,
        &Assign<&Settings::erectionDurationMs, &Settings::gradualErection>,
        &ShowMilliseconds<&Settings::erectionDurationMs> },
    Entry{ "fall-time", Page::erection, "How fast", "Fall time",
        "Time for the full fall back to the lowest angle.",
        &Same<&Settings::softeningDurationMs>, &Assign<&Settings::softeningDurationMs>,
        &ShowMilliseconds<&Settings::softeningDurationMs> },
    Action("preview", Page::erection, "How fast", "Preview rise and fall",
        "Plays the rise with the current timing. Available while erect."),
    Toggle<&Settings::realisticTiming>("realistic-timing", Page::erection, "Realistic timing", "Realistic timing",
        "Erections last 5 to 30 game minutes, a different length each time. When arousal reaches 100 the timer starts, and when it ends arousal goes back to 0."),
    Toggle<&Settings::randomErections>("random", Page::erection, "Random erections", "Allow random erections",
        "Now and then the player becomes erect for a while, whatever the arousal."),
    Entry{ "random-min", Page::erection, "Random erections", "Shortest gap",
        "The shortest wait between two random erections.",
        &Same<&Settings::randomErectionMinMinutes>, &Assign<&Settings::randomErectionMinMinutes>,
        &ShowMinutes<&Settings::randomErectionMinMinutes> },
    Entry{ "random-max", Page::erection, "Random erections", "Longest gap",
        "The longest wait between two random erections.",
        &Same<&Settings::randomErectionMaxMinutes>, &Assign<&Settings::randomErectionMaxMinutes>,
        &ShowMinutes<&Settings::randomErectionMaxMinutes> },
    Entry{ "random-duration", Page::erection, "Random erections", "Lasts",
        "How long a random erection lasts.",
        &Same<&Settings::randomErectionDurationSeconds>, &Assign<&Settings::randomErectionDurationSeconds>,
        &ShowSeconds<&Settings::randomErectionDurationSeconds> },

    // Angles
    Number<&Settings::erectBend>("erect-angle", Page::angles, "Positions", "Erect angle",
        "0 points straight out. 20 is the highest position the skeleton offers."),
    Entry{ "soft-angle", Page::angles, "Positions", "Soft angle",
        "0 keeps the normal hanging position. Other values need SOS AE or the SPS pose angle.",
        &Same<&Settings::flaccidBend, &Settings::flaccidAngleControl>,
        &Assign<&Settings::flaccidBend, &Settings::flaccidAngleControl>, &ShowSoftAngle },
    Toggle<&Settings::useSexLabBend>("scene-angle-on", Page::angles, "Positions", "Own angle in scenes",
        "Use a different erect angle during SexLab and OStim scenes."),
    Number<&Settings::sexLabBend>("scene-angle", Page::angles, "Positions", "Scene erect angle",
        "The erect angle used during SexLab and OStim scenes."),
    Action("reapply-angle", Page::angles, "Positions", "Reapply angle",
        "Sends the current angle again. Only needed if the angle looks stale."),
    Toggle<&Settings::positionControl>("position-control", Page::angles, "Advanced", "Let SPS control the angle",
        "Off leaves the angle to SOS, TNG or your other mods. Physics switching still works."),
    Entry{ "method", Page::angles, "Advanced", "Method",
        "How SPS moves the shaft. Automatic picks the best one for your setup.",
        &SameMethod, &Assign<&Settings::bendMethod>, &ShowMethod },
    Toggle<&Settings::animatePosition>("animate", Page::angles, "Advanced", "Smooth angle changes",
        "Moves to a new angle in steps instead of jumping."),
    Toggle<&Settings::bounceGuard>("bounce-guard", Page::angles, "Advanced", "Stop repeated bouncing",
        "Pauses automatic angle repairs for a moment if the angle keeps being reset."),

    // Scenes
    Toggle<&Settings::sexLabOverride>("sexlab", Page::scenes, "Frameworks", "Manage SexLab scenes",
        "SPS decides soft or erect during SexLab scenes."),
    Toggle<&Settings::sexLabRoleSwitching>("sexlab-role", Page::scenes, "Frameworks", "Follow the SexLab role",
        "Erect when the player's penis is used, the receiving choice otherwise."),
    Toggle<&Settings::ostimOverride>("ostim", Page::scenes, "Frameworks", "Manage OStim scenes",
        "SPS decides soft or erect during OStim scenes."),
    Toggle<&Settings::ostimRoleSwitching>("ostim-role", Page::scenes, "Frameworks", "Follow the OStim role",
        "Erect when the player's penis is used, the receiving choice otherwise."),
    Entry{ "receiving", Page::scenes, "When receiving", "Receiving / bottom",
        "What happens when the player is not the one using their penis.",
        &Same<&Settings::sexLabBottomBehavior>, &Assign<&Settings::sexLabBottomBehavior>, &ShowReceiving },
    Action("futa", Page::scenes, "SexLab futa", "SexLab futa",
        "Make, undo or force futa in SexLab for you and your managed NPCs."),

    // NPCs
    Toggle<&Settings::managedNpcEnabled>("managed", Page::npcs, "Managed NPCs", "Managed NPCs",
        "A managed NPC switches soft or erect from its own arousal, goes erect when its penis is used in a scene, and is remembered in this save."),
    Toggle<&Settings::managedNpcUpToEight>("managed-eight", Page::npcs, "Managed NPCs", "Allow up to 8",
        "The default limit is 1. Each managed NPC runs its own physics handoffs."),
    Action("managed-add", Page::npcs, "Managed NPCs", "Add NPC in crosshair",
        "Manages the NPC you are looking at."),
    Action("nearby", Page::npcs, "Nearby", "Nearby NPCs",
        "Pick a nearby NPC to manage."),
    Toggle<&Settings::basicNpcProviderSosDisabled>("basic-confirm", Page::npcs, "Other NPCs (simple poses)",
        "OSL's SOS control is off", "Confirms you turned off Enable SOS in OSL Aroused."),
    Toggle<&Settings::basicNpcEnabled>("basic", Page::npcs, "Other NPCs (simple poses)", "Pose other NPCs",
        "Poses nearby NPCs from their arousal without switching their physics. Turning this off leaves their last pose."),

    // Help
    Action("check-setup", Page::help, "Setup", "Check setup again", "Scans your mods and physics files again."),
    Action("record", Page::help, "Support report", "Record 30 seconds",
        "Records what SPS does for 30 seconds and saves it to a file."),
    Action("report", Page::help, "Support report", "Copy or save report",
        "A report with SPS settings, detected mods and file names."),
    Action("settings-file", Page::help, "Settings file", "Open or reload settings file",
        "Rarely changed values live only in the file. Reload applies your edits without restarting."),
    Action("recommended", Page::help, "Settings file", "Restore recommended",
        "Puts the recommended values back. Your erect angle and arousal value stay."),
    Toggle<&Settings::resetSMPAfterLoad>("reset-load", Page::help, "Recovery options", "Refresh physics after loading",
        "Recommended. Rebuilds the soft physics a few seconds after a save loads."),
    Toggle<&Settings::equipmentChangeRecovery>("equip-recovery", Page::help, "Recovery options",
        "Refresh after outfit changes", "Recommended. Reconnects physics after armour or the schlong changes."),
    Toggle<&Settings::verboseLogging>("verbose", Page::help, "Extra logging", "Write more detail to the log",
        "Only while investigating a problem: it makes a much larger log file."),

    // Settings
    Action("ui-scale", Page::settings, "Menu look", "Menu size",
        "Makes the text and controls of this menu smaller or larger. 100% fits your screen resolution."),
    Action("animations", Page::settings, "Menu look", "Animations",
        "Short fades and sliding bars in this menu."),
};

std::string Lower(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

std::vector<std::string> Words(std::string_view query)
{
    std::vector<std::string> words;
    std::string current;
    for (const char c : Lower(query)) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!current.empty()) words.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) words.push_back(current);
    return words;
}

}

const PageInfo& InfoOf(Page page)
{
    return kPages[static_cast<std::size_t>(std::clamp(static_cast<int>(page), 0, static_cast<int>(kPageCount) - 1))];
}

Page PageFromId(std::string_view id)
{
    for (std::size_t i = 0; i < kPages.size(); ++i)
        if (id == kPages[i].id) return static_cast<Page>(i);
    return Page::dashboard;
}

std::span<const Entry> Entries()
{
    return kEntries;
}

const Entry* Find(std::string_view id)
{
    const auto found = std::ranges::find_if(kEntries, [id](const Entry& entry) { return id == entry.id; });
    return found == kEntries.end() ? nullptr : &*found;
}

std::vector<const Entry*> Search(std::string_view query)
{
    const auto words = Words(query);
    if (words.empty()) return {};
    const auto allIn = [&words](const std::string& where) {
        return std::ranges::all_of(words, [&where](const std::string& word) {
            return where.find(word) != std::string::npos;
        });
    };
    std::vector<const Entry*> byLabel, byText;
    for (const auto& entry : kEntries) {
        const auto label = Lower(entry.label);
        if (allIn(label))
            byLabel.push_back(&entry);
        else if (allIn(label + '\n' + Lower(entry.tip) + '\n' + Lower(entry.section) + '\n' +
                     Lower(InfoOf(entry.page).label)))
            byText.push_back(&entry);
    }
    byLabel.insert(byLabel.end(), byText.begin(), byText.end());
    return byLabel;
}

std::string DescribeChange(const Settings& before, const Settings& after)
{
    std::string text;
    int others = 0;
    for (const auto& entry : kEntries) {
        if (!entry.IsSetting() || entry.same(before, after)) continue;
        if (text.empty())
            text = std::string(entry.label) + ": " + entry.show(before) + " to " + entry.show(after);
        else
            ++others;
    }
    if (others > 0) text += " and " + std::to_string(others) + " more";
    return text;
}

int MethodChoice(int storedMethod)
{
    return storedMethod == 1 ? 1 : storedMethod == 3 ? 2 : 0;
}

int StoredMethod(int choice)
{
    return choice == 1 ? 1 : choice == 2 ? 3 : 2;
}

}
