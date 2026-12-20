#include "Pages.h"

#include <cmath>

namespace SPS::Menu {

void DrawMenuSettings(PageContext& page)
{
    Ui::Heading("Settings", "How this menu looks.");
    if (!BeginSection(page, Page::settings, "Menu look")) return;
    const Prefs defaults;
    if (Ui::BeginRows("##rows")) {
        // Applied on release: the slider would move under the pointer otherwise.
        static float percent = 100.0F;
        static bool dragging = false;
        if (!dragging) percent = page.prefs.uiScale * 100.0F;
        const auto* size = Find("ui-scale");
        const Ui::Row sizeRow{ size->id, size->label, size->tip, "100%", page.prefs.uiScale != defaults.uiScale };
        Ui::BeginRow(sizeRow);
        if (Ui::Slider("##value", percent, kMinimumUiScale * 100.0F, kMaximumUiScale * 100.0F, 5.0F, "%.0f%%"))
            dragging = true;
        if (Ui::EndRow(sizeRow)) {
            page.prefs.uiScale = defaults.uiScale;
            dragging = false;
        } else if (dragging && !ImGuiMCP::IsAnyItemActive()) {
            page.prefs.uiScale = std::round(percent) / 100.0F;
            dragging = false;
        }

        const auto* motion = Find("animations");
        const Ui::Row motionRow{ motion->id, motion->label, motion->tip, "On",
            page.prefs.animations != defaults.animations };
        Ui::BeginRow(motionRow);
        (void)Ui::Toggle("##value", page.prefs.animations);
        if (Ui::EndRow(motionRow)) page.prefs.animations = defaults.animations;
        Ui::EndRows();
    }
    EndSection();
}

}
