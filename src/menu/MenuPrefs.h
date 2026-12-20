#pragma once

#include <filesystem>
#include <map>
#include <string>

namespace SPS::Menu {

inline constexpr float kMinimumUiScale = 0.7F;
inline constexpr float kMaximumUiScale = 1.5F;

// How the menu looks and where the player left it. Kept in its own file so
// SchlongPhysicsSwapper.ini only holds what changes the mod.
struct Prefs {
    float uiScale{ 1.0F };
    bool animations{ true };
    std::string page{ "dashboard" };
    std::map<std::string, bool> sections;  // Section id -> open.

    bool operator==(const Prefs&) const = default;
};

// Missing files, keys and unusable values give the defaults.
Prefs LoadPrefs(const std::filesystem::path& path);
bool SavePrefs(const std::filesystem::path& path, const Prefs& prefs);

}
