#pragma once

#include "menu/Panel.h"
#include "menu/Widgets.h"

#include <functional>

namespace SPS::Menu {

// What a page gets to draw with. Pages change `draft` and `prefs`; the panel
// notices the difference and applies it.
struct PageContext {
    Core::Settings& draft;
    Prefs& prefs;
    const Snapshot* live;  // Null until the game thread answered for the first time.
    const Host& host;
    std::function<void(Page)> open;
};

void DrawDashboard(PageContext& page);
void DrawMenuSettings(PageContext& page);

// A collapsible card that remembers whether it was open. Draw its content, then
// call EndSection, only when this returns true.
bool BeginSection(PageContext& page, Page owner, const char* title, bool openAtFirst = true);
void EndSection();
std::string SectionKey(Page owner, const char* title);

}
