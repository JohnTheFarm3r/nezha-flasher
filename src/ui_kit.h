#pragma once
#include <string>
#include <vector>

#include "imgui.h"

namespace ui {

extern float g_scale;      // layout scale: g_userScale when set, otherwise the display DPI
extern float g_dpi;        // Windows display scale of the monitor
extern float g_userScale;  // interface size from Settings, 0 follows Windows
extern float g_fontScale;  // text size from Settings
extern bool g_styleDirty;  // set when a scale changed; the style is rebuilt before the next frame
inline float S(float v) { return v * g_scale; }
#ifdef __ANDROID__
inline void UpdateScale() { g_scale = g_userScale > 0 ? g_dpi * g_userScale : g_dpi; }  // relative to the screen density
#else
inline void UpdateScale() { g_scale = g_userScale > 0 ? g_userScale : g_dpi; }
#endif

namespace col {
inline const ImU32 bg = IM_COL32(0x0a, 0x0b, 0x0d, 255);         // window
inline const ImU32 side = IM_COL32(0x0f, 0x10, 0x13, 255);       // sidebar, wells
inline const ImU32 card = IM_COL32(0x14, 0x15, 0x18, 255);
inline const ImU32 raised = IM_COL32(0x1a, 0x1b, 0x1f, 255);     // secondary buttons, hover
inline const ImU32 selected = IM_COL32(0x24, 0x26, 0x2b, 255);   // active segment
inline const ImU32 line = IM_COL32(0x24, 0x26, 0x2b, 255);       // card borders
inline const ImU32 divider = IM_COL32(0x1f, 0x21, 0x25, 255);
inline const ImU32 border = IM_COL32(0x2e, 0x30, 0x36, 255);     // control borders
inline const ImU32 logBg = IM_COL32(0x0d, 0x0e, 0x10, 255);
inline const ImU32 text = IM_COL32(0xed, 0xee, 0xf0, 255);
inline const ImU32 text2 = IM_COL32(0xa1, 0xa4, 0xab, 255);
inline const ImU32 text3 = IM_COL32(0x85, 0x89, 0x93, 255);
inline const ImU32 faint = IM_COL32(0x6b, 0x6f, 0x78, 255);      // disabled text
inline const ImU32 accent = IM_COL32(0x34, 0xd3, 0xb0, 255);
inline const ImU32 accentHover = IM_COL32(0x5e, 0xe3, 0xc6, 255);
inline const ImU32 accentText = IM_COL32(0x5e, 0xe3, 0xc6, 255);
inline const ImU32 onAccent = IM_COL32(0x06, 0x2a, 0x22, 255);
inline const ImU32 accentSoft = IM_COL32(0x34, 0xd3, 0xb0, 31);
inline const ImU32 accentFaint = IM_COL32(0x34, 0xd3, 0xb0, 15);
inline const ImU32 accentEdge = IM_COL32(0x34, 0xd3, 0xb0, 90);
inline const ImU32 warn = IM_COL32(0xf5, 0xb9, 0x4a, 255);
inline const ImU32 warnSoft = IM_COL32(0xf5, 0xb9, 0x4a, 22);
inline const ImU32 warnEdge = IM_COL32(0xf5, 0xb9, 0x4a, 64);
inline const ImU32 danger = IM_COL32(0xf2, 0x71, 0x6b, 255);
inline const ImU32 dangerText = IM_COL32(0xf4, 0x8d, 0x88, 255);
inline const ImU32 dangerSoft = IM_COL32(0xf2, 0x71, 0x6b, 26);
inline const ImU32 dangerEdge = IM_COL32(0xf2, 0x71, 0x6b, 72);
inline const ImU32 onDanger = IM_COL32(0x2a, 0x09, 0x07, 255);
inline const ImU32 dangerBody = IM_COL32(0xf5, 0xc7, 0xc4, 255);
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
inline const char* bolt = "\xee\xa5\x85";       // E945
inline const char* copy = "\xee\xa3\x88";       // E8C8
inline const char* chevron = "\xee\x9d\xac";    // E76C
inline const char* repair = "\xee\xa4\x8f";     // E90F
inline const char* layers = "\xee\xa0\x9e";     // E81E
inline const char* document = "\xee\xa2\xa5";   // E8A5
inline const char* usb = "\xee\xa2\x8e";        // E88E
inline const char* erase = "\xee\x9d\x8d";      // E74D
inline const char* package = "\xee\x9e\xb8";    // E7B8
inline const char* heart = "\xee\xad\x91";      // EB51
}  // namespace icon

struct Fonts {
    ImFont* regular = nullptr;
    ImFont* medium = nullptr;
    ImFont* semibold = nullptr;
    ImFont* mono = nullptr;
};
extern Fonts g_fonts;

void LoadFonts();
void ApplyStyle();

// Text
float TextTopFor(float cy);  // top y that centers the current font's capitals on cy
void IconAt(ImDrawList* dl, ImVec2 center, const char* glyph, float size, ImU32 color);  // centered on the glyph's ink
void Text(const std::string& s, ImU32 color = col::text, ImFont* font = nullptr, float size = 0);
// One line centered on a row of the given height (unscaled), e.g. next to a Pill (21).
void TextInRow(const std::string& s, float rowHeight, ImU32 color = col::text, ImFont* font = nullptr, float size = 0);
void TextWrapped(const std::string& s, ImU32 color = col::text2, float size = 13, ImFont* font = nullptr);
void Mono(const std::string& s, ImU32 color = col::text2, float size = 12.5f);
void PageHeader(const std::string& title, const std::string& subtitle = "");
void SectionLabel(const char* s);  // small uppercase label
void Gap(float h);                 // vertical space in logical pixels
float AvailW();                    // width left inside the current card, or the window
std::string Ellipsize(const std::string& s, float width);  // cut to fit one line in the current font, ending in "..."

// Cards. pad is the inner padding. A card is one item, so SameLine works after it.
void BeginCard(const char* id, float width = 0, float pad = 18, ImU32 bg = col::card, ImU32 edge = col::line, float rounding = 12);
void EndCard();
void Divider();  // full-width line inside a card with padding 0

enum class Btn { Primary, Secondary, Ghost, Danger };
bool Button(const char* label, Btn kind = Btn::Secondary, float width = 0, bool enabled = true, float height = 38, const char* glyph = nullptr);
float ButtonWidth(const char* label, Btn kind = Btn::Secondary, const char* glyph = nullptr);  // natural width of Button
bool Link(const char* label, float size = 12.5f);

enum class Tone { Accent, AccentSolid, Neutral, Warn, Danger };

// Controls
bool Segmented(const char* id, const std::vector<std::string>& items, int* index, float width = 0, float height = 34);
bool Toggle(const char* id, bool* v, bool enabled = true);
bool ToggleRow(const char* id, bool* v, const std::string& title, const std::string& sub, ImU32 titleColor = col::text, bool enabled = true);
void RadioDot(ImDrawList* dl, ImVec2 center, bool on, bool enabled = true);
// Bordered choice with a radio dot, a title, a description and an optional badge.
float ChoiceCardHeight(const std::string& sub, float width, const std::string& title = "", const std::string& badge = "");
bool ChoiceCard(const char* id, const std::string& title, const std::string& sub, bool selected, float width, float height,
                const std::string& badge = "", bool enabled = true, bool monoSub = false);
// Rows of a bordered list, drawn inside BeginCard(.., pad 0).
bool ListRow(const char* id, const std::string& title, const std::string& sub, bool selected, bool enabled, const std::string& badge,
             Tone badgeTone, int index, int count);
bool CheckRow(const char* id, bool* v, const std::string& title, const std::string& sub, const std::string& badge, const std::string& right,
              int index, int count, bool monoSub = false);
// Path box with a button at its end. Returns true when the button is pressed.
// required: an empty box is shown as something still missing.
bool PathBox(const char* id, const char* glyph, const std::string& path, const char* button, const char* placeholder = "", bool required = true);

void Pill(const std::string& text, Tone tone);
float PillWidth(const std::string& text);
void Banner(const char* glyph, const std::string& text, Tone tone, float width = 0);
void ProgressBar(float fraction, float height = 8);
void StepNumber(const std::string& n, const std::string& title, const std::string& right = "");  // numbered section title
void Chips(const std::vector<std::string>& items, const std::string& highlight);
void FieldGrid(const std::vector<std::pair<std::string, std::string>>& cells, int columns, const std::vector<std::string>& monoKeys = {});
// Values of linkKeys are drawn as links. Returns the index of the link row clicked, or -1.
int KeyValueRows(const std::vector<std::pair<std::string, std::string>>& rows, int columns, const std::vector<std::string>& monoKeys = {},
                 float rowHeight = 44, const std::vector<std::string>& linkKeys = {});
bool NavItem(const char* glyph, const char* label, bool active, const char* badge = nullptr, bool enabled = true);
void Spinner(float radius);

}  // namespace ui
