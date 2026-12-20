#pragma once

#include "Catalog.h"
#include "Theme.h"

#include <span>
#include <string>

// The reusable controls of the SPS menu. Every control is built on a standard
// ImGui item, so mouse, keyboard and gamepad keep working; only the look is ours.
namespace SPS::Menu::Ui {

// Call once per frame, inside Theme::Scope, before any other widget.
void BeginFrame(bool animations);
// The text height times `factor`: the unit for every size in Theme.h.
float Em(float factor = 1.0F);
// An icon followed by a space, or nothing when the font has no icons.
std::string Icon(const char* icon);

// Moves a value towards `target` over about 150 ms and returns it. Starts at the
// target the first time, and whenever the item was not drawn last frame.
float Animate(const char* id, float target);
// Makes the next Animate call for this id start from `value`.
void RestartAnimation(const char* id, float value);

enum class Tone { muted, dim, accent, good, warn, bad };
const Theme::Color& ToneColor(Tone tone);

// ---- Text --------------------------------------------------------------------
void Heading(const char* title, const char* subtitle);
void Note(const std::string& text, Tone tone = Tone::muted);  // Wraps.
void Label(const std::string& text, const Theme::Color& color);  // One line.
// Shortens the text with "..." so it fits the width.
std::string Fit(const std::string& text, float width);
// For the item drawn last, also when it is greyed out.
void Tooltip(const std::string& tip, const std::string& defaultText = {}, const char* blocked = nullptr);

// ---- Containers -----------------------------------------------------------------
// A panel that grows to fit its content.
void BeginCard(const char* id);
void EndCard();
// A clickable heading. Returns true when it was clicked.
bool SectionHeader(const char* title, bool open);

// ---- Status ------------------------------------------------------------------
void Pill(const std::string& text, Tone tone);
float PillWidth(const std::string& text);

struct BarMark {
    float value;
};

struct Bar {
    const char* id;
    std::string label;
    float value{ 0.0F };
    float maximum{ 100.0F };
    std::string text;  // Shown on the right, for example "42 / 100".
    Tone tone{ Tone::accent };
    bool known{ true };  // False draws an empty bar: there is nothing to show yet.
    std::span<const BarMark> marks{};
};

// Read-only bar with an animated fill.
void StatusBar(const Bar& bar);
// The same bar with a knob. Returns true while the value is being dragged.
bool LiveBar(const Bar& bar, int& value);

// ---- Controls ------------------------------------------------------------------
enum class ButtonKind { primary, quiet };
bool Button(const char* id, const std::string& label, const char* icon = nullptr,
    ButtonKind kind = ButtonKind::primary);
float ButtonWidth(const std::string& label, const char* icon = nullptr);
// Space between two groups inside a card.
void Gap();
// Keeps the next item on this line when `width` still fits.
void SameLineIfRoom(float width);

bool Toggle(const char* id, bool& value);
// More than ten choices get a filter box.
bool Dropdown(const char* id, int& index, std::span<const char* const> names);
// Slider plus a box for typing an exact value. `format` carries the unit.
bool Slider(const char* id, float& value, float minimum, float maximum, float step, const char* format);

// ---- Settings rows ----------------------------------------------------------------
// Label on the left, control on the right, then a reset button when the value
// is not the default. Use between BeginRows and EndRows.
struct Row {
    const char* id;
    std::string label;
    std::string tip;
    std::string defaultText;
    bool changed{ false };
    const char* blocked{ nullptr };  // Why the control does nothing right now.
};

bool BeginRows(const char* id);
void EndRows();
void BeginRow(const Row& row);
// Returns true when reset was pressed.
bool EndRow(const Row& row);

// Rows for a catalogue setting. `value` must be a field of `draft`.
bool ToggleRow(Core::Settings& draft, const char* entry, bool& value, const char* blocked = nullptr);
bool DropdownRow(Core::Settings& draft, const char* entry, int& value, std::span<const char* const> names,
    const char* blocked = nullptr);

// ---- Search jump -----------------------------------------------------------------
// Scrolls to the control with this catalogue id and flashes it.
void Highlight(const char* entry);
// Call right after drawing a control that is not a settings row.
void HighlightTarget(const char* entry);

}
