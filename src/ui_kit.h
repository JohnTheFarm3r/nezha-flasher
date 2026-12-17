#pragma once
#include <string>
#include <vector>

#include "imgui.h"

namespace ui {

extern float g_scale;
inline float S(float v) { return v * g_scale; }

namespace col {
inline const ImU32 bg = IM_COL32(0x0f, 0x11, 0x15, 255);
inline const ImU32 panel = IM_COL32(0x13, 0x16, 0x1c, 255);
inline const ImU32 card = IM_COL32(0x17, 0x1a, 0x21, 255);
inline const ImU32 raised = IM_COL32(0x1e, 0x22, 0x2b, 255);
inline const ImU32 sel = IM_COL32(0x1e, 0x24, 0x30, 255);
inline const ImU32 well = IM_COL32(0x0b, 0x0d, 0x11, 255);
inline const ImU32 border = IM_COL32(0x26, 0x2b, 0x36, 255);
inline const ImU32 text = IM_COL32(0xe6, 0xe8, 0xec, 255);
inline const ImU32 muted = IM_COL32(0x8b, 0x93, 0xa3, 255);
inline const ImU32 label = IM_COL32(0x5f, 0x67, 0x78, 255);
inline const ImU32 accent = IM_COL32(0x5b, 0x8c, 0xff, 255);
inline const ImU32 accentHover = IM_COL32(0x74, 0x9e, 0xff, 255);
inline const ImU32 danger = IM_COL32(0xf0, 0x52, 0x52, 255);
inline const ImU32 dangerBg = IM_COL32(0x3a, 0x1d, 0x22, 255);
inline const ImU32 ok = IM_COL32(0x3e, 0xcf, 0x8e, 255);
inline const ImU32 warn = IM_COL32(0xf5, 0xa5, 0x24, 255);
}  // namespace col

// Icon code points of Segoe Fluent Icons / Segoe MDL2 Assets.
namespace icon {
inline const char* home = "\xee\xa0\x8f";       // E80F
inline const char* download = "\xee\xa2\x96";   // E896
inline const char* chip = "\xee\xa5\x90";       // E950
inline const char* save = "\xee\x9d\x8e";       // E74E
inline const char* phone = "\xee\xa3\xaa";      // E8EA
inline const char* settings = "\xee\x9c\x93";   // E713
inline const char* check = "\xee\x9c\xbe";      // E73E
inline const char* cross = "\xee\x9c\x91";      // E711
inline const char* refresh = "\xee\x9c\xac";    // E72C
inline const char* folder = "\xee\xa2\xb7";     // E8B7
inline const char* warning = "\xee\x9e\xba";    // E7BA
inline const char* info = "\xee\xa5\x86";       // E946
inline const char* power = "\xee\x9f\xa8";      // E7E8
}  // namespace icon

struct Fonts {
    ImFont* regular = nullptr;
    ImFont* semibold = nullptr;
    ImFont* bold = nullptr;
    ImFont* mono = nullptr;
};
extern Fonts g_fonts;

void LoadFonts();
void ApplyStyle();

float TextTopFor(float cy);  // top y that centers the current font's capitals on cy
void IconAt(ImDrawList* dl, ImVec2 center, const char* glyph, float size, ImU32 color);  // centered on the glyph's ink
void Text(const std::string& s, ImU32 color = col::text, ImFont* font = nullptr, float size = 0);
void TextWrapped(const std::string& s, ImU32 color = col::muted, float size = 0);
void Heading(const std::string& title, const std::string& subtitle = "");
void SectionLabel(const char* s);

// Cards: BeginCard reserves an auto-height child with a rounded background.
void BeginCard(const char* id, float width = 0, float height = 0, bool highlight = false, ImU32 bg = col::card);
void EndCard();

bool Button(const char* label, bool primary = false, float width = 0, bool enabled = true, bool danger = false);
bool IconButton(const char* icon, const char* tooltip);
bool Toggle(const char* id, bool* v, bool enabled = true);
bool ToggleRow(const char* id, bool* v, const std::string& title, const std::string& sub, ImU32 titleColor = col::text);
float AvailW();  // width left inside the current card, or the window
bool OptionRow(const char* id, const std::string& title, const std::string& sub, bool selected, bool enabled = true);
bool Tabs(const char* id, const std::vector<std::string>& items, int* index);
bool Radio(const char* label, bool selected);
void Pill(const std::string& text, ImU32 bg, ImU32 fg);
void ProgressBar(float fraction, float height = 8);
void Field(const char* key, const std::string& value, ImU32 color = col::text);
void FieldGrid(const std::vector<std::pair<std::string, std::string>>& cells, int columns);
bool NavItem(const char* icon, const char* label, bool active, bool dot = false);
void Spinner(float radius);

}  // namespace ui
