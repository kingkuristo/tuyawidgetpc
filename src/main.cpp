// The island: a see-through, always-on-top window drawn entirely by the app.
// It sits as a small pill and opens into the switches.
#include "app.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <objidl.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
using std::max; using std::min;
#include <gdiplus.h>
using namespace Gdiplus;

enum { T_ANIM = 1, T_OPEN, T_LEAVE, T_PULSE, T_GLASS };
enum { M_TOGGLE = 1, M_CUSTOMISE, M_PINNED, M_AUTOSTART, M_UNHIDE, M_SETUP, M_QUIT, M_RENAME, M_HIDE, M_AWAY, M_ICON = 100 };
static const char* const modeNames[] = { "Cool", "Heat", "Auto", "Fan", "Dry" };
static const char* const fanNames[] = { "Auto", "Low", "Medium", "High" };
static const float PAD = 14; // clear space around the glass, for its shadow

static HWND win;
static float scale = 1;            // screen pixels per unit: monitor scale x chosen size
static bool isOpen, inSettings, inMenu, visible = true;
static std::string remote;         // the air conditioner whose remote is showing, if any
static float glassW = 130, glassH = 40, openness; // what is on screen now, in pixels (openness 0..1)
static float fromW, fromH, fromO, toW, toH; static ULONGLONG animStart; static bool animating;
static float scroll, scrollMax;
static std::string hot, pressed, focusKey;
static struct { bool down, moving; POINT cursor; RECT window; } drag;
static std::map<std::string, std::pair<bool, ULONGLONG>> waiting; // tile -> what was asked, and until when

struct Hit { RectF r; std::string id; };
static std::vector<Hit> hits; // clickable areas of the open panel, relative to the panel
static std::string note;

// ---------- colours ----------
struct Theme { Color ink, soft, fill, fill2, edge, edge2, tint, lamp, glow, onLamp; };
static Color rgba(DWORD rgb, float a) { return Color(BYTE(a * 255), BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb)); }
static DWORD lampOf(const std::string& a) { return a == "ice" ? 0x9FDCFF : a == "mint" ? 0xA0F0CB : a == "violet" ? 0xD3C2FF : a == "rose" ? 0xFFBFD0 : 0xFFD36B; }
static Theme theme() {
    const std::string& a = settings.look.accent;
    bool light = settings.look.tint == "light";
    DWORD ink = light ? 0x12161B : 0xFFFFFF;
    Theme t;
    t.ink = rgba(ink, 1); t.soft = rgba(ink, light ? .8f : .78f);
    t.fill = rgba(0xFFFFFF, light ? .32f : .12f); t.fill2 = rgba(0xFFFFFF, light ? .52f : .2f);
    t.edge = rgba(0xFFFFFF, light ? .85f : .34f); t.edge2 = rgba(0xFFFFFF, light ? .35f : .08f);
    t.tint = rgba(light ? 0xF4F7FA : 0x0E1218, settings.look.opacity / 100.f);
    t.lamp = rgba(lampOf(a), 1);
    t.glow = rgba(a == "ice" ? 0x78CDFF : a == "mint" ? 0x6EE6AF : a == "violet" ? 0xAF91FF : a == "rose" ? 0xFF8CAA : 0xFFC02E, 1);
    t.onLamp = rgba(a == "ice" ? 0x06232F : a == "mint" ? 0x06281A : a == "violet" ? 0x1D1238 : a == "rose" ? 0x35101C : 0x2A2008, 1);
    return t;
}

// ---------- drawing helpers; all sizes in units ----------
static void rounded(GraphicsPath& p, RectF r, float rad) {
    rad = min(rad, min(r.Width, r.Height) / 2);
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90); p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}
static void box(Graphics& g, RectF r, float rad, Color c) { GraphicsPath p; rounded(p, r, rad); SolidBrush b(c); g.FillPath(&b, &p); }

static const FontFamily& face(bool bold) {
    static std::unique_ptr<FontFamily> f[2];
    if (!f[bold]) {
        for (auto n : { bold ? L"Segoe UI Semibold" : L"Segoe UI", L"Segoe UI", L"Inter" }) {
            f[bold].reset(new FontFamily(n));
            if (f[bold]->IsAvailable()) return *f[bold];
        }
        f[bold].reset(FontFamily::GenericSansSerif()->Clone());
    }
    return *f[bold];
}
enum Align { Left, Center };
static void text(Graphics& g, const std::wstring& s, float size, bool bold, RectF r, Color c, Align a = Left, bool wrap = false) {
    Font f(&face(bold), size, FontStyleRegular, UnitPixel);
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    fmt.SetFormatFlags(StringFormatFlagsLineLimit | (wrap ? 0 : StringFormatFlagsNoWrap));
    if (a == Center) { fmt.SetAlignment(StringAlignmentCenter); fmt.SetLineAlignment(StringAlignmentCenter); }
    SolidBrush b(c);
    g.DrawString(s.c_str(), -1, &f, r, &fmt, &b);
}
static RectF measure(const std::wstring& s, float size, bool bold, float width = 10000) {
    static Bitmap dot(1, 1, PixelFormat32bppPARGB);
    Graphics g(&dot);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    Font f(&face(bold), size, FontStyleRegular, UnitPixel);
    RectF out;
    g.MeasureString(s.c_str(), -1, &f, RectF(0, 0, width, 1000), StringFormat::GenericTypographic(), &out);
    return out;
}
static void bulb(Graphics& g, float x, float y, float size, Color line, Color* fill, float alpha = 1) { // drawn on a 24-unit grid
    GraphicsState st = g.Save();
    g.TranslateTransform(x, y); g.ScaleTransform(size / 24, size / 24);
    GraphicsPath p;
    p.AddArc(6.f, 3.656f, 12.f, 12.f, 124.5f, 291.f);
    p.AddBezier(15.4f, 14.6f, 14.8f, 15.1f, 14.5f, 15.8f, 14.5f, 16.6f);
    p.AddLine(14.5f, 17.5f, 9.5f, 17.5f);
    p.AddLine(9.5f, 17.5f, 9.5f, 16.6f);
    p.AddBezier(9.5f, 16.6f, 9.5f, 15.8f, 9.2f, 15.1f, 8.6f, 14.6f);
    p.CloseFigure();
    if (fill) { SolidBrush b(*fill); g.FillPath(&b, &p); }
    Pen pen(Color(BYTE(line.GetA() * alpha), line.GetR(), line.GetG(), line.GetB()), 1.7f);
    pen.SetLineJoin(LineJoinRound); pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound);
    g.DrawPath(&pen, &p); g.DrawLine(&pen, 10.f, 21.f, 14.f, 21.f);
    g.Restore(st);
}

static void button(Graphics& g, const Theme& t, RectF r, const std::string& id, bool enabled = true, bool active = false) {
    box(g, r, r.Height / 2, (hot == id && enabled) || active ? t.fill2 : t.fill);
    if (enabled) hits.push_back({ r, id });
}
static void focusRing(Graphics& g, const Theme& t) {
    for (auto& h : hits) if (h.id == focusKey) {
        GraphicsPath p; RectF r = h.r; r.Inflate(-1.5f, -1.5f); rounded(p, r, min(18.f, r.Height / 2));
        Pen pen(t.ink, 2); g.DrawPath(&pen, &p);
    }
}

// ---------- content ----------
static std::vector<Tile> shown() { // what the user sees: the asked-for state until the switch answers
    auto v = switches::tiles();
    ULONGLONG now = GetTickCount64();
    for (auto& t : v) {
        auto w = waiting.find(t.key);
        if (w == waiting.end()) continue;
        if (t.on == w->second.first || t.online != 1 || t.refused || now > w->second.second) waiting.erase(w); else t.on = w->second.first;
    }
    return v;
}
static int countOn(const std::vector<Tile>& v) { int n = 0; for (auto& t : v) n += t.online == 1 && t.on; return n; }

static std::wstring pillText(const std::vector<Tile>& v) {
    if (v.empty()) return L"Lights";
    int on = countOn(v), known = 0;
    for (auto& t : v) known += t.online >= 0;
    return !known ? L"Connecting…" : on ? std::to_wstring(on) + L" on" : L"All off";
}
static std::wstring degrees(double t) { wchar_t s[24]; swprintf(s, 24, L"%.1f\u00B0", t); return s; }
static SizeF pillSize(const std::vector<Tile>& v) {
    size_t dots = min<size_t>(v.size(), 8);
    tuya::Room room = climate::roomNow();
    return SizeF(12 + 21 + 9 + ceilf(measure(pillText(v), 13, true).Width) + (dots ? 9 + dots * 10 - 4 : 0) + (room.known ? 11 + ceilf(measure(degrees(room.temp), 13, false).Width) : 0) + 16, 40);
}
static void drawPill(Graphics& g, const Theme& t, const std::vector<Tile>& v) {
    int on = countOn(v);
    bool light = settings.look.tint == "light";
    if (on) {
        for (int i = 4; i > 0; i--) { SolidBrush b(Color(18, t.glow.GetR(), t.glow.GetG(), t.glow.GetB())); g.FillEllipse(&b, 22.5f - i * 3.5f, 18.f - i * 3.5f, i * 7.f, i * 7.f); }
        Color f = light ? t.lamp : Color(130, t.glow.GetR(), t.glow.GetG(), t.glow.GetB());
        bulb(g, 12, 9.5f, 21, light ? rgba(0x4A3A10, 1) : t.lamp, &f);
    } else bulb(g, 12, 9.5f, 21, t.ink, nullptr);
    std::wstring s = pillText(v);
    float w = ceilf(measure(s, 13, true).Width), h = measure(s, 13, true).Height;
    text(g, s, 13, true, RectF(42, 20 - h / 2, w + 8, h + 2), t.ink);
    for (size_t i = 0; i < min<size_t>(v.size(), 8); i++) {
        bool lit = v[i].online == 1 && v[i].on;
        SolidBrush b(lit ? (light ? t.ink : t.lamp) : Color(80, t.ink.GetR(), t.ink.GetG(), t.ink.GetB()));
        g.FillEllipse(&b, 42 + w + 9 + i * 10, 17.f, 6.f, 6.f);
    }
    tuya::Room room = climate::roomNow();
    if (room.known) { size_t dots = min<size_t>(v.size(), 8); text(g, degrees(room.temp), 13, false, RectF(42 + w + (dots ? 9 + dots * 10 - 4 : 0) + 11, 20 - h / 2, 60, h + 2), t.soft); }
}

// ---------- air conditioner ----------
static void modeIcon(Graphics& g, int mode, float cx, float cy, Color c) { // about 20 units across
    GraphicsState st = g.Save();
    g.TranslateTransform(cx, cy);
    Pen p(c, 1.7f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound);
    if (mode == 0) for (int i = 0; i < 6; i++) { // snowflake
        g.DrawLine(&p, 0.f, 0.f, 0.f, -9.f); g.DrawLine(&p, 0.f, -5.5f, -2.6f, -8.f); g.DrawLine(&p, 0.f, -5.5f, 2.6f, -8.f); g.RotateTransform(60);
    } else if (mode == 1) { // sun
        g.DrawEllipse(&p, -4.f, -4.f, 8.f, 8.f);
        for (int i = 0; i < 8; i++) { g.DrawLine(&p, 0.f, -7.f, 0.f, -9.f); g.RotateTransform(45); }
    } else if (mode == 2) { // two arrows chasing each other
        for (int i = 0; i < 2; i++) { g.DrawArc(&p, -7.5f, -7.5f, 15.f, 15.f, 200, 130); g.DrawLine(&p, 6.5f, -3.7f, 7.2f, -8.f); g.DrawLine(&p, 6.5f, -3.7f, 2.3f, -4.6f); g.RotateTransform(180); }
    } else if (mode == 3) { // fan
        for (int i = 0; i < 3; i++) { GraphicsPath b; b.AddBezier(0.f, -1.5f, -6.f, -4.f, -4.f, -10.f, 1.f, -9.f); b.AddBezier(1.f, -9.f, 4.f, -8.f, 3.f, -4.f, 0.f, -1.5f); g.DrawPath(&p, &b); g.RotateTransform(120); }
    } else { // drop
        GraphicsPath b; b.AddBezier(0.f, -9.f, 3.f, -5.f, 6.f, -1.5f, 6.f, 2.5f); b.AddArc(-6.f, -3.5f, 12.f, 12.f, 0, 180); b.AddBezier(-6.f, 2.5f, -6.f, -1.5f, -3.f, -5.f, 0.f, -9.f); g.DrawPath(&p, &b);
    }
    g.Restore(st);
}
static void powerIcon(Graphics& g, float cx, float cy, Color c) {
    Pen p(c, 2); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    g.DrawArc(&p, cx - 6.5f, cy - 5.5f, 13.f, 13.f, -55, 290); g.DrawLine(&p, cx, cy - 8, cx, cy - 1);
}
struct IconChoice { const char* id; const wchar_t* label; };
static const IconChoice iconChoices[] = { { "light", L"Light" }, { "lamp", L"Lamp" }, { "fan", L"Fan" }, { "aircon", L"Air conditioner" },
    { "heater", L"Water heater" }, { "tv", L"TV" }, { "plug", L"Plug" }, { "other", L"Other" } };
static void deviceIcon(Graphics& g, const std::string& kind, float x, float y, float size, Color line, Color* fill, float alpha) { // 24-unit grid, like the bulb
    if (kind == "light") return bulb(g, x, y, size, line, fill, alpha);
    GraphicsState st = g.Save();
    g.TranslateTransform(x, y); g.ScaleTransform(size / 24, size / 24);
    Color c(BYTE(line.GetA() * alpha), line.GetR(), line.GetG(), line.GetB());
    Pen p(c, 1.7f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound);
    SolidBrush b(fill ? *fill : Color(0, 0, 0, 0));
    auto shape = [&](GraphicsPath& s) { if (fill) g.FillPath(&b, &s); g.DrawPath(&p, &s); };
    if (kind == "lamp") {
        GraphicsPath s; PointF q[] = { { 8, 3.5f }, { 16, 3.5f }, { 19.5f, 12 }, { 4.5f, 12 } }; s.AddPolygon(q, 4); shape(s);
        g.DrawLine(&p, 12.f, 12.f, 12.f, 20.5f); g.DrawLine(&p, 8.f, 20.5f, 16.f, 20.5f);
    } else if (kind == "fan") {
        g.TranslateTransform(12, 12.5f); g.ScaleTransform(1.12f, 1.12f);
        for (int i = 0; i < 3; i++) { GraphicsPath s; s.AddBezier(0.f, -1.5f, -6.f, -4.f, -4.f, -10.f, 1.f, -9.f); s.AddBezier(1.f, -9.f, 4.f, -8.f, 3.f, -4.f, 0.f, -1.5f); shape(s); g.RotateTransform(120); }
    } else if (kind == "aircon") {
        GraphicsPath s; rounded(s, RectF(2.5f, 4, 19, 8.5f), 2.5f); shape(s);
        g.DrawLine(&p, 6.5f, 9.5f, 17.5f, 9.5f);
        for (float at : { 7.f, 12.f, 17.f }) g.DrawBezier(&p, at, 15.5f, at + 1.6f, 17.f, at - 1.6f, 18.7f, at, 20.2f);
    } else if (kind == "heater") {
        GraphicsPath s; rounded(s, RectF(5.5f, 2.5f, 13, 15), 3.5f); shape(s);
        g.DrawEllipse(&p, 9.8f, 7.8f, 4.4f, 4.4f); g.DrawLine(&p, 9.f, 17.5f, 9.f, 21.f); g.DrawLine(&p, 15.f, 17.5f, 15.f, 21.f);
    } else if (kind == "tv") {
        GraphicsPath s; rounded(s, RectF(2.5f, 4.5f, 19, 12.5f), 2.5f); shape(s);
        g.DrawLine(&p, 8.f, 20.5f, 16.f, 20.5f);
    } else if (kind == "plug") {
        GraphicsPath s; s.AddLine(6.f, 8.f, 18.f, 8.f); s.AddLine(18.f, 8.f, 18.f, 11.f); s.AddArc(6.f, 5.f, 12.f, 12.f, 0, 180); s.CloseFigure(); shape(s);
        g.DrawLine(&p, 9.f, 3.f, 9.f, 8.f); g.DrawLine(&p, 15.f, 3.f, 15.f, 8.f); g.DrawLine(&p, 12.f, 17.f, 12.f, 21.f);
    } else { if (fill) g.FillEllipse(&b, 4.f, 4.f, 16.f, 16.f); g.DrawEllipse(&p, 3.f, 3.f, 18.f, 18.f); g.DrawLine(&p, 12.f, 7.5f, 12.f, 12.5f); }
    g.Restore(st);
}
static std::wstring climateText(const climate::View& a) {
    if (!a.state.on) return L"Off";
    std::wstring s = wide(modeNames[a.state.mode]);
    if (a.state.mode != 3 && a.limits.high) s += L" " + std::to_wstring(a.state.temp) + L"\u00B0";
    return s + L" \u00B7 " + (a.state.fan ? wide(fanNames[a.state.fan]) + L" fan" : L"Auto fan");
}
static std::wstring roomText() {
    tuya::Room r = climate::roomNow();
    return !r.known ? L"" : degrees(r.temp) + L"C" + (r.humidity ? L" \u00B7 " + std::to_wstring(r.humidity) + L"%" : L"");
}
static const climate::View* find(const std::vector<climate::View>& v, const std::string& id) { for (auto& a : v) if (a.id == id) return &a; return nullptr; }
static const float REMOTE = 390; // height of the remote's controls

struct Option { const char* value; const wchar_t* label; };
struct Row { const wchar_t* label; const char* key; std::vector<Option> options; };
static const std::vector<Row> rows = {
    { L"Shape", "shape", { { "island", L"Island" }, { "panel", L"Always open" } } },
    { L"Opens on", "open", { { "hover", L"Hover" }, { "click", L"Click" } } },
    { L"Glass", "glass", { { "clear", L"Clear" }, { "frosted", L"Frosted" } } },
    { L"Tint", "tint", { { "dark", L"Dark" }, { "light", L"Light" } } },
    { L"Opacity", "opacity", {} },
    { L"Colour", "accent", { { "amber", L"" }, { "ice", L"" }, { "mint", L"" }, { "violet", L"" }, { "rose", L"" } } },
    { L"Size", "size", { { "s", L"Small" }, { "m", L"Medium" }, { "l", L"Large" } } },
    { L"Columns", "columns", { { "2", L"2" }, { "3", L"3" }, { "4", L"4" } } },
    { L"Position", "position", {} },
};
static std::string current(const std::string& k) {
    Look& l = settings.look;
    return k == "shape" ? l.shape : k == "open" ? l.open : k == "glass" ? l.glass : k == "tint" ? l.tint : k == "accent" ? l.accent
        : k == "size" ? l.size : k == "columns" ? std::to_string(l.columns) : settings.anchor.v + "-" + settings.anchor.h;
}
static float rowHeight(const Row& r) {
    std::string k = r.key;
    return k == "open" && settings.look.shape == "panel" ? 0 : k == "opacity" ? 33.f : k == "position" ? 62.f : k == "accent" ? 38.f : 44.f;
}
static float workHeight(); // room on this screen, in units

static int columns() { return inSettings || !remote.empty() ? 2 : settings.look.columns; }
static SizeF panelSize(const std::vector<Tile>& v) {
    float w = columns() * 160.f - 10 + 32, h = 16 + 54, body = 0;
    if (inSettings) { for (auto& r : rows) body += rowHeight(r); body += 34; }
    else if (!remote.empty()) body = REMOTE;
    else {
        body = v.empty() ? 0 : ((v.size() + columns() - 1) / columns()) * 110.f - 10;
        size_t units = climate::list().size();
        body += units * 74.f - (units && v.empty() ? 10 : 0);
    }
    float foot = note.empty() ? 0 : 12 + ceilf(measure(wide(note), 12, false, w - 40).Height);
    float room = max(120.f, workHeight() - h - foot - 16);
    scrollMax = max(0.f, body - room);
    scroll = min(scroll, scrollMax);
    return SizeF(w, h + min(body, room) + foot + (body ? 16 : 6));
}
static void drawSettings(Graphics& g, const Theme& t, float w, float y) {
    for (auto& r : rows) {
        float h = rowHeight(r);
        if (!h) continue;
        std::string k = r.key, now = current(k);
        float x = 102, cw = w - x - 20;
        if (k == "position") {
            text(g, r.label, 13, false, RectF(20, y + 17, 80, 20), t.ink);
            box(g, RectF(x, y, 108, 52), 10, t.fill);
            int i = 0;
            for (auto p : { "top-left", "top-center", "top-right", "bottom-left", "bottom-center", "bottom-right" }) {
                RectF c(x + 4 + (i % 3) * 34, y + 4 + (i / 3) * 23, 31, 21); i++;
                std::string id = std::string("pos:") + p;
                box(g, c, 6, now == p ? t.ink : hot == id ? t.fill2 : t.fill);
                hits.push_back({ c, id });
            }
        } else if (k == "opacity") {
            text(g, r.label, 13, false, RectF(20, y + 2, 80, 20), t.ink);
            float f = (settings.look.opacity - 15) / 80.f;
            box(g, RectF(x, y + 9, cw, 5), 2.5f, t.fill2);
            box(g, RectF(x, y + 9, 8 + (cw - 16) * f, 5), 2.5f, t.lamp);
            SolidBrush b(t.lamp); Pen edge(Color(70, 0, 0, 0), 1);
            g.FillEllipse(&b, x + (cw - 16) * f, y + 3.5f, 16.f, 16.f); g.DrawEllipse(&edge, x + (cw - 16) * f, y + 3.5f, 16.f, 16.f);
            hits.push_back({ RectF(x, y - 2, cw, 27), "opacity" });
        } else if (k == "accent") {
            text(g, r.label, 13, false, RectF(20, y + 4, 80, 20), t.ink);
            for (size_t i = 0; i < r.options.size(); i++) {
                RectF c(x + 2 + i * 36, y, 26, 26);
                SolidBrush b(rgba(lampOf(r.options[i].value), 1)); g.FillEllipse(&b, c);
                if (now == r.options[i].value) { Pen p(t.ink, 2); RectF o = c; o.Inflate(3, 3); g.DrawEllipse(&p, o); }
                hits.push_back({ c, "accent:" + std::string(r.options[i].value) });
            }
        } else {
            text(g, r.label, 13, false, RectF(20, y + 7, 80, 20), t.ink);
            box(g, RectF(x, y, cw, 33), 12, t.fill);
            float each = (cw - 6) / r.options.size();
            for (size_t i = 0; i < r.options.size(); i++) {
                RectF c(x + 3 + i * each, y + 3, each, 27);
                std::string id = k + ":" + r.options[i].value;
                bool on = now == r.options[i].value;
                if (on) box(g, c, 9, t.ink); else if (hot == id) box(g, c, 9, t.fill);
                text(g, r.options[i].label, 12.5f, on, c, on ? Color(255, t.tint.GetR(), t.tint.GetG(), t.tint.GetB()) : t.ink, Center);
                hits.push_back({ c, id });
            }
        }
        y += h;
    }
    RectF c(20, y, 96, 34);
    button(g, t, c, "reset"); text(g, L"Reset look", 13, false, c, t.ink, Center);
}
static void drawRemote(Graphics& g, const Theme& t, const climate::View& a, float w, float y) {
    const auto& s = a.state;
    float x = 16, cw = w - 32;
    bool hasTemp = s.mode != 3 && a.limits.high > 0;
    Color dim(110, t.ink.GetR(), t.ink.GetG(), t.ink.GetB());
    // Display, with the temperature buttons on either side
    box(g, RectF(x, y, cw, 126), 24, t.fill);
    std::wstring big = hasTemp ? std::to_wstring(s.temp) + L"\u00B0" : wide(modeNames[s.mode]);
    text(g, big, hasTemp ? 54 : 34, false, RectF(x + 60, y + 6, cw - 120, 80), s.on ? t.ink : dim, Center);
    text(g, climateText(a), 13, false, RectF(x + 10, y + 88, cw - 20, 22), t.soft, Center);
    for (int side = 0; side < 2; side++) {
        bool can = hasTemp && (side ? s.temp < a.limits.high : s.temp > a.limits.low);
        std::string id = side ? "ac:temp:1" : "ac:temp:-1";
        RectF c(side ? x + cw - 62 : x + 16, y + 28, 46, 46);
        button(g, t, c, id, can);
        Pen p(can ? t.ink : dim, 2); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
        float mx = c.X + 23, my = c.Y + 23;
        g.DrawLine(&p, mx - 7, my, mx + 7, my); if (side) g.DrawLine(&p, mx, my - 7, mx, my + 7);
    }
    y += 136;
    // Power
    RectF pw(x, y, cw, 48);
    if (s.on) { GraphicsPath p; rounded(p, pw, 24); LinearGradientBrush b(RectF(pw.X, pw.Y - 1, pw.Width, pw.Height + 2), Color(255, 255, 255, 255), t.lamp, 20.f); g.FillPath(&b, &p); hits.push_back({ pw, "ac:power" }); }
    else button(g, t, pw, "ac:power");
    Color pc = s.on ? t.onLamp : t.ink;
    std::wstring word = s.on ? L"Turn off" : L"Turn on";
    float tw = measure(word, 14, true).Width;
    powerIcon(g, w / 2 - tw / 2 - 8, y + 24, pc); text(g, word, 14, true, RectF(w / 2 - tw / 2 + 8, y, tw + 6, 48), pc, Center);
    y += 60;
    // Mode
    text(g, L"Mode", 12, false, RectF(20, y, 100, 18), t.soft); y += 21;
    float each = (cw - 8 * (a.modes.size() - 1)) / max<size_t>(a.modes.size(), 1), mw = each;
    for (size_t i = 0; i < a.modes.size(); i++) {
        RectF c(x + i * (mw + 8), y, mw, 60);
        int m = a.modes[i]; bool on = m == s.mode;
        std::string id = "ac:mode:" + std::to_string(m);
        box(g, c, 16, on ? t.ink : hot == id ? t.fill2 : t.fill);
        Color ic = on ? Color(255, t.tint.GetR(), t.tint.GetG(), t.tint.GetB()) : t.ink;
        modeIcon(g, m, c.X + mw / 2, y + 22, ic);
        text(g, wide(modeNames[m]), 12, on, RectF(c.X, y + 37, mw, 18), ic, Center);
        hits.push_back({ c, id });
    }
    y += 71;
    // Fan speed
    text(g, L"Fan speed", 12, false, RectF(20, y, 100, 18), t.soft); y += 21;
    box(g, RectF(x, y, cw, 40), 14, t.fill);
    std::vector<int> speeds; for (int f = 0; f < 4; f++) if (!a.limits.fans || a.limits.fans >> f & 1) speeds.push_back(f);
    each = (cw - 6) / speeds.size();
    for (size_t i = 0; i < speeds.size(); i++) {
        RectF c(x + 3 + i * each, y + 3, each, 34);
        bool on = speeds[i] == s.fan; std::string id = "ac:fan:" + std::to_string(speeds[i]);
        if (on) box(g, c, 11, t.ink); else if (hot == id) box(g, c, 11, t.fill);
        text(g, wide(fanNames[speeds[i]]), 13, on, c, on ? Color(255, t.tint.GetR(), t.tint.GetG(), t.tint.GetB()) : t.ink, Center);
        hits.push_back({ c, id });
    }
    y += 47;
    text(g, wide(a.message), 12, a.failed, RectF(20, y, cw - 8, 34), a.failed ? t.ink : t.soft, Left, true);
}
static void drawPanel(Graphics& g, const Theme& t, const std::vector<Tile>& v, SizeF size) {
    hits.clear();
    float w = size.Width, r = w - 16 - 34;
    int on = countOn(v), away = 0;
    for (auto& i : v) away += i.online == 0;
    // Top bar
    button(g, t, RectF(r, 17, 34, 34), "more");
    { SolidBrush b(t.ink); for (int i = 0; i < 3; i++) g.FillEllipse(&b, r + 9.5f + i * 6, 32.5f, 3.f, 3.f); }
    r -= 41;
    auto units = climate::list();
    const climate::View* unit = inSettings ? nullptr : find(units, remote);
    if (unit) {
        button(g, t, RectF(r, 17, 34, 34), "back");
        Pen p(t.ink, 2); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
        g.DrawLine(&p, r + 19.5f, 28.f, r + 13.5f, 34.f); g.DrawLine(&p, r + 13.5f, 34.f, r + 19.5f, 40.f);
    } else {
        button(g, t, RectF(r, 17, 34, 34), "tune", true, inSettings);
        Pen p(t.ink, 1.7f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
        float x = r + 7, y = 24;
        g.DrawLine(&p, x + 3, y + 6, x + 10, y + 6); g.DrawLine(&p, x + 15, y + 6, x + 17, y + 6); g.DrawEllipse(&p, x + 10.3f, y + 3.8f, 4.4f, 4.4f);
        g.DrawLine(&p, x + 3, y + 14, x + 5, y + 14); g.DrawLine(&p, x + 10, y + 14, x + 17, y + 14); g.DrawEllipse(&p, x + 5.3f, y + 11.8f, 4.4f, 4.4f);
    }
    if (!inSettings && !unit && !v.empty()) {
        // Only lights: never a fan, a water heater or the air conditioner's own power
        int lights = 0, kinds = 0; for (auto& i : v) { lights += isLight(i) && i.online == 1 && i.on; kinds += !isLight(i); }
        bool plain = units.empty() && !kinds;
        float bw = plain ? 62.f : 82.f;
        r -= bw + 7;
        Color c = t.ink; if (!lights) c = Color(120, c.GetR(), c.GetG(), c.GetB());
        button(g, t, RectF(r, 17, bw, 34), "off", lights > 0); text(g, plain ? L"All off" : L"Lights off", 13, false, RectF(r, 17, bw, 34), c, Center);
    }
    if (inSettings) text(g, L"Customise", 18, true, RectF(20, 22, r - 26, 26), t.ink);
    else if (unit) {
        std::wstring room = roomText();
        text(g, wide(unit->name), 18, true, RectF(20, room.empty() ? 22.f : 13.f, r - 26, 26), t.ink);
        text(g, room.empty() ? L"" : L"Room " + room, 12.5f, false, RectF(20, 37, r - 24, 18), t.soft);
    }
    else {
        std::wstring s = v.empty() ? L"No switches yet" : on ? std::to_wstring(on) + L" of " + std::to_wstring(v.size()) + L" on" : L"All off";
        if (away && !on) s = std::to_wstring(away) + L" not reachable";
        std::wstring room = roomText();
        if (v.empty() && !units.empty()) s = room; else if (!room.empty()) s = (on ? std::to_wstring(on) + L" on" : s) + L" \u00B7 " + room;
        text(g, units.empty() ? L"Lights" : L"Home", 18, true, RectF(20, 13, r - 26, 25), t.ink);
        text(g, s, 12.5f, false, RectF(20, 37, r - 24, 18), t.soft);
    }
    // Tiles or settings, scrolled inside their own area
    float foot = note.empty() ? 0 : 12 + ceilf(measure(wide(note), 12, false, w - 40).Height), top = 70, bottom = size.Height - 16 - foot;
    GraphicsState st = g.Save();
    g.SetClip(RectF(0, top - 3, w, bottom - top + 6), CombineModeIntersect);
    size_t first = hits.size();
    float tilesTop = top - scroll;
    if (inSettings) drawSettings(g, t, w, top - scroll);
    else if (unit) drawRemote(g, t, *unit, w, top - scroll);
    else for (auto& a : units) { // one wide card per air conditioner
        RectF c(16, tilesTop, w - 32, 64);
        std::string id = "remote:" + a.id;
        GraphicsPath p; rounded(p, c, 20); SolidBrush b(hot == id ? t.fill2 : t.fill); g.FillPath(&b, &p); Pen e(t.edge2, 1); g.DrawPath(&e, &p);
        modeIcon(g, a.state.on ? a.state.mode : 0, c.X + 27, c.Y + 32, a.state.on ? t.ink : Color(130, t.ink.GetR(), t.ink.GetG(), t.ink.GetB()));
        text(g, wide(a.name), 14, true, RectF(c.X + 52, c.Y + 13, c.Width - 120, 20), t.ink);
        text(g, a.failed ? wide(a.message) : climateText(a), 12, false, RectF(c.X + 52, c.Y + 33, c.Width - 120, 18), t.soft);
        RectF pw(c.GetRight() - 54, c.Y + 11, 42, 42);
        std::string pid = "acpower:" + a.id;
        hits.push_back({ pw, pid }); // before the card, so it wins
        if (a.state.on) box(g, pw, 21, t.lamp); else box(g, pw, 21, hot == pid ? t.fill2 : t.fill);
        powerIcon(g, pw.X + 21, pw.Y + 21, a.state.on ? t.onLamp : t.ink);
        hits.push_back({ c, id });
        tilesTop += 74;
    }
    if (!inSettings && !unit) for (size_t i = 0; i < v.size(); i++) {
        const Tile& n = v[i];
        RectF c(16 + (i % columns()) * 160.f, tilesTop + (i / columns()) * 110.f, 150, 100);
        bool live = n.online == 1, lit = live && n.on, busy = waiting.count(n.key);
        std::string id = "tile:" + n.key;
        if (pressed == id && live) c.Inflate(-2.5f, -2);
        GraphicsPath p; rounded(p, c, 20);
        if (lit) { LinearGradientBrush b(RectF(c.X, c.Y - 1, c.Width, c.Height + 2), Color(255, 255, 255, 255), t.lamp, 60.f); g.FillPath(&b, &p); }
        else { SolidBrush b(hot == id && live ? t.fill2 : t.fill); g.FillPath(&b, &p); Pen e(t.edge2, 1); g.DrawPath(&e, &p); }
        float dim = live ? 1.f : .62f;
        auto fade = [&](Color k) { return Color(BYTE(k.GetA() * dim), k.GetR(), k.GetG(), k.GetB()); };
        Color ink = lit ? t.onLamp : fade(t.ink), soft = lit ? t.onLamp : fade(t.soft);
        float pulse = busy ? .65f + .35f * cosf(GetTickCount64() % 1400 / 1400.f * 6.283f) : 1;
        Color glow = t.glow;
        deviceIcon(g, n.icon, c.X + 12, c.Y + 12, 27, ink, lit ? &glow : nullptr, pulse);
        std::wstring name = wide(n.name);
        float nh = measure(name, 14, true, 122).Height, one = measure(L"Ag", 14, true).Height;
        nh = nh > one * 1.5f ? one * 2 : one;
        text(g, name, 14, true, RectF(c.X + 14, c.GetBottom() - 30 - nh, 124, nh + 1), ink, Left, true);
        text(g, n.online < 0 ? L"Connecting…" : !live ? wide(n.error) : n.on ? L"On" : L"Off", 12, false, RectF(c.X + 14, c.GetBottom() - 29, 132, 18), soft);
        hits.push_back({ RectF(16 + (i % columns()) * 160.f, tilesTop + (i / columns()) * 110.f, 150, 100), id });
    }
    g.Restore(st);
    for (size_t i = first; i < hits.size();) { // only what can be seen can be clicked
        RectF& h = hits[i].r;
        float a = max(h.Y, top - 3), b = min(h.GetBottom(), bottom + 3);
        if (b - a < 4) hits.erase(hits.begin() + i); else { h.Y = a; h.Height = b - a; i++; }
    }
    if (scrollMax > 0) { float all = bottom - top, len = all * all / (all + scrollMax); box(g, RectF(w - 8, top + (all - len) * scroll / scrollMax, 3, len), 1.5f, t.fill2); }
    if (!note.empty()) text(g, wide(note), 12, false, RectF(20, bottom + 12, w - 40, foot), t.soft, Left, true);
    focusRing(g, t);
}

// ---------- position ----------
static MONITORINFO monitorAt(int x, int y, float* dpi = nullptr) {
    HMONITOR m = MonitorFromPoint({ x, y }, MONITOR_DEFAULTTONEAREST);
    MONITORINFO i{}; i.cbSize = sizeof i; GetMonitorInfoW(m, &i);
    if (dpi) { UINT dx = 96, dy = 96; GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy); *dpi = dx / 96.f; }
    return i;
}
static void updateScale() {
    float d; monitorAt(settings.anchor.x, settings.anchor.y, &d);
    scale = d * (settings.look.size == "s" ? .88f : settings.look.size == "l" ? 1.18f : 1);
}
static float workHeight() { RECT w = monitorAt(settings.anchor.x, settings.anchor.y).rcWork; return (w.bottom - w.top) / scale - 40; }
static Anchor preset(const std::string& name, RECT w) {
    Anchor a; a.known = true;
    size_t dash = name.find('-'); a.v = name.substr(0, dash); a.h = name.substr(dash + 1);
    int gap = int(12 * scale);
    a.x = a.h == "left" ? w.left + gap : a.h == "right" ? w.right - gap : (w.left + w.right) / 2;
    a.y = a.v == "top" ? w.top + gap : w.bottom - gap;
    return a;
}
static void checkAnchor() { // back to the main screen if its screen was unplugged
    Anchor& a = settings.anchor;
    RECT w = monitorAt(a.x, a.y).rcWork;
    if (!a.known || a.x < w.left || a.x > w.right || a.y < w.top || a.y > w.bottom) a = preset("top-right", monitorAt(0, 0).rcWork);
    updateScale();
}
static RECT glassRect() { // on the screen
    const Anchor& a = settings.anchor;
    int w = int(roundf(glassW)), h = int(roundf(glassH)), x = a.h == "left" ? a.x : a.h == "right" ? a.x - w : a.x - w / 2, y = a.v == "top" ? a.y : a.y - h;
    return { x, y, x + w, y + h };
}

// ---------- frosted glass: a blurred picture of whatever is behind the window ----------
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x11
#endif
static std::vector<DWORD> frost; static int frostW, frostH; static bool frostWorks;
struct Dib {
    HDC dc; HBITMAP bmp; HGDIOBJ old; DWORD* px = nullptr; int w, h;
    Dib(int w_, int h_) : w(w_), h(h_) {
        BITMAPINFO b{}; b.bmiHeader.biSize = sizeof b.bmiHeader; b.bmiHeader.biWidth = w; b.bmiHeader.biHeight = -h; b.bmiHeader.biPlanes = 1; b.bmiHeader.biBitCount = 32;
        dc = CreateCompatibleDC(nullptr); bmp = CreateDIBSection(dc, &b, DIB_RGB_COLORS, (void**)&px, nullptr, 0); old = SelectObject(dc, bmp);
    }
    ~Dib() { SelectObject(dc, old); DeleteObject(bmp); DeleteDC(dc); }
};
static void applyGlass() {
    bool want = settings.look.glass == "frosted";
    // Windows must leave this window out of the picture, or the glass would blur itself
    DWORD got = 0;
    frostWorks = SetWindowDisplayAffinity(win, want ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE) && want && GetWindowDisplayAffinity(win, &got) && got == WDA_EXCLUDEFROMCAPTURE;
#ifdef LIGHT_ISLAND_TEST
    if (getenv("LI_FROST")) frostWorks = want; // Wine cannot hide a window from capture
#endif
    frost.clear();
    if (frostWorks) SetTimer(win, T_GLASS, isOpen ? 70 : 200, nullptr); else KillTimer(win, T_GLASS);
}
static bool grabFrost(RECT r) { // true when the picture changed
    const int S = 4; // work at quarter size: cheaper, and smoother once blurred
    int w = max(1, int(r.right - r.left + S - 1) / S), h = max(1, int(r.bottom - r.top + S - 1) / S);
    Dib full(w * S, h * S);
    HDC screen = GetDC(nullptr);
    BOOL ok = full.px && BitBlt(full.dc, 0, 0, full.w, full.h, screen, r.left, r.top, SRCCOPY);
    ReleaseDC(nullptr, screen);
    if (!ok) return false;
    std::vector<DWORD> a(w * h), b(w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int c[3] = {};
        for (int j = 0; j < S; j++) for (int i = 0; i < S; i++) { DWORD p = full.px[(y * S + j) * full.w + x * S + i]; for (int k = 0; k < 3; k++) c[k] += p >> k * 8 & 255; }
        a[y * w + x] = c[0] / 16 | c[1] / 16 << 8 | c[2] / 16 << 16;
    }
    int R = max(1, int(5 * scale));
    auto pass = [&](std::vector<DWORD>& s, std::vector<DWORD>& d, int n, int lines, int step, int next) {
        for (int l = 0; l < lines; l++) {
            int c[3] = {}; auto at = [&](int i) { return s[l * next + min(max(i, 0), n - 1) * step]; };
            for (int i = -R; i <= R; i++) for (int k = 0; k < 3; k++) c[k] += at(i) >> k * 8 & 255;
            for (int i = 0; i < n; i++) {
                d[l * next + i * step] = c[0] / (2 * R + 1) | c[1] / (2 * R + 1) << 8 | c[2] / (2 * R + 1) << 16;
                DWORD in = at(i + R + 1), out = at(i - R);
                for (int k = 0; k < 3; k++) c[k] += int(in >> k * 8 & 255) - int(out >> k * 8 & 255);
            }
        }
    };
    for (int i = 0; i < 2; i++) { pass(a, b, w, h, 1, w); pass(b, a, h, w, w, 1); }
    for (auto& p : a) { // a little more colour, as real frosted glass has
        int c[3] = { int(p & 255), int(p >> 8 & 255), int(p >> 16 & 255) }, m = (c[0] + c[1] * 2 + c[2]) / 4;
        for (int& k : c) k = min(255, max(0, m + (k - m) * 13 / 10));
        p = c[0] | c[1] << 8 | c[2] << 16;
    }
    if (a == frost && w == frostW && h == frostH) return false;
    frost.swap(a); frostW = w; frostH = h;
    return true;
}
static void paintFrost(Bitmap& out, int w, int h) { // stretch it back smoothly
    BitmapData d; Rect all(0, 0, w, h);
    out.LockBits(&all, ImageLockModeWrite, PixelFormat32bppPARGB, &d);
    for (int y = 0; y < h; y++) {
        float fy = min(max((y + .5f) / 4 - .5f, 0.f), frostH - 1.f); int y0 = int(fy), y1 = min(y0 + 1, frostH - 1), v = int((fy - y0) * 256);
        DWORD* row = (DWORD*)((BYTE*)d.Scan0 + y * d.Stride);
        for (int x = 0; x < w; x++) {
            float fx = min(max((x + .5f) / 4 - .5f, 0.f), frostW - 1.f); int x0 = int(fx), x1 = min(x0 + 1, frostW - 1), u = int((fx - x0) * 256);
            DWORD p = 0xFF000000, q[4] = { frost[y0 * frostW + x0], frost[y0 * frostW + x1], frost[y1 * frostW + x0], frost[y1 * frostW + x1] };
            for (int s = 0; s < 24; s += 8) {
                int t = (q[0] >> s & 255) * (256 - u) + (q[1] >> s & 255) * u, b = (q[2] >> s & 255) * (256 - u) + (q[3] >> s & 255) * u;
                p |= DWORD((t * (256 - v) + b * v) >> 16) << s;
            }
            row[x] = p;
        }
    }
    out.UnlockBits(&d);
}

// ---------- putting a frame on the screen ----------
static void updateNote(const std::vector<Tile>& v) {
    note = settings.demo ? "Demo only. Choose Set up devices in the menu to connect your own."
        : !switches::any() && climate::list().empty() ? "Choose Set up devices in the menu to connect your lights." 
        : v.empty() && switches::any() ? "Every switch is hidden. The menu can show them again."
        : settings.look.glass == "frosted" && !frostWorks ? "Frosted glass needs Windows 10 version 2004 or later." : switches::message();
}
static void prepare(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
}
static void layer(Graphics& g, GraphicsPath& clip, int gw, int gh, float alpha, SizeF size, const std::function<void(Graphics&)>& draw) {
    if (alpha <= 0) return;
    // Content is drawn on its own sheet, faded, then cut to the shape of the glass
    Bitmap sheet(gw, gh, PixelFormat32bppPARGB);
    {
        Graphics c(&sheet); prepare(c);
        float x = (gw - size.Width * scale) / 2, y = settings.anchor.v == "top" ? 0 : gh - size.Height * scale;
        c.TranslateTransform(x, y); c.ScaleTransform(scale, scale);
        draw(c);
    }
    if (alpha < 1) {
        BitmapData d; Rect all(0, 0, gw, gh); int a = int(alpha * 256);
        sheet.LockBits(&all, ImageLockModeRead | ImageLockModeWrite, PixelFormat32bppPARGB, &d);
        for (int y = 0; y < gh; y++) { BYTE* p = (BYTE*)d.Scan0 + y * d.Stride; for (int x = 0; x < gw * 4; x++) p[x] = BYTE(p[x] * a >> 8); }
        sheet.UnlockBits(&d);
    }
    TextureBrush b(&sheet, WrapModeClamp);
    g.FillPath(&b, &clip);
}
static void render() {
    if (!visible) return;
    auto v = shown();
    updateNote(v);
    Theme t = theme();
    RECT r = glassRect();
    if (drag.moving) { r = { drag.window.left, drag.window.top, drag.window.left + int(roundf(glassW)), drag.window.top + int(roundf(glassH)) }; }
    int gw = r.right - r.left, gh = r.bottom - r.top, pad = int(PAD * scale);
    Dib dib(gw + pad * 2, gh + pad * 2);
    if (!dib.px) return;
    {
        Bitmap bmp(dib.w, dib.h, dib.w * 4, PixelFormat32bppPARGB, (BYTE*)dib.px);
        Graphics g(&bmp); prepare(g);
        float rad = (20 + 8 * min(max(openness, 0.f), 1.f)) * scale;
        GraphicsPath shape; rounded(shape, RectF(0, 0, REAL(gw), REAL(gh)), rad);
        g.TranslateTransform(REAL(pad), REAL(pad));
        // Soft shadow, outside the glass only
        g.SetClip(&shape, CombineModeExclude);
        for (int i = 0; i < 9; i++) {
            float e = i * 1.3f * scale; GraphicsPath p; rounded(p, RectF(-e, -e + 2.5f * scale, gw + e * 2, gh + e * 2), rad + e);
            SolidBrush b(Color(7, 0, 0, 0)); g.FillPath(&b, &p);
        }
        g.ResetClip();
        if (frostWorks) {
            if (frost.empty() || animating || drag.moving) grabFrost(r);
            if (!frost.empty()) { Bitmap f(gw, gh, PixelFormat32bppPARGB); paintFrost(f, gw, gh); TextureBrush b(&f, WrapModeClamp); g.FillPath(&b, &shape); }
        }
        SolidBrush tint(t.tint); g.FillPath(&tint, &shape);
        { // light falling on the glass
            LinearGradientBrush b(PointF(0, 0), PointF(gw * .26f, REAL(gh)), Color(0, 0, 0, 0), Color(0, 0, 0, 0));
            Color c[] = { Color(56, 255, 255, 255), Color(10, 255, 255, 255), Color(0, 255, 255, 255), Color(23, 255, 255, 255) }; REAL at[] = { 0, .32f, .6f, 1 };
            b.SetInterpolationColors(c, at, 4); b.SetWrapMode(WrapModeTileFlipXY); g.FillPath(&b, &shape);
        }
        layer(g, shape, gw, gh, 1 - openness * 3, pillSize(v), [&](Graphics& c) { drawPill(c, t, v); });
        SizeF ps = panelSize(v);
        layer(g, shape, gw, gh, min(1.f, (openness - .3f) / .6f), ps, [&](Graphics& c) { drawPanel(c, t, v, ps); });
        { // bright rim
            LinearGradientBrush b(PointF(0, 0), PointF(REAL(gw) * .7f, REAL(gh)), t.edge, t.edge);
            Color c[] = { t.edge, t.edge2, t.edge2, t.edge }; REAL at[] = { 0, .38f, .66f, 1 };
            b.SetInterpolationColors(c, at, 4); b.SetWrapMode(WrapModeTileFlipXY);
            float half = .6f * scale; GraphicsPath p; rounded(p, RectF(half, half, gw - half * 2, gh - half * 2), rad - half);
            Pen pen(&b, 1.2f * scale); g.DrawPath(&pen, &p);
        }
    }
    GdiFlush();
#ifdef LIGHT_ISLAND_TEST
    if (const char* f = getenv("LI_FRAME")) { // the last frame, for the screenshots
        HANDLE h = CreateFileA(f, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD n; int head[2] = { dib.w, dib.h };
        WriteFile(h, head, 8, &n, nullptr); WriteFile(h, dib.px, dib.w * dib.h * 4, &n, nullptr); CloseHandle(h);
    }
#endif
    POINT at{ r.left - pad, r.top - pad }, zero{}; SIZE size{ dib.w, dib.h };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(win, nullptr, &at, &size, dib.dc, &zero, 0, &blend, ULW_ALPHA);
}

// ---------- opening and closing ----------
static void retarget(bool animate) {
    auto v = shown();
    updateNote(v);
    SizeF s = isOpen ? panelSize(v) : pillSize(v);
    float w = roundf(s.Width * scale), h = roundf(s.Height * scale);
    if (animate && visible && (fabsf(w - toW) > .5f || fabsf(h - toH) > .5f || openness != float(isOpen))) {
        fromW = glassW; fromH = glassH; fromO = openness; toW = w; toH = h;
        BOOL motion = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
        if (motion) { animStart = GetTickCount64(); animating = true; SetTimer(win, T_ANIM, 10, nullptr); return; }
    }
    if (animating && fabsf(w - toW) < .5f && fabsf(h - toH) < .5f) return;
    glassW = toW = w; glassH = toH = h; openness = isOpen; animating = false;
    render();
}
static void step() {
    float t = min(1.f, (GetTickCount64() - animStart) / (isOpen ? 300.f : 230.f)), u = t - 1;
    float e = isOpen ? 1 + 1.9f * u * u * u + .9f * u * u : 1 + u * u * u; // opening overshoots slightly
    glassW = fromW + (toW - fromW) * e; glassH = fromH + (toH - fromH) * e;
    openness = fromO + (isOpen - fromO) * t;
    if (t >= 1) { animating = false; glassW = toW; glassH = toH; openness = isOpen; KillTimer(win, T_ANIM); }
    render();
}
static void setOpen(bool open) {
    if (settings.look.shape == "panel") open = true;
    KillTimer(win, T_OPEN); KillTimer(win, T_LEAVE);
    if (open == isOpen) return;
    isOpen = open; hot.clear(); pressed.clear(); focusKey.clear(); scroll = 0;
    if (open) { inSettings = false; remote.clear(); climate::refresh(); switches::refresh(); }
    if (frostWorks) SetTimer(win, T_GLASS, open ? 70 : 200, nullptr);
    retarget(true);
}
static bool pointerInside() { POINT p; GetCursorPos(&p); RECT r = glassRect(); return PtInRect(&r, p); }
static void leaveSoon() { SetTimer(win, T_LEAVE, 450, nullptr); }
static void setVisible(bool show) {
    visible = show;
    if (show) { checkAnchor(); retarget(false); ShowWindow(win, SW_SHOWNOACTIVATE); render(); } else ShowWindow(win, SW_HIDE);
    switches::setQuiet(!show);
}

// ---------- actions ----------
static void toggle(const Tile& t, bool on) {
    if (t.online != 1) return;
    waiting[t.key] = { on, GetTickCount64() + 9000 };
    switches::set(t, on);
    SetTimer(win, T_PULSE, 40, nullptr);
}
static void changeLook(const std::string& k, const std::string& v) {
    Look& l = settings.look;
    if (k == "shape") l.shape = v; else if (k == "open") l.open = v; else if (k == "tint") l.tint = v; else if (k == "accent") l.accent = v;
    else if (k == "columns") l.columns = atoi(v.c_str());
    else if (k == "glass") { l.glass = v; applyGlass(); }
    else if (k == "size") { l.size = v; updateScale(); }
    settings.save();
    retarget(k != "size"); render();
}
static void setOpacity(float x) { // x in panel units
    for (auto& h : hits) if (h.id == "opacity") settings.look.opacity = int(roundf(15 + 80 * min(1.f, max(0.f, (x - h.r.X - 8) / (h.r.Width - 16)))));
    render();
}
static bool autostart(int change = -1) {
    HKEY k; bool on = false; wchar_t path[MAX_PATH]; GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring want = L"\"" + std::wstring(path) + L"\"";
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k, nullptr)) return false;
    if (change == 1) RegSetValueExW(k, L"LightIsland", 0, REG_SZ, (const BYTE*)want.c_str(), DWORD((want.size() + 1) * 2));
    if (change == 0) RegDeleteValueW(k, L"LightIsland");
    wchar_t have[600] = L""; DWORD n = sizeof have - 2;
    on = !RegQueryValueExW(k, L"LightIsland", nullptr, nullptr, (BYTE*)have, &n) && want == have;
    RegCloseKey(k);
    return on;
}
static int popup(const std::vector<std::pair<int, std::wstring>>& items, int checked = 0, int checked2 = 0, int checked3 = 0, HMENU icons = nullptr) {
    HMENU m = CreatePopupMenu();
    for (auto& i : items) AppendMenuW(m, i.first ? MF_STRING | (i.first == checked || i.first == checked2 || i.first == checked3 ? MF_CHECKED : 0) : MF_SEPARATOR, i.first, i.second.c_str());
    if (icons) InsertMenuW(m, 1, MF_BYPOSITION | MF_POPUP, UINT_PTR(icons), L"Icon"); // destroyed with its parent
    POINT p; GetCursorPos(&p);
    inMenu = true;
    SetForegroundWindow(win); // so the menu closes when the user clicks elsewhere
    int r = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, win, nullptr);
    PostMessageW(win, WM_NULL, 0, 0);
    DestroyMenu(m);
    inMenu = false; leaveSoon();
    return r;
}
static void mainMenu() {
    std::vector<std::pair<int, std::wstring>> m = { { M_TOGGLE, visible ? L"Hide island\tCtrl+Alt+L" : L"Show island\tCtrl+Alt+L" }, { M_CUSTOMISE, L"Customise…" }, { M_SETUP, L"Set up devices…" } };
    if (!settings.hidden.empty()) m.push_back({ M_UNHIDE, L"Show hidden switches (" + std::to_wstring(settings.hidden.size()) + L")" });
    m.push_back({ 0, L"" }); m.push_back({ M_PINNED, L"Keep on top" }); m.push_back({ M_AUTOSTART, L"Start with Windows" }); m.push_back({ M_AWAY, L"Control lights away from home" }); m.push_back({ 0, L"" }); m.push_back({ M_QUIT, L"Quit" });
    bool starts = autostart(), away = settings.away && !climate::loginNow().id.empty();
    switch (popup(m, settings.pinned ? M_PINNED : 0, starts ? M_AUTOSTART : 0, away ? M_AWAY : 0)) {
    case M_TOGGLE: setVisible(!visible); break;
    case M_CUSTOMISE: if (!visible) setVisible(true); setOpen(true); inSettings = true; scroll = 0; retarget(true); break;
    case M_SETUP: openSetup(win); break;
    case M_UNHIDE: settings.hidden.clear(); settings.save(); retarget(true); render(); break;
    case M_AWAY:
        settings.away = !away; settings.save();
        if (!settings.away) { climate::forgetLogin(); switches::save(); }
        else if (climate::loginNow().id.empty()) openSetup(win); else switches::refresh();
        break;
    case M_PINNED: settings.pinned = !settings.pinned; settings.save(); SetWindowPos(win, settings.pinned ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); break;
    case M_AUTOSTART: autostart(!starts); break;
    case M_QUIT: DestroyWindow(win); break;
    }
}
static void activate(const std::string& id) {
    size_t c = id.find(':');
    std::string k = id.substr(0, c), v = c == std::string::npos ? "" : id.substr(c + 1);
    if (k == "tile") { for (auto& t : shown()) if (t.key == v) toggle(t, !t.on); }
    else if (k == "off") { for (auto& t : shown()) if (t.on && isLight(t)) toggle(t, false); }
    else if (k == "remote") { remote = v; scroll = 0; focusKey.clear(); retarget(true); }
    else if (k == "back") { remote.clear(); scroll = 0; focusKey.clear(); retarget(true); }
    else if (k == "acpower") climate::change(v, "power");
    else if (k == "ac") { size_t d = v.find(':'); climate::change(remote, v.substr(0, d), d == std::string::npos ? 0 : atoi(v.c_str() + d + 1)); }
    else if (k == "more") return mainMenu();
    else if (k == "tune") { inSettings = !inSettings; scroll = 0; focusKey.clear(); retarget(true); }
    else if (k == "reset") { settings.look = Look(); updateScale(); settings.anchor = preset("top-right", monitorAt(settings.anchor.x, settings.anchor.y).rcWork); applyGlass(); settings.save(); retarget(false); }
    else if (k == "pos") { settings.anchor = preset(v, monitorAt(settings.anchor.x, settings.anchor.y).rcWork); settings.save(); }
    else if (k != "opacity") return changeLook(k, v);
    render();
}
static void tileMenu(const std::string& key) {
    std::string now;
    for (auto& t : switches::tiles()) if (t.key == key) now = t.icon;
    HMENU icons = CreatePopupMenu(); int n = 0;
    for (auto& c : iconChoices) AppendMenuW(icons, MF_STRING | (now == c.id ? MF_CHECKED : 0), M_ICON + n++, c.label);
    int r = popup({ { M_RENAME, L"Rename…" }, { M_HIDE, L"Hide from island" } }, 0, 0, 0, icons);
    if (r >= M_ICON) { settings.icons[key] = iconChoices[r - M_ICON].id; settings.save(); render(); }
    if (r == M_HIDE) { settings.hidden.insert(key); settings.save(); retarget(true); render(); }
    if (r == M_RENAME) for (auto& t : switches::tiles()) if (t.key == key) openRename(win, key, t.name);
}

static void remoteMenu(const std::string& id) {
    if (popup({ { M_RENAME, L"Rename…" } }) == M_RENAME) for (auto& a : climate::list()) if (a.id == id) openRename(win, id, a.name);
}

static PointF inPanel(LPARAM l) { // window position -> panel units
    float x = GET_X_LPARAM(l) - int(PAD * scale), y = GET_Y_LPARAM(l) - int(PAD * scale);
    return PointF(x / scale, y / scale);
}
static std::string hitAt(PointF p) {
    if (isOpen && !animating) for (auto& h : hits) if (h.r.Contains(p)) return h.id;
    return "";
}
static void drop() { // settle after a drag: remember which side of the screen it is on
    RECT g = drag.window;
    int w = int(glassW), h = int(glassH), mx = g.left + w / 2, my = g.top + h / 2;
    RECT k = monitorAt(mx, my).rcWork;
    float f = float(mx - k.left) / (k.right - k.left);
    std::string side = f < .36f ? "left" : f > .64f ? "right" : "center", v = my < (k.top + k.bottom) / 2 ? "top" : "bottom";
    Anchor a; a.known = true; a.h = side; a.v = v;
    a.x = side == "left" ? g.left : side == "right" ? g.left + w : mx; a.y = v == "top" ? g.top : g.top + h;
    settings.anchor = a; updateScale();
    Anchor s = preset(v + "-" + side, k); // tidy up when dropped near an edge or the middle
    if (abs(a.x - s.x) < 26 * scale) a.x = s.x;
    if (abs(a.y - s.y) < 26 * scale) a.y = s.y;
    a.x = min(max(a.x, int(k.left)), int(k.right)); a.y = min(max(a.y, int(k.top)), int(k.bottom));
    settings.anchor = a; settings.save();
}

static UINT taskbarCreated;
static void trayIcon(DWORD what) {
    NOTIFYICONDATAW n{}; n.cbSize = sizeof n; n.hWnd = win; n.uID = 1; n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP; n.uCallbackMessage = WM_TRAY;
    n.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    lstrcpyW(n.szTip, APP_NAME);
    Shell_NotifyIconW(what, &n);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == taskbarCreated && m) { trayIcon(NIM_ADD); return 0; }
    switch (m) {
    case WM_TIMER:
        if (w == T_ANIM) { if (animating) step(); else KillTimer(h, T_ANIM); }
        else if (w == T_OPEN) { KillTimer(h, T_OPEN); if (pointerInside() && !drag.down) setOpen(true); }
        else if (w == T_LEAVE) { if (inMenu || drag.down || dialogOpen()) return 0; KillTimer(h, T_LEAVE); if ((!inSettings || !isOpen) && !pointerInside()) setOpen(false); }
        else if (w == T_PULSE) { if (waiting.empty()) KillTimer(h, T_PULSE); render(); }
        else if (w == T_GLASS && visible && !animating && !drag.moving && grabFrost(glassRect())) render();
        return 0;
    case WM_SWITCHES: retarget(true); if (!animating) render(); return 0;
    case WM_SHOW_ISLAND: if (!visible) setVisible(true); setOpen(true); retarget(true); SetTimer(h, T_LEAVE, 4000, nullptr); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE; // using the island never interrupts what the user is typing in
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{ sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t);
        if (drag.down) {
            POINT p; GetCursorPos(&p);
            int dx = p.x - drag.cursor.x, dy = p.y - drag.cursor.y;
            if (!drag.moving && abs(dx) + abs(dy) > 6 * scale && !animating) drag.moving = true;
            if (drag.moving) { RECT g = glassRect(); drag.window = { g.left + dx, g.top + dy, g.right + dx, g.bottom + dy }; render(); }
            return 0;
        }
        PointF p = inPanel(l);
        if (pressed == "opacity") { setOpacity(p.X); return 0; }
        std::string now = hitAt(p);
        if (now != hot) { hot = now; render(); }
        if (!isOpen && settings.look.open == "hover") SetTimer(h, T_OPEN, 130, nullptr);
        return 0;
    }
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, !isOpen || !hot.empty() ? IDC_HAND : IDC_ARROW)); return TRUE;
    case WM_MOUSELEAVE: KillTimer(h, T_OPEN); if (!hot.empty()) { hot.clear(); render(); } leaveSoon(); return 0;
    case WM_LBUTTONDOWN: {
        SetCapture(h); focusKey.clear();
        PointF p = inPanel(l);
        pressed = hitAt(p);
        if (pressed.empty()) { drag.down = true; drag.moving = false; GetCursorPos(&drag.cursor); KillTimer(h, T_OPEN); }
        else if (pressed == "opacity") setOpacity(p.X);
        else render();
        return 0;
    }
    case WM_LBUTTONUP: {
        bool moved = drag.moving, tapped = drag.down && !moved;
        std::string was = pressed;
        if (moved) drop();
        drag.down = drag.moving = false; pressed.clear();
        ReleaseCapture();
        if (moved) { retarget(false); render(); leaveSoon(); }
        else if (tapped && !isOpen) setOpen(true);
        else if (was == "opacity") settings.save();
        else if (!was.empty() && was == hitAt(inPanel(l))) activate(was);
        else render();
        return 0;
    }
    case WM_CAPTURECHANGED: if (drag.down) { drag.down = drag.moving = false; render(); } return 0;
    case WM_RBUTTONUP: { std::string id = hitAt(inPanel(l)); if (id.compare(0, 5, "tile:") == 0) tileMenu(id.substr(5)); else if (id.compare(0, 7, "remote:") == 0) remoteMenu(id.substr(7)); else mainMenu(); return 0; }
    case WM_MOUSEWHEEL: if (isOpen && scrollMax > 0) { scroll = min(scrollMax, max(0.f, scroll - GET_WHEEL_DELTA_WPARAM(w) * .6f)); render(); } return 0;
    case WM_KEYDOWN: {
        if (w == VK_ESCAPE) { if (inSettings || !remote.empty()) { inSettings = false; remote.clear(); scroll = 0; retarget(true); render(); } else setOpen(false); return 0; }
        if (!isOpen) { if (w == VK_RETURN || w == VK_SPACE || w == VK_TAB) setOpen(true); return 0; }
        if (hits.empty()) return 0;
        int n = int(hits.size()), at = -1;
        for (int i = 0; i < n; i++) if (hits[i].id == focusKey) at = i;
        if (focusKey == "opacity" && (w == VK_LEFT || w == VK_RIGHT)) { settings.look.opacity = min(95, max(15, settings.look.opacity + (w == VK_RIGHT ? 5 : -5))); settings.save(); render(); return 0; }
        if (w == VK_TAB || w == VK_RIGHT || w == VK_LEFT) {
            bool back = w == VK_LEFT || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0);
            focusKey = hits[at < 0 ? (back ? n - 1 : 0) : (at + (back ? n - 1 : 1)) % n].id; render();
        }
        if ((w == VK_RETURN || w == VK_SPACE) && at >= 0) activate(focusKey);
        return 0;
    }
    case WM_KILLFOCUS: focusKey.clear(); leaveSoon(); return 0;
    case WM_HOTKEY: if (visible) setVisible(false); else { setVisible(true); SetForegroundWindow(h); } return 0;
    case WM_TRAY: if (l == WM_LBUTTONUP) setVisible(!visible); else if (l == WM_RBUTTONUP) mainMenu(); return 0;
    case WM_DISPLAYCHANGE: case WM_DPICHANGED: case WM_SETTINGCHANGE: checkAnchor(); retarget(false); render(); return 0;
    case WM_DESTROY: trayIcon(NIM_DELETE); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    CreateMutexW(nullptr, TRUE, L"LightIslandRunning");
    if (GetLastError() == ERROR_ALREADY_EXISTS) { // bring the running one forward instead
        if (HWND other = FindWindowW(L"LightIsland", nullptr)) PostMessageW(other, WM_SHOW_ISLAND, 0, 0);
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WSADATA ws; WSAStartup(MAKEWORD(2, 2), &ws);
    ULONG_PTR token; GdiplusStartupInput start; GdiplusStartup(&token, &start, nullptr);
    settings.load();

    WNDCLASSW c{}; c.lpfnWndProc = proc; c.hInstance = inst; c.lpszClassName = L"LightIsland"; c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (settings.pinned ? WS_EX_TOPMOST : 0), L"LightIsland", APP_NAME, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
    if (!win) return 1;
    trayIcon(NIM_ADD);
    RegisterHotKey(win, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'L');
    checkAnchor(); applyGlass();
    climate::start(win);
    switches::start(win);
    if (settings.demo) { switches::demo(); climate::demo(); }
    isOpen = settings.look.shape == "panel";
    setVisible(true);
    if (!switches::any() && climate::list().empty()) openSetup(win);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (dialogMessage(m)) continue;
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    ExitProcess(0); // the switch threads hold nothing that needs saving
}
