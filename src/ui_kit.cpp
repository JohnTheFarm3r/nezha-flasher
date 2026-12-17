#include "ui_kit.h"

#include <windows.h>

#include <cmath>

#include "imgui_internal.h"
#include "util.h"

namespace ui {

float g_scale = 1.0f;
Fonts g_fonts;

static std::string FontPath(const wchar_t* name) {
    wchar_t dir[MAX_PATH];
    GetWindowsDirectoryW(dir, MAX_PATH);
    std::wstring p = std::wstring(dir) + L"\\Fonts\\" + name;
    return FileExists(p) ? Narrow(p) : std::string();
}

static ImFont* AddFont(const std::string& path, float size, const std::string& icons) {
    ImGuiIO& io = ImGui::GetIO();
    ImFont* f = path.empty() ? io.Fonts->AddFontDefault() : io.Fonts->AddFontFromFileTTF(path.c_str(), size);
    if (f && !icons.empty()) {
        ImFontConfig cfg;
        cfg.MergeMode = true;
        io.Fonts->AddFontFromFileTTF(icons.c_str(), size, &cfg);
    }
    return f;
}

void LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    std::string icons = FontPath(L"SegoeIcons.ttf");
    if (icons.empty()) icons = FontPath(L"segmdl2.ttf");
    std::string regular = FontPath(L"segoeui.ttf");
    std::string semibold = FontPath(L"seguisb.ttf");
    std::string bold = FontPath(L"segoeuib.ttf");
    std::string mono = FontPath(L"consola.ttf");
    g_fonts.regular = AddFont(regular, 15.0f, icons);
    g_fonts.semibold = AddFont(semibold.empty() ? regular : semibold, 15.0f, icons);
    g_fonts.bold = AddFont(bold.empty() ? regular : bold, 15.0f, icons);
    g_fonts.mono = AddFont(mono.empty() ? regular : mono, 13.0f, "");
}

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
    s.FramePadding = ImVec2(10, 8);
    s.ItemSpacing = ImVec2(12, 10);
    s.FontScaleDpi = g_scale;
    s.ScaleAllSizes(g_scale);
    ImVec4* c = s.Colors;
    auto v = [](ImU32 u) { return ImGui::ColorConvertU32ToFloat4(u); };
    c[ImGuiCol_WindowBg] = v(col::bg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = v(col::panel);
    c[ImGuiCol_Text] = v(col::text);
    c[ImGuiCol_TextDisabled] = v(col::label);
    c[ImGuiCol_FrameBg] = v(col::well);
    c[ImGuiCol_FrameBgHovered] = v(col::well);
    c[ImGuiCol_FrameBgActive] = v(col::well);
    c[ImGuiCol_Border] = v(col::border);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = v(col::raised);
    c[ImGuiCol_ScrollbarGrabHovered] = v(col::border);
    c[ImGuiCol_ScrollbarGrabActive] = v(col::border);
    c[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4(IM_COL32(0x5b, 0x8c, 0xff, 90));
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
    c[ImGuiCol_NavCursor] = v(col::accent);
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

void Text(const std::string& s, ImU32 color, ImFont* font, float size) {
    ImGui::PushFont(font, size);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(s.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void TextWrapped(const std::string& s, ImU32 color, float size) {
    ImGui::PushFont(nullptr, size);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(s.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void Heading(const std::string& title, const std::string& subtitle) {
    Text(title, col::text, g_fonts.bold, 24);
    if (!subtitle.empty()) Text(subtitle, col::muted, nullptr, 13);
    ImGui::Dummy(ImVec2(0, S(6)));
}

void SectionLabel(const char* s) { Text(s, col::label, g_fonts.bold, 11.5f); }

struct CardFrame {
    ImVec2 min;
    float width = 0, minh = 0;
    bool highlight = false;
    ImU32 bg = 0;
    ImDrawListSplitter split;
};
static CardFrame g_cards[8];
static int g_cardDepth = 0;

float AvailW() {
    float avail = ImGui::GetContentRegionAvail().x;
    if (g_cardDepth > 0) {
        CardFrame& f = g_cards[g_cardDepth - 1];
        float inner = f.min.x + f.width - S(18) - ImGui::GetCursorScreenPos().x;
        if (inner < avail) avail = inner;
    }
    return avail > 0 ? avail : 0;
}

bool ToggleRow(const char* id, bool* v, const std::string& title, const std::string& sub, ImU32 titleColor) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float textH = S(20) + (sub.empty() ? 0 : S(18));
    float rowH = ImMax(textH, S(22));
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + (rowH - S(22)) / 2));
    bool changed = Toggle(id, v);
    ImGui::SetCursorScreenPos(ImVec2(p.x + S(52), p.y + (rowH - textH) / 2));
    ImGui::BeginGroup();
    Text(title, titleColor, g_fonts.semibold, 14);
    if (!sub.empty()) Text(sub, col::muted, nullptr, 12.5f);
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rowH));
    ImGui::Dummy(ImVec2(0, 0));
    return changed;
}

void BeginCard(const char* id, float width, float height, bool highlight, ImU32 bg) {
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    IM_ASSERT(g_cardDepth < 8);
    float w = width > 0 ? width : AvailW();  // measured in the parent, before this card exists
    CardFrame& f = g_cards[g_cardDepth++];
    f.min = ImGui::GetCursorScreenPos();
    f.width = w;
    f.minh = height;
    f.highlight = highlight;
    f.bg = bg;
    f.split.Split(dl, 2);
    f.split.SetCurrentChannel(dl, 1);
    float pad = S(18);
    ImGui::BeginGroup();  // outer: the whole card is one item, so SameLine works after it
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(f.width, pad - ImGui::GetStyle().ItemSpacing.y));
    ImGui::Indent(pad);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + f.width - pad * 2);
    ImGui::BeginGroup();
}

void EndCard() {
    CardFrame& f = g_cards[g_cardDepth - 1];
    float pad = S(18);
    float minh = f.minh;
    ImGui::EndGroup();
    ImGui::PopTextWrapPos();
    ImGui::Unindent(pad);
    ImGui::Dummy(ImVec2(f.width, pad - ImGui::GetStyle().ItemSpacing.y));
    ImGui::EndGroup();
    ImVec2 max = ImGui::GetItemRectMax();
    max.x = f.min.x + f.width;
    if (minh > 0 && max.y - f.min.y < minh) {
        ImGui::Dummy(ImVec2(f.width, minh - (max.y - f.min.y) - ImGui::GetStyle().ItemSpacing.y));
        max.y = f.min.y + minh;
    }
    ImGui::EndGroup();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    f.split.SetCurrentChannel(dl, 0);
    dl->AddRectFilled(f.min, max, f.bg, S(8));
    dl->AddRect(f.min, max, f.highlight ? col::accent : col::border, S(8), 0, f.highlight ? S(1.5f) : 1.0f);
    f.split.Merge(dl);
    g_cardDepth--;
    ImGui::PopID();
}

bool Button(const char* label, bool primary, float width, bool enabled, bool danger) {
    ImGui::PushFont(g_fonts.semibold, 14);
    ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    ImVec2 size(width > 0 ? width : ts.x + S(32), S(34));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton(label, size);
    bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    ImU32 bg = primary ? (hovered ? col::accentHover : col::accent) : danger ? col::dangerBg : (hovered ? col::sel : col::raised);
    ImU32 fg = primary ? IM_COL32_WHITE : danger ? col::danger : col::text;
    if (!enabled) {
        bg = col::raised;
        fg = col::label;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), bg, S(6));
    if (!primary || !enabled) dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), col::border, S(6));
    dl->AddText(ImVec2(IM_ROUND(p.x + (size.x - ts.x) / 2), TextTopFor(p.y + size.y / 2)), fg, label, ImGui::FindRenderedTextEnd(label));
    ImGui::PopFont();
    if (hovered && enabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed && enabled;
}

bool IconButton(const char* glyph, const char* tooltip) {
    ImVec2 size(S(34), S(34));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(tooltip);
    bool pressed = ImGui::InvisibleButton("##ib", size);
    ImGui::PopID();
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), hovered ? col::sel : col::raised, S(6));
    IconAt(dl, ImVec2(p.x + size.x / 2, p.y + size.y / 2), glyph, 15, col::text);
    if (hovered) ImGui::SetTooltip("%s", tooltip);
    return pressed;
}

bool Toggle(const char* id, bool* v, bool enabled) {
    ImVec2 size(S(38), S(22));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton(id, size);
    ImGui::EndDisabled();
    if (pressed && enabled) *v = !*v;
    float t = *v ? 1.0f : 0.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), *v ? col::accent : col::well, size.y / 2);
    if (!*v) dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), col::border, size.y / 2);
    float r = size.y / 2 - S(3);
    ImVec2 c(p.x + size.y / 2 + t * (size.x - size.y), p.y + size.y / 2);
    dl->AddCircleFilled(c, r, *v ? IM_COL32_WHITE : col::muted);
    return pressed && enabled;
}

bool OptionRow(const char* id, const std::string& title, const std::string& sub, bool selected, bool enabled) {
    float w = AvailW();
    float h = sub.empty() ? S(44) : S(58);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::EndDisabled();
    bool hovered = ImGui::IsItemHovered() && enabled;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 q(p.x + w, p.y + h);
    dl->AddRectFilled(p, q, selected ? col::sel : (hovered ? col::raised : col::card), S(6));
    dl->AddRect(p, q, selected ? col::accent : col::border, S(6), 0, selected ? S(1.5f) : 1.0f);
    ImVec2 c(p.x + S(20), p.y + h / 2);
    if (selected) {
        dl->AddCircleFilled(c, S(7), col::accent);
        dl->AddCircleFilled(c, S(3), IM_COL32_WHITE);
    } else {
        dl->AddCircle(c, S(7), col::label, 0, S(1.5f));
    }
    ImGui::PushFont(g_fonts.semibold, 14);
    float ty = TextTopFor(sub.empty() ? p.y + h / 2 : p.y + h / 2 - S(9));
    dl->AddText(ImVec2(p.x + S(38), ty), enabled ? col::text : col::label, title.c_str());
    ImGui::PopFont();
    if (!sub.empty()) {
        ImGui::PushFont(g_fonts.regular, 12.5f);
        dl->AddText(ImVec2(p.x + S(38), TextTopFor(p.y + h / 2 + S(10))), col::muted, sub.c_str());
        ImGui::PopFont();
    }
    return pressed && enabled;
}

bool Tabs(const char* id, const std::vector<std::string>& items, int* index) {
    ImGui::PushID(id);
    ImGui::PushFont(g_fonts.semibold, 14);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = S(38);
    float full = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(p.x, p.y + h - 1), ImVec2(p.x + full, p.y + h - 1), col::border);
    bool changed = false;
    float x = p.x;
    for (size_t i = 0; i < items.size(); i++) {
        ImVec2 ts = ImGui::CalcTextSize(items[i].c_str());
        float w = ts.x + S(28);
        ImGui::SetCursorScreenPos(ImVec2(x, p.y));
        ImGui::PushID((int)i);
        if (ImGui::InvisibleButton("##tab", ImVec2(w, h)) && *index != (int)i) {
            *index = (int)i;
            changed = true;
        }
        bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = *index == (int)i;
        if (hovered && !on) dl->AddRectFilled(ImVec2(x, p.y + S(4)), ImVec2(x + w, p.y + h - S(6)), col::raised, S(4));
        dl->AddText(ImVec2(IM_ROUND(x + (w - ts.x) / 2), TextTopFor(p.y + (h - S(3)) / 2 + S(1))), on || hovered ? col::text : col::muted, items[i].c_str());
        if (on) dl->AddRectFilled(ImVec2(x + S(10), p.y + h - S(3)), ImVec2(x + w - S(10), p.y + h), col::accent, S(1.5f));
        x += w + S(4);
    }
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(full, h));
    ImGui::PopID();
    return changed;
}

bool Radio(const char* label, bool selected) {
    ImGui::PushFont(g_fonts.regular, 14);
    ImVec2 ts = ImGui::CalcTextSize(label);
    float h = S(28);
    ImVec2 size(S(26) + ts.x, h);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(label, size);
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + S(9), p.y + h / 2);
    if (selected) {
        dl->AddCircleFilled(c, S(9), col::accent);
        dl->AddCircleFilled(c, S(4), IM_COL32_WHITE);
    } else {
        dl->AddCircleFilled(c, S(9), col::well);
        dl->AddCircle(c, S(9), hovered ? col::muted : col::label, 0, S(1.2f));
    }
    dl->AddText(ImVec2(p.x + S(26), TextTopFor(p.y + h / 2)), col::text, label);
    ImGui::PopFont();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
}

void Pill(const std::string& text, ImU32 bg, ImU32 fg) {
    ImGui::PushFont(g_fonts.semibold, 12);
    ImVec2 ts = ImGui::CalcTextSize(text.c_str());
    ImVec2 size(ts.x + S(14), S(22));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), bg, S(4));
    dl->AddText(ImVec2(p.x + S(7), TextTopFor(p.y + size.y / 2)), fg, text.c_str());
    ImGui::Dummy(size);
    ImGui::PopFont();
}

void ProgressBar(float f, float height) {
    float w = AvailW();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = S(height);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::well, h / 2);
    if (f < 0) {
        float t = (float)fmod(ImGui::GetTime() * 0.8, 1.0);
        float a = p.x + (w + w * 0.3f) * t - w * 0.3f;
        float x0 = ImMax(p.x, a), x1 = ImMin(p.x + w, a + w * 0.3f);
        if (x1 > x0) dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x1, p.y + h), col::accent, h / 2);
    } else if (f > 0) {
        dl->AddRectFilled(p, ImVec2(p.x + w * ImClamp(f, 0.0f, 1.0f), p.y + h), col::accent, h / 2);
    }
    ImGui::Dummy(ImVec2(w, h));
}

void FieldGrid(const std::vector<std::pair<std::string, std::string>>& cells, int columns) {
    float total = AvailW();
    float gap = S(20);
    float cw = (total - gap * (columns - 1)) / columns;
    ImVec2 start = ImGui::GetCursorScreenPos();
    float rowY = start.y, rowH = 0;
    for (size_t i = 0; i < cells.size(); i++) {
        int c = (int)(i % columns);
        if (c == 0 && i > 0) {
            rowY += rowH + S(14);
            rowH = 0;
        }
        float x = start.x + c * (cw + gap);
        ImGui::SetCursorScreenPos(ImVec2(x, rowY));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cw);
        Text(cells[i].first, col::label, nullptr, 12);
        const std::string& v = cells[i].second;
        ImGui::PushFont(g_fonts.semibold, 14);
        ImGui::PushStyleColor(ImGuiCol_Text, v.empty() ? col::label : col::text);
        ImGui::TextWrapped("%s", v.empty() ? "Unknown" : v.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        rowH = ImMax(rowH, ImGui::GetItemRectSize().y);
    }
    ImGui::SetCursorScreenPos(ImVec2(start.x, rowY + rowH));
    ImGui::Dummy(ImVec2(total, 0));
}

void Field(const char* key, const std::string& value, ImU32 color) {
    ImGui::BeginGroup();
    Text(key, col::label, nullptr, 12);
    Text(value.empty() ? "Unknown" : value, value.empty() ? col::label : color, g_fonts.semibold, 14);
    ImGui::EndGroup();
}

bool NavItem(const char* glyph, const char* label, bool active, bool dot) {
    float w = ImGui::GetContentRegionAvail().x;
    float h = S(40);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(label, ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active || hovered) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), active ? col::sel : col::raised, S(6));
    if (active) dl->AddRectFilled(ImVec2(p.x + S(4), p.y + h / 2 - S(9)), ImVec2(p.x + S(7), p.y + h / 2 + S(9)), col::accent, S(1.5f));
    IconAt(dl, ImVec2(p.x + S(24), p.y + h / 2), glyph, 17, active ? col::accent : col::muted);
    ImGui::PushFont(active ? g_fonts.semibold : g_fonts.regular, 14);
    dl->AddText(ImVec2(p.x + S(44), TextTopFor(p.y + h / 2)), active ? col::text : col::muted, label);
    ImGui::PopFont();
    if (dot) dl->AddCircleFilled(ImVec2(p.x + w - S(16), p.y + h / 2), S(4), col::accent);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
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
