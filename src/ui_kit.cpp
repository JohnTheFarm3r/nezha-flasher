#include "ui_kit.h"

#include <windows.h>

#include <cmath>

#include "host.h"
#include "imgui_internal.h"
#ifdef __ANDROID__
#include "mobile.h"
#endif
#include "util.h"

namespace ui {

float g_scale = 1.0f;
float g_dpi = 1.0f;
float g_userScale = 0.0f;
float g_fontScale = 1.0f;
bool g_styleDirty = false;
Fonts g_fonts;

// ---------- fonts ----------

#ifdef __ANDROID__

// Fonts from the app's assets, with the system font for glyphs they do not have.
static ImFont* AddFont(const char* asset, float size, bool icons) {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    auto add = [&](const char* name, bool merge) -> ImFont* {
        int bytes = 0;
        void* data = mobile::Asset(name, bytes);
        if (!data) return nullptr;
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;  // kept in memory by mobile::Asset
        cfg.MergeMode = merge;
        return atlas->AddFontFromMemoryTTF(data, bytes, size, &cfg);
    };
    ImFont* f = add(asset, false);
    if (!f) f = atlas->AddFontDefault();
    if (icons) add("icons.ttf", true);
    const char* system = "/system/fonts/Roboto-Regular.ttf";
    if (FileExists(Widen(system))) {
        ImFontConfig cfg;
        cfg.MergeMode = true;
        atlas->AddFontFromFileTTF(system, size, &cfg);
    }
    return f;
}

void LoadFonts() {
    ImGui::GetIO().Fonts->Clear();
    g_fonts.regular = AddFont("Inter-Regular.ttf", 15.0f, true);
    g_fonts.medium = AddFont("Inter-Medium.ttf", 15.0f, true);
    g_fonts.semibold = AddFont("Inter-SemiBold.ttf", 15.0f, true);
    g_fonts.mono = AddFont("JetBrainsMono-Regular.ttf", 13.0f, false);
}

#else

static std::string FontPath(const wchar_t* name) {
    wchar_t dir[MAX_PATH];
    GetWindowsDirectoryW(dir, MAX_PATH);
    std::wstring p = std::wstring(dir) + L"\\Fonts\\" + name;
    return FileExists(p) ? Narrow(p) : std::string();
}

// Fonts compiled into the exe as RCDATA, see app.rc.
static bool FontResource(int id, void*& data, int& size) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));  // RT_RCDATA
    if (!r) return false;
    HGLOBAL g = LoadResource(nullptr, r);
    if (!g) return false;
    data = LockResource(g);
    size = (int)SizeofResource(nullptr, r);
    return data && size > 0;
}

static void Merge(const std::string& path, float size) {
    if (path.empty()) return;
    ImFontConfig cfg;
    cfg.MergeMode = true;
    ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), size, &cfg);
}

// Adds an embedded font, then Segoe icons and Segoe UI for glyphs it does not have.
static ImFont* AddFont(int id, const std::string& fallback, float size, bool icons) {
    ImGuiIO& io = ImGui::GetIO();
    ImFont* f = nullptr;
    void* data = nullptr;
    int bytes = 0;
    if (FontResource(id, data, bytes)) {
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;  // the resource stays mapped for the life of the process
        f = io.Fonts->AddFontFromMemoryTTF(data, bytes, size, &cfg);
    }
    if (!f) f = fallback.empty() ? io.Fonts->AddFontDefault() : io.Fonts->AddFontFromFileTTF(fallback.c_str(), size);
    if (icons) {
        std::string ic = FontPath(L"SegoeIcons.ttf");
        Merge(ic.empty() ? FontPath(L"segmdl2.ttf") : ic, size);
    }
    Merge(FontPath(L"segoeui.ttf"), size);
    return f;
}

void LoadFonts() {
    ImGui::GetIO().Fonts->Clear();
    std::string segoe = FontPath(L"segoeui.ttf");
    g_fonts.regular = AddFont(101, segoe, 15.0f, true);
    g_fonts.medium = AddFont(102, segoe, 15.0f, true);
    g_fonts.semibold = AddFont(103, FontPath(L"seguisb.ttf"), 15.0f, true);
    g_fonts.mono = AddFont(104, FontPath(L"consola.ttf"), 13.0f, false);
}

#endif

void ApplyStyle() {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowPadding = ImVec2(0, 0);
    s.WindowBorderSize = 0;
    s.ChildBorderSize = 0;
    s.FrameRounding = 8;
    s.ChildRounding = 12;
    s.PopupRounding = 12;
    s.ScrollbarRounding = 8;
    s.ScrollbarSize = 10;
    s.GrabRounding = 8;
    s.FramePadding = ImVec2(12, 9);
    s.ItemSpacing = ImVec2(12, 10);
    s.FontScaleDpi = g_scale;
    s.FontScaleMain = g_fontScale;
    s.ScaleAllSizes(g_scale);
    ImVec4* c = s.Colors;
    auto v = [](ImU32 u) { return ImGui::ColorConvertU32ToFloat4(u); };
    c[ImGuiCol_WindowBg] = v(col::bg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = v(col::card);
    c[ImGuiCol_Text] = v(col::text);
    c[ImGuiCol_TextDisabled] = v(col::faint);
    c[ImGuiCol_FrameBg] = v(col::side);
    c[ImGuiCol_FrameBgHovered] = v(col::side);
    c[ImGuiCol_FrameBgActive] = v(col::side);
    c[ImGuiCol_Border] = v(col::border);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = v(col::raised);
    c[ImGuiCol_ScrollbarGrabHovered] = v(col::border);
    c[ImGuiCol_ScrollbarGrabActive] = v(col::border);
    c[ImGuiCol_TextSelectedBg] = v(IM_COL32(0x34, 0xd3, 0xb0, 70));
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.02f, 0.03f, 0.72f);
    c[ImGuiCol_NavCursor] = v(col::accent);
}

// ---------- text ----------

static void Hand(bool hovered) {
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
}

float TextTopFor(float cy) {
    // Places the current font so the middle of its capital letters sits on cy.
    ImFontBaked* baked = ImGui::GetFontBaked();
    const ImFontGlyph* g = baked ? baked->FindGlyph((ImWchar)'H') : nullptr;
    if (!g) return IM_ROUND(cy - ImGui::GetFontSize() / 2);
    return IM_ROUND(cy - (g->Y0 + g->Y1) / 2);
}

void IconAt(ImDrawList* dl, ImVec2 center, const char* glyph, float size, ImU32 color) {
    ImFont* font = g_fonts.regular;
    unsigned int cp = 0;
    ImTextCharFromUtf8(&cp, glyph, nullptr);
    ImFontBaked* baked = font->GetFontBaked(S(size));
    const ImFontGlyph* g = baked ? baked->FindGlyph((ImWchar)cp) : nullptr;
    if (!g) return;
    float w = g->X1 - g->X0, h = g->Y1 - g->Y0;
    ImVec2 pos(IM_ROUND(center.x - w / 2 - g->X0), IM_ROUND(center.y - h / 2 - g->Y0));
    dl->AddText(font, S(size), pos, color, glyph);
}

// Draws text vertically centered on cy, in the current font.
static void DrawText(ImDrawList* dl, float x, float cy, ImU32 color, const std::string& s) {
    dl->AddText(ImVec2(IM_ROUND(x), TextTopFor(cy)), color, s.c_str());
}

void TextInRow(const std::string& s, float rowHeight, ImU32 color, ImFont* font, float size) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = S(rowHeight);
    ImGui::PushFont(font, size);
    float w = ImGui::CalcTextSize(s.c_str()).x;
    DrawText(ImGui::GetWindowDrawList(), p.x, p.y + h / 2, color, s);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(w, h));
}

void Text(const std::string& s, ImU32 color, ImFont* font, float size) {
    ImGui::PushFont(font, size);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(s.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void TextWrapped(const std::string& s, ImU32 color, float size, ImFont* font) {
    ImGui::PushFont(font, size);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    // Inside the current card, not the window, and never past a narrower wrap position set by the caller.
    float wrap = ImGui::GetCursorPosX() + AvailW();
    float outer = ImGui::GetCurrentWindow()->DC.TextWrapPos;
    if (outer > 0 && outer < wrap) wrap = outer;
    ImGui::PushTextWrapPos(wrap);
    ImGui::TextUnformatted(s.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void Mono(const std::string& s, ImU32 color, float size) { TextWrapped(s, color, size, g_fonts.mono); }

void PageHeader(const std::string& title, const std::string& subtitle) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(12), S(4)));
    Text(title, col::text, g_fonts.semibold, 22);
    if (kMobile && !subtitle.empty()) TextWrapped(subtitle, col::text2, 13.5f);
    else if (!subtitle.empty()) Text(subtitle, col::text2, nullptr, 13.5f);
    ImGui::PopStyleVar();
    Gap(10);
}

void SectionLabel(const char* s) { Text(s, col::text3, g_fonts.semibold, 11); }

void Gap(float h) { ImGui::Dummy(ImVec2(0, ImMax(0.0f, S(h) - ImGui::GetStyle().ItemSpacing.y))); }

// ---------- cards ----------

struct CardFrame {
    ImVec2 min;
    float width = 0, pad = 0, rounding = 0;
    ImU32 bg = 0, edge = 0;
    ImDrawListSplitter split;
};
static CardFrame g_cards[8];
static int g_cardDepth = 0;

float AvailW() {
    float avail = ImGui::GetContentRegionAvail().x;
    if (g_cardDepth > 0) {
        CardFrame& f = g_cards[g_cardDepth - 1];
        float inner = f.min.x + f.width - f.pad - ImGui::GetCursorScreenPos().x;
        if (inner < avail) avail = inner;
    }
    return avail > 0 ? avail : 0;
}

std::string Ellipsize(const std::string& s, float width) {
    if (s.empty() || ImGui::CalcTextSize(s.c_str()).x <= width) return s;
    const char* dots = "\xe2\x80\xa6";
    float dw = ImGui::CalcTextSize(dots).x;
    size_t lo = 0, hi = s.size();
    // Longest prefix that fits with the dots, on a UTF-8 character boundary.
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        while (mid > 0 && (s[mid] & 0xC0) == 0x80) mid--;
        if (mid <= lo) break;
        if (ImGui::CalcTextSize(s.c_str(), s.c_str() + mid).x + dw <= width) lo = mid;
        else hi = mid - 1;
    }
    while (lo > 0 && (s[lo] & 0xC0) == 0x80) lo--;
    std::string out = s.substr(0, lo);
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out + dots;
}

float ButtonWidth(const char* label, Btn kind, const char* glyph) {
    ImGui::PushFont(kind == Btn::Primary || kind == Btn::Danger ? g_fonts.semibold : g_fonts.medium, 13.5f);
    float w = ImGui::CalcTextSize(label, nullptr, true).x + (glyph ? S(24) : 0) + S(32);
    ImGui::PopFont();
    return w;
}

void BeginCard(const char* id, float width, float pad, ImU32 bg, ImU32 edge, float rounding) {
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    IM_ASSERT(g_cardDepth < 8);
    float w = width > 0 ? width : AvailW();  // measured in the parent, before this card exists
    CardFrame& f = g_cards[g_cardDepth++];
    f.min = ImGui::GetCursorScreenPos();
    f.width = w;
    f.pad = S(pad);
    f.bg = bg;
    f.edge = edge;
    f.rounding = S(rounding);
    f.split.Split(dl, 2);
    f.split.SetCurrentChannel(dl, 1);
    ImGui::BeginGroup();  // outer: the whole card is one item
    ImGui::BeginGroup();
    if (f.pad > 0) ImGui::Dummy(ImVec2(f.width, f.pad - ImGui::GetStyle().ItemSpacing.y));
    else ImGui::SetCursorScreenPos(f.min);
    if (f.pad > 0) ImGui::Indent(f.pad);  // Indent(0) would use the default spacing
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + f.width - f.pad * 2);
    ImGui::BeginGroup();
}

void EndCard() {
    CardFrame& f = g_cards[g_cardDepth - 1];
    ImGui::EndGroup();
    ImGui::PopTextWrapPos();
    if (f.pad > 0) ImGui::Unindent(f.pad);
    if (f.pad > 0) ImGui::Dummy(ImVec2(f.width, f.pad - ImGui::GetStyle().ItemSpacing.y));
    ImGui::EndGroup();
    ImVec2 max = ImGui::GetItemRectMax();
    max.x = f.min.x + f.width;
    ImGui::EndGroup();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    f.split.SetCurrentChannel(dl, 0);
    if ((f.bg >> IM_COL32_A_SHIFT) & 0xff) dl->AddRectFilled(f.min, max, f.bg, f.rounding);
    f.split.SetCurrentChannel(dl, 1);
    if ((f.edge >> IM_COL32_A_SHIFT) & 0xff) dl->AddRect(f.min, max, f.edge, f.rounding, 0, 1.0f);
    f.split.Merge(dl);
    g_cardDepth--;
    ImGui::PopID();
}

void Divider() {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = AvailW();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y), col::line);
    ImGui::Dummy(ImVec2(w, 1));
}

// ---------- buttons ----------

// Controls are taller on a touch screen.
static float TouchHeight(float h) { return !kMobile ? h : h <= 32 ? 36.0f : ImMax(h, 44.0f); }

bool Button(const char* label, Btn kind, float width, bool enabled, float height, const char* glyph) {
    height = TouchHeight(height);
    ImGui::PushFont(kind == Btn::Primary || kind == Btn::Danger ? g_fonts.semibold : g_fonts.medium, 13.5f);
    ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    float iconW = glyph ? S(24) : 0;
    ImVec2 size(width > 0 ? width : ts.x + iconW + S(32), S(height));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton(label, size);
    bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    ImU32 bg = 0, fg = col::text, edge = 0;
    switch (kind) {
        case Btn::Primary: bg = hovered ? col::accentHover : col::accent; fg = col::onAccent; break;
        case Btn::Danger: bg = hovered ? col::dangerText : col::danger; fg = col::onDanger; break;
        case Btn::Secondary: bg = hovered ? col::selected : col::raised; edge = col::border; break;
        case Btn::Ghost: bg = hovered ? col::raised : 0; fg = hovered ? col::text : col::text2; break;
    }
    if (!enabled) {
        bg = kind == Btn::Danger ? col::dangerSoft : kind == Btn::Ghost ? 0 : col::raised;
        fg = col::faint;
        edge = kind == Btn::Ghost ? 0 : col::line;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 q(p.x + size.x, p.y + size.y);
    float r = S(height >= 40 ? 10.0f : 8.0f);
    if (bg) dl->AddRectFilled(p, q, bg, r);
    if (edge) dl->AddRect(p, q, edge, r);
    std::string shown(label, ImGui::FindRenderedTextEnd(label));
    float room = size.x - iconW - S(20);
    if (ts.x > room) {
        shown = Ellipsize(shown, room);
        ts.x = ImGui::CalcTextSize(shown.c_str()).x;
    }
    float x = IM_ROUND(p.x + (size.x - ts.x - iconW) / 2);
    if (glyph) {
        IconAt(dl, ImVec2(x + S(8), p.y + size.y / 2), glyph, 14, enabled && kind == Btn::Secondary ? col::text2 : fg);
        x += iconW;
    }
    dl->AddText(ImVec2(x, TextTopFor(p.y + size.y / 2)), fg, shown.c_str());
    ImGui::PopFont();
    Hand(hovered && enabled);
    return pressed && enabled;
}

bool Link(const char* label, float size) {
    ImGui::PushFont(g_fonts.medium, size);
    ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(label, ts);
    bool hovered = ImGui::IsItemHovered();
    ImGui::GetWindowDrawList()->AddText(p, hovered ? col::text : col::accentText, label, ImGui::FindRenderedTextEnd(label));
    ImGui::PopFont();
    Hand(hovered);
    return pressed;
}

// ---------- controls ----------

bool Segmented(const char* id, const std::vector<std::string>& items, int* index, float width, float height) {
    ImGui::PushID(id);
    ImGui::PushFont(g_fonts.medium, 13);
    float pad = S(3), h = S(kMobile ? ImMax(height, 42.0f) : height);
    std::vector<float> ws;
    float natural = 0;
    for (auto& it : items) {
        ws.push_back(ImGui::CalcTextSize(it.c_str()).x + S(28));
        natural += ws.back();
    }
    float total = width > 0 ? width : natural + pad * 2;
    if (width <= 0 && total > AvailW() && AvailW() > 0) width = total = AvailW();  // too wide: share the width that is there
    if (width > 0)
        for (auto& w : ws) w = (total - pad * 2) / items.size();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + total, p.y + h), col::side, S(9));
    dl->AddRect(p, ImVec2(p.x + total, p.y + h), col::line, S(9));
    bool changed = false;
    float x = p.x + pad;
    for (size_t i = 0; i < items.size(); i++) {
        ImGui::SetCursorScreenPos(ImVec2(x, p.y + pad));
        ImGui::PushID((int)i);
        if (ImGui::InvisibleButton("##seg", ImVec2(ws[i], h - pad * 2)) && *index != (int)i) {
            *index = (int)i;
            changed = true;
        }
        bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = *index == (int)i;
        if (on) dl->AddRectFilled(ImVec2(x, p.y + pad), ImVec2(x + ws[i], p.y + h - pad), col::selected, S(7));
        std::string label = Ellipsize(items[i], ws[i] - S(12));
        float tw = ImGui::CalcTextSize(label.c_str()).x;
        DrawText(dl, x + (ws[i] - tw) / 2, p.y + h / 2, on || hovered ? col::text : col::text2, label);
        Hand(hovered && !on);
        x += ws[i];
    }
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(total, h));
    ImGui::PopID();
    return changed;
}

bool Toggle(const char* id, bool* v, bool enabled) {
    ImVec2 size(S(36), S(20));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    if (pressed && enabled) *v = !*v;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), *v ? col::accent : col::border, size.y / 2);
    float r = S(7);
    ImVec2 c(*v ? p.x + size.x - S(10) : p.x + S(10), p.y + size.y / 2);
    dl->AddCircleFilled(c, r, *v ? col::onAccent : (enabled ? col::text2 : col::faint));
    Hand(hovered && enabled);
    return pressed && enabled;
}

bool ToggleRow(const char* id, bool* v, const std::string& title, const std::string& sub, ImU32 titleColor, bool enabled) {
    float w = AvailW();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float textW = w - S(52);
    ImGui::PushFont(g_fonts.regular, 12);
    float subH = sub.empty() ? 0 : ImGui::CalcTextSize(sub.c_str(), nullptr, false, textW).y;
    ImGui::PopFont();
    float rowH = ImMax(S(18) + (sub.empty() ? 0 : S(3) + subH), S(22));
    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton("##row", ImVec2(w, rowH));
    bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    ImGui::PopID();
    if (pressed && enabled) *v = !*v;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(g_fonts.medium, 13.5f);
    float ty = sub.empty() ? TextTopFor(p.y + rowH / 2) : p.y;
    dl->AddText(ImVec2(p.x, ty), enabled ? titleColor : col::faint, Ellipsize(title, textW).c_str());
    ImGui::PopFont();
    if (!sub.empty()) {
        ImGui::PushFont(g_fonts.regular, 12);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x, p.y + S(21)), col::text3, sub.c_str(), nullptr, textW);
        ImGui::PopFont();
    }
    ImVec2 t(p.x + w - S(36), p.y + rowH / 2 - S(10));
    dl->AddRectFilled(t, ImVec2(t.x + S(36), t.y + S(20)), *v ? col::accent : col::border, S(10));
    dl->AddCircleFilled(ImVec2(*v ? t.x + S(26) : t.x + S(10), t.y + S(10)), S(7), *v ? col::onAccent : (enabled ? col::text2 : col::faint));
    Hand(hovered && enabled);
    return pressed && enabled;
}

void RadioDot(ImDrawList* dl, ImVec2 c, bool on, bool enabled) {
    if (on) {
        dl->AddCircle(c, S(8), col::accent, 0, S(2));
        dl->AddCircleFilled(c, S(4), col::accent);
    } else {
        dl->AddCircle(c, S(8), enabled ? IM_COL32(0x4a, 0x4d, 0x55, 255) : col::line, 0, S(1.5f));
    }
}

static float WrappedHeight(const std::string& s, ImFont* font, float size, float width) {
    if (s.empty()) return 0;
    ImGui::PushFont(font, size);
    float h = ImGui::CalcTextSize(s.c_str(), nullptr, false, width).y;
    ImGui::PopFont();
    return h;
}

static float BadgeWidth(const std::string& badge) {
    if (badge.empty()) return 0;
    ImGui::PushFont(g_fonts.medium, 11);
    float w = ImGui::CalcTextSize(badge.c_str()).x + S(16);
    ImGui::PopFont();
    return w;
}

// True when the title and the badge do not fit on one line.
static bool BadgeBelow(const std::string& title, const std::string& badge, float textW) {
    if (badge.empty()) return false;
    ImGui::PushFont(g_fonts.semibold, 14);
    float tw = ImGui::CalcTextSize(title.c_str()).x;
    ImGui::PopFont();
    return tw + S(12) + BadgeWidth(badge) > textW;
}

float ChoiceCardHeight(const std::string& sub, float width, const std::string& title, const std::string& badge) {
    float textW = width - S(14) * 2 - S(28);
    float subH = WrappedHeight(sub, g_fonts.regular, 12.5f, textW);
    float badgeH = BadgeBelow(title, badge, textW) ? S(25) : 0;
    return S(14) + S(18) + badgeH + (sub.empty() ? 0 : S(5) + subH) + S(14);
}

bool ChoiceCard(const char* id, const std::string& title, const std::string& sub, bool selected, float width, float height,
                const std::string& badge, bool enabled, bool monoSub) {
    float h = ImMax(height, ChoiceCardHeight(sub, width, title, badge));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton("##choice", ImVec2(width, h));
    bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 q(p.x + width, p.y + h);
    if (selected) dl->AddRectFilled(p, q, col::accentFaint, S(10));
    else if (hovered && enabled) dl->AddRectFilled(p, q, col::raised, S(10));
    dl->AddRect(p, q, selected ? col::accent : col::border, S(10));
    float x = p.x + S(14), y = p.y + S(14);
    RadioDot(dl, ImVec2(x + S(8), y + S(9)), selected, enabled);
    x += S(28);
    float textW = width - S(14) * 2 - S(28);
    bool below = BadgeBelow(title, badge, textW);
    ImGui::PushFont(g_fonts.semibold, 14);
    dl->AddText(ImVec2(x, TextTopFor(y + S(9))), enabled ? col::text : col::faint, Ellipsize(title, textW).c_str());
    ImGui::PopFont();
    float subY = y + S(23);
    if (!badge.empty()) {
        ImGui::PushFont(g_fonts.medium, 11);
        std::string shown = Ellipsize(badge, textW - S(16));
        ImVec2 bs = ImGui::CalcTextSize(shown.c_str());
        ImVec2 b = below ? ImVec2(x, y + S(24)) : ImVec2(q.x - S(14) - bs.x - S(16), y);
        dl->AddRectFilled(b, ImVec2(b.x + bs.x + S(16), b.y + S(19)), col::raised, S(10));
        DrawText(dl, b.x + S(8), b.y + S(9.5f), col::text2, shown);
        ImGui::PopFont();
        if (below) subY += S(25);
    }
    if (!sub.empty()) {
        ImFont* f = monoSub ? g_fonts.mono : g_fonts.regular;
        ImGui::PushFont(f, monoSub ? 12 : 12.5f);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x, subY), enabled ? (monoSub ? col::text3 : col::text2) : col::faint,
                    sub.c_str(), nullptr, textW);
        ImGui::PopFont();
    }
    Hand(hovered && enabled && !selected);
    return pressed && enabled;
}

void Pill(const std::string& text, Tone tone);

static void PillAt(ImDrawList* dl, ImVec2 p, const std::string& text, Tone tone) {
    bool solid = tone == Tone::AccentSolid;
    ImGui::PushFont(solid || tone == Tone::Warn || tone == Tone::Danger ? g_fonts.semibold : g_fonts.medium, 11.5f);
    ImVec2 ts = ImGui::CalcTextSize(text.c_str());
    ImU32 bg = col::raised, fg = col::text2;
    switch (tone) {
        case Tone::Accent: bg = col::accentSoft; fg = col::accentText; break;
        case Tone::AccentSolid: bg = col::accent; fg = col::onAccent; break;
        case Tone::Neutral: break;
        case Tone::Warn: bg = IM_COL32(0xf5, 0xb9, 0x4a, 36); fg = col::warn; break;
        case Tone::Danger: bg = IM_COL32(0xf2, 0x71, 0x6b, 36); fg = col::dangerText; break;
    }
    float h = S(21);
    dl->AddRectFilled(p, ImVec2(p.x + ts.x + S(18), p.y + h), bg, h / 2);
    DrawText(dl, p.x + S(9), p.y + h / 2, fg, text);
    ImGui::PopFont();
}

float PillWidth(const std::string& text) {
    ImGui::PushFont(g_fonts.semibold, 11.5f);
    float w = ImGui::CalcTextSize(text.c_str()).x + S(18);
    ImGui::PopFont();
    return w;
}

void Pill(const std::string& text, Tone tone) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    PillAt(ImGui::GetWindowDrawList(), p, text, tone);
    ImGui::Dummy(ImVec2(PillWidth(text), S(21)));
}

static void RowBackground(ImDrawList* dl, ImVec2 p, ImVec2 q, ImU32 color, int index, int count) {
    ImDrawFlags flags = ImDrawFlags_RoundCornersNone;
    if (index == 0) flags |= ImDrawFlags_RoundCornersTop;
    if (index == count - 1) flags |= ImDrawFlags_RoundCornersBottom;
    dl->AddRectFilled(ImVec2(p.x + 1, p.y + (index == 0 ? 1 : 0)), ImVec2(q.x - 1, q.y - (index == count - 1 ? 1 : 0)), color, S(11), flags);
}

bool ListRow(const char* id, const std::string& title, const std::string& sub, bool selected, bool enabled, const std::string& badge,
             Tone badgeTone, int index, int count) {
    float w = AvailW();
    float h = sub.empty() ? S(46) : S(60);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton("##row", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 q(p.x + w, p.y + h);
    if (selected) RowBackground(dl, p, q, col::accentFaint, index, count);
    else if (hovered && enabled) RowBackground(dl, p, q, IM_COL32(0x1a, 0x1b, 0x1f, 160), index, count);
    if (index < count - 1) dl->AddLine(ImVec2(p.x, q.y - 1), ImVec2(q.x, q.y - 1), col::line);
    RadioDot(dl, ImVec2(p.x + S(24), p.y + h / 2), selected, enabled);
    float x = p.x + S(44);
    float textW = q.x - S(16) - (badge.empty() ? 0 : PillWidth(badge) + S(12)) - x;
    ImGui::PushFont(g_fonts.medium, 13.5f);
    dl->AddText(ImVec2(x, TextTopFor(sub.empty() ? p.y + h / 2 : p.y + h / 2 - S(9))), enabled ? col::text : col::faint, Ellipsize(title, textW).c_str());
    ImGui::PopFont();
    if (!sub.empty()) {
        ImGui::PushFont(g_fonts.regular, 12);
        DrawText(dl, x, p.y + h / 2 + S(10), enabled ? col::text3 : col::warn, Ellipsize(sub, textW));
        ImGui::PopFont();
    }
    if (!badge.empty()) PillAt(dl, ImVec2(q.x - S(16) - PillWidth(badge), p.y + h / 2 - S(10.5f)), badge, badgeTone);
    Hand(hovered && enabled && !selected);
    return pressed && enabled;
}

bool CheckRow(const char* id, bool* v, const std::string& title, const std::string& sub, const std::string& badge, const std::string& right,
              int index, int count, bool monoSub) {
    float w = AvailW();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float x = p.x + S(54);
    // Layout: title (and badge), the wrapped sub line, and the right note at the end, or under the sub line when narrow.
    ImGui::PushFont(g_fonts.regular, 12.5f);
    float rw = right.empty() ? 0 : ImGui::CalcTextSize(right.c_str()).x;
    ImGui::PopFont();
    float textW = w - S(54) - S(20);
    bool rightInline = !right.empty() && textW - rw - S(16) >= S(200);
    if (rightInline) textW -= rw + S(16);
    ImGui::PushFont(g_fonts.medium, 13.5f);
    float tw = ImMin(ImGui::CalcTextSize(title.c_str()).x, textW);
    ImGui::PopFont();
    bool badgeBelow = !badge.empty() && tw + S(10) + PillWidth(badge) > textW;
    float subH = WrappedHeight(sub, monoSub ? g_fonts.mono : g_fonts.regular, 12, textW);
    float contentH = S(18) + (badgeBelow ? S(26) : 0) + (sub.empty() ? 0 : S(4) + subH) + (!right.empty() && !rightInline ? S(20) : 0);
    float h = ImMax(S(66), contentH + S(28));
    ImGui::PushID(id);
    bool pressed = ImGui::InvisibleButton("##check", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (pressed) *v = !*v;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 q(p.x + w, p.y + h);
    if (hovered) RowBackground(dl, p, q, IM_COL32(0x1a, 0x1b, 0x1f, 160), index, count);
    if (index < count - 1) dl->AddLine(ImVec2(p.x, q.y - 1), ImVec2(q.x, q.y - 1), col::divider);
    ImVec2 b(p.x + S(20), p.y + h / 2 - S(9));
    ImVec2 be(b.x + S(18), b.y + S(18));
    if (*v) {
        dl->AddRectFilled(b, be, col::accent, S(5));
        IconAt(dl, ImVec2(b.x + S(9), b.y + S(9)), icon::check, 11, col::onAccent);
    } else {
        dl->AddRect(b, be, IM_COL32(0x4a, 0x4d, 0x55, 255), S(5), 0, S(1.5f));
    }
    float y = p.y + (h - contentH) / 2;
    ImGui::PushFont(g_fonts.medium, 13.5f);
    dl->AddText(ImVec2(x, TextTopFor(y + S(9))), col::text, Ellipsize(title, textW).c_str());
    ImGui::PopFont();
    if (!badge.empty()) PillAt(dl, badgeBelow ? ImVec2(x, y + S(22)) : ImVec2(x + tw + S(10), y + S(9) - S(10.5f)), badge, Tone::Warn);
    y += S(18) + (badgeBelow ? S(26) : 0);
    if (!sub.empty()) {
        ImGui::PushFont(monoSub ? g_fonts.mono : g_fonts.regular, 12);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x, y + S(4)), col::text3, sub.c_str(), nullptr, textW);
        ImGui::PopFont();
        y += S(4) + subH;
    }
    if (!right.empty()) {
        ImGui::PushFont(g_fonts.regular, 12.5f);
        if (rightInline) DrawText(dl, q.x - S(20) - rw, p.y + h / 2, col::text3, right);
        else DrawText(dl, x, y + S(11), col::text3, right);
        ImGui::PopFont();
    }
    Hand(hovered);
    return pressed;
}

// Keeps the end of a path visible: "...\folder\file.zip".
static std::string FitStart(const std::string& s, float w) {
    if (ImGui::CalcTextSize(s.c_str()).x <= w) return s;
    size_t i = 0;
    while (i < s.size()) {
        i++;
        while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
        std::string t = "\xe2\x80\xa6" + s.substr(i);
        if (ImGui::CalcTextSize(t.c_str()).x <= w) return t;
    }
    return "\xe2\x80\xa6";
}

bool PathBox(const char* id, const char* glyph, const std::string& path, const char* button, const char* placeholder, bool required) {
    float w = AvailW();
    float h = S(42);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::side, S(8));
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), col::line, S(8));
    IconAt(dl, ImVec2(p.x + S(20), p.y + h / 2), glyph, 14, col::text2);
    ImGui::PushFont(g_fonts.medium, 12);
    float bw = ImGui::CalcTextSize(button).x + S(20);
    ImGui::PopFont();
    float textW = w - S(36) - bw - S(18);
    if (path.empty()) {
        ImGui::PushFont(g_fonts.regular, 12.5f);
        DrawText(dl, p.x + S(36), p.y + h / 2, required ? col::warn : col::text3, placeholder);
    } else {
        ImGui::PushFont(g_fonts.mono, 12.5f);
        DrawText(dl, p.x + S(36), p.y + h / 2, col::text, FitStart(path, textW));
    }
    ImGui::PopFont();
    ImVec2 bp(p.x + w - bw - S(7), p.y + S(7));
    ImGui::SetCursorScreenPos(bp);
    ImGui::PushID(id);
    ImGui::PushFont(g_fonts.medium, 12);
    bool pressed = ImGui::InvisibleButton(button, ImVec2(bw, h - S(14)));
    bool hovered = ImGui::IsItemHovered();
    dl->AddRectFilled(bp, ImVec2(bp.x + bw, bp.y + h - S(14)), hovered ? col::selected : col::raised, S(6));
    dl->AddRect(bp, ImVec2(bp.x + bw, bp.y + h - S(14)), col::border, S(6));
    DrawText(dl, bp.x + S(10), bp.y + (h - S(14)) / 2, col::text, button);
    ImGui::PopFont();
    ImGui::PopID();
    Hand(hovered);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
    return pressed;
}

void Banner(const char* glyph, const std::string& text, Tone tone, float width) {
    float w = width > 0 ? width : AvailW();
    ImU32 bg = col::accentFaint, edge = col::accentEdge, ic = col::accentText, fg = col::text;
    if (tone == Tone::Warn) bg = col::warnSoft, edge = col::warnEdge, ic = col::warn;
    if (tone == Tone::Danger) bg = col::dangerSoft, edge = col::dangerEdge, ic = col::dangerText, fg = col::dangerBody;
    if (tone == Tone::Neutral) bg = col::card, edge = col::line, ic = col::text2, fg = col::text2;
    float textW = w - S(14) - S(30) - S(14);
    float th = WrappedHeight(text, g_fonts.regular, 13, textW);
    float h = ImMax(th, S(18)) + S(24);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, S(10));
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), edge, S(10));
    IconAt(dl, ImVec2(p.x + S(14) + S(8), p.y + h / 2), glyph, 14, ic);  // centered on the whole text, also when it wraps
    ImGui::PushFont(g_fonts.regular, 13);
    // Same space above and below the text block, for one line or several.
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + S(44), p.y + (h - th) / 2), fg, text.c_str(), nullptr, textW);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(w, h));
}

void ProgressBar(float f, float height) {
    float w = AvailW();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = S(height);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::side, h / 2);
    if (f < 0) {
        float t = (float)fmod(ImGui::GetTime() * 0.8, 1.0);
        float a = p.x + (w + w * 0.3f) * t - w * 0.3f;
        float x0 = ImMax(p.x, a), x1 = ImMin(p.x + w, a + w * 0.3f);
        if (x1 > x0) dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x1, p.y + h), col::accent, h / 2);
    } else if (f > 0) {
        dl->AddRectFilled(p, ImVec2(p.x + ImMax(h, w * ImClamp(f, 0.0f, 1.0f)), p.y + h), col::accent, h / 2);
    }
    ImGui::Dummy(ImVec2(w, h));
}

void StepNumber(const std::string& n, const std::string& title, const std::string& right) {
    float w = AvailW();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = S(22);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + h / 2, p.y + h / 2);
    dl->AddCircleFilled(c, h / 2, col::raised);
    dl->AddCircle(c, h / 2 - S(0.5f), col::border);
    ImGui::PushFont(g_fonts.semibold, 11.5f);
    float nw = ImGui::CalcTextSize(n.c_str()).x;
    DrawText(dl, c.x - nw / 2, c.y, col::text2, n);
    ImGui::PopFont();
    ImGui::PushFont(g_fonts.semibold, 14);
    float titleEnd = p.x + h + S(10) + ImGui::CalcTextSize(title.c_str()).x;
    DrawText(dl, p.x + h + S(10), c.y, col::text, title);
    ImGui::PopFont();
    // The note on the right is shortened to the room left after the title, or left out when there is almost none.
    float room = p.x + w - titleEnd - S(16);
    if (!right.empty() && room > S(60)) {
        ImGui::PushFont(g_fonts.regular, 12);
        std::string shown = Ellipsize(right, room);
        float rw = ImGui::CalcTextSize(shown.c_str()).x;
        DrawText(dl, p.x + w - rw, c.y, col::text3, shown);
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(w, h));
}

void Chips(const std::vector<std::string>& items, const std::string& highlight) {
    float w = AvailW();
    ImVec2 start = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(g_fonts.mono, 11.5f);
    float h = S(23), gap = S(6);
    float x = start.x, y = start.y;
    for (auto& it : items) {
        float cw = ImGui::CalcTextSize(it.c_str()).x + S(16);
        if (x > start.x && x + cw > start.x + w) {
            x = start.x;
            y += h + gap;
        }
        bool hi = it == highlight;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + cw, y + h), hi ? col::accentSoft : col::side, S(6));
        dl->AddRect(ImVec2(x, y), ImVec2(x + cw, y + h), hi ? col::accentEdge : col::line, S(6));
        DrawText(dl, x + S(8), y + h / 2, hi ? col::accentText : col::text2, it);
        x += cw + gap;
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(w, y + h - start.y));
}

static bool IsMono(const std::vector<std::string>& keys, const std::string& k) {
    for (auto& m : keys)
        if (m == k) return true;
    return false;
}

void FieldGrid(const std::vector<std::pair<std::string, std::string>>& cells, int columns, const std::vector<std::string>& monoKeys) {
    float total = AvailW();
    float gap = S(18);
    while (columns > 1 && (total - gap * (columns - 1)) / columns < S(120)) columns--;
    float cw = (total - gap * (columns - 1)) / columns;
    ImVec2 start = ImGui::GetCursorScreenPos();
    float rowY = start.y, rowH = 0;
    for (size_t i = 0; i < cells.size(); i++) {
        int c = (int)(i % columns);
        if (c == 0 && i > 0) {
            rowY += rowH + S(16);
            rowH = 0;
        }
        float x = start.x + c * (cw + gap);
        ImGui::SetCursorScreenPos(ImVec2(x, rowY));
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cw);
        Text(cells[i].first, col::text3, g_fonts.regular, 12);
        const std::string& v = cells[i].second;
        bool mono = IsMono(monoKeys, cells[i].first) && !v.empty();
        ImGui::PushFont(mono ? g_fonts.mono : g_fonts.medium, mono ? 13 : 13.5f);
        ImGui::PushStyleColor(ImGuiCol_Text, v.empty() ? col::faint : col::text);
        ImGui::TextWrapped("%s", v.empty() ? "Unknown" : v.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
        ImGui::PopStyleVar();
        ImGui::EndGroup();
        rowH = ImMax(rowH, ImGui::GetItemRectSize().y);
    }
    ImGui::SetCursorScreenPos(ImVec2(start.x, rowY + rowH));
    ImGui::Dummy(ImVec2(total, 0));
}

int KeyValueRows(const std::vector<std::pair<std::string, std::string>>& rows, int columns, const std::vector<std::string>& monoKeys,
                 float rowHeight, const std::vector<std::string>& linkKeys) {
    int clicked = -1;
    float total = AvailW();
    while (columns > 1 && total / columns < S(250)) columns--;
    float cw = total / columns;
    float h = S(rowHeight);
    ImVec2 start = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    int lines = (int)((rows.size() + columns - 1) / columns);
    for (size_t i = 0; i < rows.size(); i++) {
        int c = (int)(i % columns), r = (int)(i / columns);
        float x = start.x + c * cw, y = start.y + r * h;
        ImGui::PushFont(g_fonts.regular, 13);
        float kw = ImGui::CalcTextSize(rows[i].first.c_str()).x;
        DrawText(dl, x + S(20), y + h / 2, col::text3, rows[i].first);
        ImGui::PopFont();
        const std::string& v = rows[i].second;
        bool mono = IsMono(monoKeys, rows[i].first) && !v.empty();
        ImGui::PushFont(mono ? g_fonts.mono : g_fonts.medium, 13);
        std::string shown = Ellipsize(v.empty() ? "Unknown" : v, cw - S(40) - kw - S(16));
        if (ImGui::IsMouseHoveringRect(ImVec2(x, y), ImVec2(x + cw, y + h)) && shown != v && !v.empty()) ImGui::SetTooltip("%s", v.c_str());
        float vw = ImGui::CalcTextSize(shown.c_str()).x;
        float vx = x + cw - S(20) - vw;
        bool link = !v.empty() && IsMono(linkKeys, rows[i].first);
        ImU32 vc = v.empty() ? col::faint : link ? col::accent : col::text;
        DrawText(dl, vx, y + h / 2, vc, shown);
        if (link) {
            bool hov = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(vx, y), ImVec2(vx + vw, y + h));
            if (hov) {
                float ly = y + h / 2 + ImGui::GetFontSize() / 2 + S(1);
                dl->AddLine(ImVec2(vx, ly), ImVec2(vx + vw, ly), vc, S(1));
                if (ImGui::IsMouseClicked(0)) clicked = (int)i;
            }
            Hand(hov);
        }
        ImGui::PopFont();
        if (c < columns - 1) dl->AddLine(ImVec2(x + cw, y + S(10)), ImVec2(x + cw, y + h - S(10)), col::divider);
        if (r < lines - 1) dl->AddLine(ImVec2(x, y + h), ImVec2(x + cw, y + h), col::divider);
    }
    ImGui::Dummy(ImVec2(total, lines * h));
    return clicked;
}

bool NavItem(const char* glyph, const char* label, bool active, const char* badge, bool enabled) {
    float w = ImGui::GetContentRegionAvail().x;
    float h = S(36);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton(label, ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered() && enabled;
    ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::raised, S(8));
    else if (hovered) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(0x1a, 0x1b, 0x1f, 150), S(8));
    ImU32 ic = !enabled ? col::faint : active ? col::accent : col::text3;
    ImU32 tc = !enabled ? col::faint : active || hovered ? col::text : col::text2;
    if (w < S(80)) {
        // Icon only, in the collapsed sidebar. The label shows as a tooltip and a badge as a dot.
        ImVec2 c(p.x + w / 2, p.y + h / 2);
        IconAt(dl, c, glyph, 16, ic);
        if (badge && enabled) dl->AddCircleFilled(ImVec2(c.x + S(10), c.y - S(9)), S(3.5f), col::accent);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s%s%s", label, badge && enabled ? ": " : "", badge && enabled ? badge : "");
        Hand(hovered && !active);
        return pressed && enabled;
    }
    IconAt(dl, ImVec2(p.x + S(19), p.y + h / 2), glyph, 15, ic);
    ImGui::PushFont(g_fonts.medium, 13.5f);
    DrawText(dl, p.x + S(40), p.y + h / 2, tc, label);
    ImGui::PopFont();
    if (badge && enabled) PillAt(dl, ImVec2(p.x + w - S(8) - PillWidth(badge), p.y + h / 2 - S(10.5f)), badge, Tone::Accent);
    Hand(hovered && !active);
    return pressed && enabled;
}

void Spinner(float radius) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float r = S(radius);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float t = (float)ImGui::GetTime() * 6.0f;
    dl->PathArcTo(ImVec2(p.x + r, p.y + r), r - S(1.5f), t, t + 4.2f, 24);
    dl->PathStroke(col::accent, 0, S(2.5f));
    ImGui::Dummy(ImVec2(r * 2, r * 2));
}

}  // namespace ui
