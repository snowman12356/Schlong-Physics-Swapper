#pragma once

#include "Settings.h"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace SPS::Menu {

enum class Page : int { dashboard, erection, angles, scenes, npcs, help, settings };
inline constexpr std::size_t kPageCount = 7;

struct PageInfo {
    const char* id;     // Stable name, stored in the menu preferences file.
    const char* label;
};

const PageInfo& InfoOf(Page page);
// The page with this id, or the Dashboard when the id is unknown.
Page PageFromId(std::string_view id);

// One control of the menu. The label, tooltip, default value, reset, search and
// "what changed" text all come from here, so they cannot drift apart.
//
// Settings have the three functions at the end. Actions (buttons) and live
// values have none: they are listed so search can find them.
struct Entry {
    const char* id;
    Page page;
    const char* section;  // Heading the control sits under.
    const char* label;
    const char* tip;
    bool (*same)(const Core::Settings&, const Core::Settings&) { nullptr };
    void (*assign)(Core::Settings& to, const Core::Settings& from) { nullptr };
    std::string (*show)(const Core::Settings&) { nullptr };

    [[nodiscard]] bool IsSetting() const { return same != nullptr; }
};

std::span<const Entry> Entries();
const Entry* Find(std::string_view id);

// Every word of the query must appear in the label, tooltip, section or page
// name. Label matches come first. An empty query finds nothing.
std::vector<const Entry*> Search(std::string_view query);

// "Erect at arousal: 60 to 45", with "and 2 more" when several settings differ.
// Empty when nothing the menu shows has changed.
std::string DescribeChange(const Core::Settings& before, const Core::Settings& after);

// Choices shown by the dropdowns. The index is the stored value except where a
// helper below maps it.
inline constexpr std::array kModeNames{ "Automatic - follow arousal", "Always soft - use SMP",
    "Always erect - use CBPC" };
inline constexpr std::array kReceivingNames{ "Keep the state from before the scene", "Follow live arousal",
    "Always stay soft (SMP)", "Always stay erect (CBPC)" };
inline constexpr std::array kMethodNames{ "Choose automatically", "SOS / TNG animation stages",
    "SPS pose angle (experimental)" };

// Position/Method as stored: 0 (old native value) and 2 are automatic, 1 is the
// animation stages and 3 the pose angle.
int MethodChoice(int storedMethod);
int StoredMethod(int choice);

}
