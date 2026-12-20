#include "MenuPrefs.h"

#include <SimpleIni.h>

#include <algorithm>
#include <cmath>
#include <system_error>

namespace SPS::Menu {

Prefs LoadPrefs(const std::filesystem::path& path)
{
    Prefs prefs;
    CSimpleIniA ini;
    ini.SetUnicode();
    if (ini.LoadFile(path.string().c_str()) < SI_OK) return prefs;
    const auto scale = static_cast<float>(ini.GetDoubleValue("Menu", "Scale", prefs.uiScale));
    if (std::isfinite(scale)) prefs.uiScale = std::clamp(scale, kMinimumUiScale, kMaximumUiScale);
    prefs.animations = ini.GetBoolValue("Menu", "Animations", prefs.animations);
    prefs.page = ini.GetValue("Menu", "Page", prefs.page.c_str());
    CSimpleIniA::TNamesDepend keys;
    ini.GetAllKeys("OpenSections", keys);
    for (const auto& key : keys)
        prefs.sections[key.pItem] = ini.GetBoolValue("OpenSections", key.pItem, true);
    return prefs;
}

bool SavePrefs(const std::filesystem::path& path, const Prefs& prefs)
{
    CSimpleIniA ini;
    ini.SetUnicode();
    ini.SetSpaces(false);
    ini.SetDoubleValue("Menu", "Scale", prefs.uiScale,
        "; How the SPS menu looks. Safe to delete: the menu goes back to its defaults.");
    ini.SetBoolValue("Menu", "Animations", prefs.animations);
    ini.SetValue("Menu", "Page", prefs.page.c_str());
    for (const auto& [section, open] : prefs.sections) ini.SetBoolValue("OpenSections", section.c_str(), open);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    return ini.SaveFile(path.string().c_str()) >= SI_OK;
}

}
