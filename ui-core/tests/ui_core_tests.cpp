// horizon-ui-core on its own: the scale rule, anchors, the font setup without any platform font, and a headless ImGui
// frame with the menu, the bar, a toast and a widget of a fake plugin (PanelHost with an in-memory settings map).
// Runs on every platform the library builds for (no window, no GPU). Exit code 0 = all passed.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "horizon_ui/anchor.h"
#include "horizon_ui/host_keys.h"
#include "horizon_ui/panels.h"
#include "horizon_ui/scale.h"
#include "horizon_ui/toast_queue.h"
#include "horizon_ui/ui.h"
#include "imgui.h"
#include "horizon_imgui.h" // HZ_ICON_* (after imgui.h)
#include "horizon_ui/otmf_icons.h"
#include "horizon_ui/ckui.h"

#ifndef HORIZON_UI_FONT_DIR
#define HORIZON_UI_FONT_DIR ""
#endif

namespace {

int g_fail = 0, g_pass = 0;
void check(bool ok, const char* what) {
    if (ok) {
        g_pass++;
    } else {
        g_fail++;
        std::printf("FAIL %s\n", what);
    }
}
bool near(float a, float b) { return std::fabs(a - b) < 0.0015f; }

using namespace horizon::ui;

void testScale() {
    DisplayScale d = displayScale(1080, 1920, 1080, 0, 0, false);
    check(near(d.base, 1.0f) && d.contentPct == 100 && d.menuPct == 85 && near(d.user, 1.0f) && near(d.scale, 1.0f), "1080p auto: 1.0");
    d = displayScale(1440, 2560, 1440, 0, 0, false);
    check(near(d.base, 1440.0f / 1080.0f) && d.contentPct == 90 && d.menuPct == 80 && near(d.user, 1.2f), "1440p auto: base 1.33 x 90 %");
    d = displayScale(2160, 3840, 2160, 0, 0, false);
    check(near(d.base, 2.0f) && near(d.user, 1.8f) && near(d.scale, 1.8f), "2160p auto: 1.8");
    d = displayScale(4320, 7680, 4320, 0, 0, false);
    check(near(d.base, 2.0f), "base at most 2");
    d = displayScale(720, 1280, 720, 0, 0, false);
    check(near(d.base, 1.0f) && d.contentPct == 100, "base at least 1, 720p");
    d = displayScale(1440, 2560, 1440, 110, 70, false);
    check(d.contentPct == 110 && d.menuPct == 70 && near(d.user, 1440.0f / 1080.0f * 1.1f), "settings used");
    d = displayScale(1080, 1920, 1080, 130, 65, false);
    check(d.contentPct == 100 && d.menuPct == 85, "out-of-range settings = auto");
    d = displayScale(1080, 1920, 1080, 79, 0, false);
    check(d.contentPct == 100, "79 % = auto");
    // the game window is small on a big monitor (TMUF at 640x480 on 2160p): the menu is made smaller to fit
    d = displayScale(2160, 640, 480, 0, 0, false);
    check(d.scale < d.user && d.scale >= 0.8f - 0.001f, "small window: fitted, not below 0.8");
    check(near(d.scale, fitScale(d.user, 640, 480, 85)), "same as fitScale");
    d = displayScale(2160, 0, 0, 0, 0, false);
    check(near(d.scale, d.user), "no window size: user scale");
    d = displayScale(1080, 1920, 1080, 0, 90, true);
    check(near(d.scale, fitScale(d.user, 1920, 1080, 95)), "fullscreen menu: 95 % share");
    check(contentSettingFrom(80) == 80 && contentSettingFrom(125) == 125 && contentSettingFrom(126) == 0, "content setting range");
    check(menuSizeSettingFrom(60) == 60 && menuSizeSettingFrom(75) == 0, "menu size values");
}

void testAnchor() {
    const Anchor a = anchorOf(1700, 900, 200, 100, 1920, 1080);
    check(a.valid && a.ax == 1.0f && a.ay == 1.0f, "bottom right anchor");
    float x = 0, y = 0;
    placeAt(a, 200, 100, 1920, 1080, x, y);
    check(near(x, 1700) && near(y, 900), "anchor round trip");
    placeAt(a, 200, 100, 3840, 2160, x, y);
    check(near(3840 - (x + 200), (1920 - 1900) * 2.0f), "keeps its edge at 4K");
    check(splitEntry("1,1,0,0,1,100,10,20,300,90,0,1.00", 1, 3) == "1,1,0,0,1,100,10,50,300,30,0,1.00", "split entry");
}

// ---- fake host for the panels
std::map<std::string, std::string> g_settings;
std::vector<std::string> g_log;
int g_draws = 0;
HorizonStyle g_style = {};
struct FakePlugin {
    std::string id, name;
    bool running = true, enabled = true;
} g_plugin{"wr-hunter", "WR Hunter"};

PanelOwner* owner() { return reinterpret_cast<PanelOwner*>(&g_plugin); }
PanelOwnerInfo info(const PanelOwner* o) {
    const FakePlugin* p = reinterpret_cast<const FakePlugin*>(o);
    PanelOwnerInfo i;
    i.id = p->id;
    i.name = p->name;
    return i;
}
PanelOwnerState stateOf(const PanelOwner* o) {
    const FakePlugin* p = reinterpret_cast<const FakePlugin*>(o);
    return PanelOwnerState{p->running, p->enabled, false};
}
void drawWidget(void*) {
    g_draws++;
    ImGui::TextUnformatted("12.345");
}

void frame(float w, float h, bool menu) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(w, h);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    panelsBeginFrame();
    PanelsFrame f;
    f.menuOpen = menu;
    panelsDrawWindows(f);
    Model m;
    m.hostVersion = "test";
    Actions a;
    bool open = menu;
    if (menu) drawMenu(m, a, &open);
    bool openMenu = false;
    drawBar(m, a, false, menu, &openMenu);
    std::vector<ToastView> toasts(1);
    toasts[0].owner = "host";
    toasts[0].title = "Toast";
    toasts[0].text = "from the test";
    drawToasts(toasts);
    ImGui::Render();
}

// Glyphs of player names: Latin Extended (Barlow), then the fallback font: Greek, Cyrillic, symbols, kana, and since
// 1.0.4 the "fancy" letters of nicknames (IPA, modifier letters, small capitals, super/subscripts, Latin Extended-D,
// Hebrew, Thai, Devanagari, halfwidth katakana).
const struct {
    ImWchar cp;
    const char* what;
} kNames[] = {{0x0142, "l with stroke"}, {0x0110, "D with stroke"}, {0x1EA1, "a with dot below"}, {0x0416, "Zhe"},
              {0x0436, "zhe"},           {0x03A9, "Omega"},         {0x03B1, "alpha"},          {0x2605, "black star"},
              {0x2660, "spade"},         {0x2192, "arrow right"},   {0x2713, "check mark"},     {0x30C4, "katakana tu"},
              {0x3042, "hiragana a"},    {0xFF21, "fullwidth A"},   {0x266A, "eighth note"},    {0x0250, "turned a"},
              {0x0281, "small capital inverted R"}, {0x02B7, "modifier w"}, {0x1D00, "small capital A"},
              {0x1D2C, "modifier capital A"}, {0x1D43, "modifier a"}, {0x1D9C, "modifier c"}, {0x2093, "subscript x"},
              {0x207F, "superscript n"}, {0xA730, "small capital F"}, {0xA731, "small capital S"}, {0x05D3, "dalet"},
              {0x05E7, "qof"}, {0x0E23, "thai ro rua"}, {0x0E2A, "thai so suea"}, {0x093F, "devanagari i sign"},
              {0x0968, "devanagari two"}, {0xFF6F, "halfwidth small tu"}, {0x2C71, "v with right hook"}};

void testFontsAndFrame() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    // no system fonts anywhere (Linux/Android without a resolver): every slot must still get a font
    setSystemFontResolver([](const char*) { return std::string(); });
    setFontFolder(HORIZON_UI_FONT_DIR);
    setIconFontFile(std::string(HORIZON_UI_FONT_DIR) + "lucide-subset.ttf");
    setTheme(kThemeStadium, HORIZON_GAME_TMNF);
    const float s = displayScale(1080, 1920, 1080, 0, 0, false).scale;
    loadFonts(s);
    applyStyle(s);
    const Fonts& f = fonts();
    check(f.body && f.bodyBold && f.title && f.small && f.mono && f.label && f.display, "seven font slots");
    unsigned char* px = nullptr;
    int tw = 0, th = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &tw, &th);
    check(px && tw > 0 && th > 0, "atlas builds");
    const bool barlow = *HORIZON_UI_FONT_DIR && f.body && f.body != f.mono && f.body->FindGlyphNoFallback(0x2014) != nullptr;
    check(!*HORIZON_UI_FONT_DIR || barlow, "Barlow from the font folder");
    check(!*HORIZON_UI_FONT_DIR || (f.body && f.body->FindGlyphNoFallback(static_cast<ImWchar>(HZ_ICON_LAYOUT_GRID)) != nullptr), "icons merged");
    if (*HORIZON_UI_FONT_DIR) {
        // player names (kNames): every glyph in the three fonts that show names
        for (ImFont* slot : {f.body, f.bodyBold, f.small})
            for (const auto& g : kNames) {
                char what[96];
                std::snprintf(what, sizeof(what), "name glyph %s (U+%04X)", g.what, static_cast<unsigned>(g.cp));
                check(slot->FindGlyphNoFallback(g.cp) != nullptr, what);
            }
        std::printf("atlas %d x %d, %d glyphs in body\n", tw, th, f.body->Glyphs.Size);
    }
    check(std::string(productLabel()) == "Horizon Client", "default product label");
    setProductLabel("OpenTMF");
    check(std::string(productLabel()) == "OpenTMF", "product label set");
    setProductLabel("");
    check(std::string(productLabel()) == "Horizon Client", "product label reset");
    fillHorizonStyle(g_style);
    check(g_style.size >= sizeof(HorizonStyle) - 64 && near(g_style.scale, s), "HorizonStyle filled");

    PanelHost h;
    h.ownerInfo = &info;
    h.ownerState = &stateOf;
    h.style = []() -> const HorizonStyle* { return &g_style; };
    h.gameState = []() { return static_cast<int>(HORIZON_STATE_SOLO_RACE); };
    h.getString = [](const std::string& k, const std::string& fb) {
        auto it = g_settings.find(k);
        return it == g_settings.end() ? fb : it->second;
    };
    h.setString = [](const std::string& k, const std::string& v) { g_settings[k] = v; };
    h.getInt = [](const std::string& k, int fb) {
        auto it = g_settings.find(k);
        return it == g_settings.end() ? fb : std::atoi(it->second.c_str());
    };
    h.setInt = [](const std::string& k, int v) { g_settings[k] = std::to_string(v); };
    h.log = [](int, const char* who, const char* text) { g_log.push_back(std::string(who) + ": " + text); };
    setPanelHost(h);

    HorizonPanelDef def = {};
    def.size = sizeof(def);
    def.key = "run";
    def.title = "Run";
    def.flags = HORIZON_PANEL_HUD;
    def.draw = &drawWidget;
    check(panelRegister(owner(), &def) == HORIZON_OK, "register a HUD panel");
    def.key = "Bad Key";
    check(panelRegister(owner(), &def) == HORIZON_ERR_INVALID_ARG, "bad key refused");
    check(!g_log.empty() && g_log[0].rfind("wr-hunter: panel \"run\"", 0) == 0, "logged under the plugin id");

    for (int i = 0; i < 4; i++) frame(1920, 1080, false);
    check(g_draws > 0, "widget drawn with the menu closed");
    float r[6] = {};
    check(panelTestInfo("wr-hunter", "run", r) == 1 && r[2] > 0.0f && r[4] >= 0.0f, "widget placed in its slot");
    check(panelVisible(owner(), "run") == 1, "panel visible");
    for (int i = 0; i < 3; i++) frame(1920, 1080, true);
    check(true, "menu frame");

    panelsSaveAll();
    const std::string entry = g_settings[std::string(keys::kPanelPrefix) + "wr-hunter.run"];
    int fields = entry.empty() ? 0 : 1;
    for (char c : entry) fields += c == ',';
    check(fields == 16, "saved entry: 12 fields + anchor");

    g_plugin.enabled = false;
    g_draws = 0;
    for (int i = 0; i < 2; i++) frame(1920, 1080, false);
    check(g_draws == 0, "switched-off plugin: no draw");
    g_plugin.enabled = true;

    panelsRemoveOwner(owner());
    check(panelTestInfo("wr-hunter", "run", r) == -1, "removed with its owner");
    ImGui::DestroyContext();
}

void testProductName() {
    check(std::string(horizon::ui::productName()) == "HORIZON", "product name: default");
    horizon::ui::setProductName("OPENTMF");
    check(std::string(horizon::ui::productName()) == "OPENTMF", "product name: set");
    horizon::ui::setProductName(nullptr);
    check(std::string(horizon::ui::productName()) == "HORIZON", "product name: nullptr falls back");
    horizon::ui::setProductName("OPENTMF");
    horizon::ui::setProductName("");
    check(std::string(horizon::ui::productName()) == "HORIZON", "product name: empty falls back");
}

void testToastQueue() {
    horizon::ToastQueue q;
    horizon::ToastItem t;
    t.title = "a";
    q.push(t);
    horizon::ToastConditions c;
    q.step(16, c);
    check(q.visible().size() == 1, "toast shown");
}

// ---- atlas size per scale (Stadium, no system fonts: what a phone gets)
struct AtlasInfo {
    int w = 0, h = 0, usedH = 0, glyphs = 0;
    unsigned long long hash = 0; // FNV-1a over the Alpha8 pixels: the same number = the same atlas
    double ms = 0.0;
    bool names = true; // body, bodyBold and small have the name glyphs of kNames
};

AtlasInfo atlasAt(float scale) {
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    setSystemFontResolver([](const char*) { return std::string(); });
    setFontFolder(HORIZON_UI_FONT_DIR);
    setIconFontFile(std::string(HORIZON_UI_FONT_DIR) + "lucide-subset.ttf");
    setTheme(kThemeStadium, HORIZON_GAME_TMNF);
    AtlasInfo a;
    const auto t0 = std::chrono::steady_clock::now();
    loadFonts(scale);
    unsigned char* px = nullptr;
    io.Fonts->GetTexDataAsAlpha8(&px, &a.w, &a.h);
    a.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    a.hash = 1469598103934665603ull;
    for (size_t i = 0, n = static_cast<size_t>(a.w) * static_cast<size_t>(a.h); px && i < n; ++i)
        a.hash = (a.hash ^ px[i]) * 1099511628211ull;
    for (int y = a.h - 1; px && y >= 0 && !a.usedH; --y)
        for (int x = 0; x < a.w; ++x)
            if (px[static_cast<size_t>(y) * a.w + x]) {
                a.usedH = y + 1;
                break;
            }
    for (int i = 0; i < io.Fonts->Fonts.Size; ++i) a.glyphs += io.Fonts->Fonts[i]->Glyphs.Size;
    const Fonts& f = fonts();
    for (ImFont* slot : {f.body, f.bodyBold, f.small})
        for (const auto& g : kNames)
            if (!slot || !slot->FindGlyphNoFallback(g.cp)) a.names = false;
    ImGui::DestroyContext(ctx);
    return a;
}

// The phone case (OpenTMF, content scale 125 %): scale 1.25 (720p/1080p), 1.67 (1440p), 2.5 (2160p). 1.0 is the desktop
// at 1080p and must stay as it was; 1.8 is the desktop at 2160p. Bounds: 1.0 within 2048 x 2048 (1.0.2), every scale
// within 2048 x 4096 (8 MB as Alpha8), all with the name glyphs.
void testAtlasSizes() {
    if (!*HORIZON_UI_FONT_DIR) return; // without the bundled fonts the atlas says nothing
    for (float s : {1.0f, 1.2f, 1.25f, 1.67f, 1.8f, 2.0f, 2.5f}) {
        const AtlasInfo a = atlasAt(s);
        std::printf("atlas scale %.2f: %d x %d (%.0f MB Alpha8, rows used %d), %d glyphs, %s, hash %016llx, %.0f ms\n", s, a.w, a.h,
                    a.w * static_cast<double>(a.h) / (1024.0 * 1024.0), a.usedH, a.glyphs, a.names ? "name glyphs" : "NAME GLYPHS MISSING",
                    a.hash, a.ms);
        char what[96];
        std::snprintf(what, sizeof(what), "atlas at scale %.2f within %s", s, s < 1.1f ? "2048 x 2048" : "2048 x 4096");
        check(s < 1.1f ? (a.w <= 2048 && a.h <= 2048) : (a.w <= 2048 && a.h <= 4096) || (a.w <= 4096 && a.h <= 2048), what);
        std::snprintf(what, sizeof(what), "name glyphs at scale %.2f", s);
        check(a.names, what);
    }
}

// ck::stripCodes: the game's rules for $ codes, UTF-8 kept whole, "fancy" letters outside the BMP turned into letters.
void testStripCodes() {
    check(ck::stripCodes("$f00Red$oBold $$5 $l[http://x.y]Link$l $123$h[abc]Help") == "RedBold $5 Link Help", "codes, links");
    check(ck::stripCodes("$fffA$0g$$$") == "Ag$", "1-digit colour, $ at the end");
    check(ck::stripCodes("$09BC") == "C", "at most 3 colour digits");
    // "$f" + subscript x (E2 82 93): the colour stops at the non-hex byte, the x stays whole
    check(ck::stripCodes("$f\xE2\x82\x93y") == "\xE2\x82\x93y", "colour before a multi-byte letter");
    // "$" + Thai ro rua (E0 B8 A3): one code, the whole character (before: one byte, the rest drew as \"?\")
    check(ck::stripCodes("a$\xE0\xB8\xA3" "b") == "ab", "code letter is a whole character");
    // mathematical bold A (F0 9D 90 80), script small b (F0 9D 92 B7), bold digit 7 (F0 9D 9F 95), bold alpha (F0 9D 9B 82)
    check(ck::stripCodes("\xF0\x9D\x90\x80\xF0\x9D\x92\xB7\xF0\x9D\x9F\x95") == "Ab7", "math letters and digits");
    check(ck::stripCodes("\xF0\x9D\x9B\x82") == "\xCE\xB1", "math Greek alpha");
    // squared A, negative circled B, regional indicators D E (F0 9F 84 B0, F0 9F 85 91, F0 9F 87 A9, F0 9F 87 AA)
    check(ck::stripCodes("\xF0\x9F\x84\xB0\xF0\x9F\x85\x91\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA") == "ABDE", "enclosed letters");
    check(ck::stripCodes("\xF0\x9F\x98\x80x") == "\xF0\x9F\x98\x80x", "other characters outside the BMP stay");
    check(ck::stripCodes("\xFF" "a\xC3") == "\xFF" "a\xC3", "bytes that are not UTF-8 stay");
    check(ck::plainLetter(0x1D455) == 'h' && ck::plainLetter(0x1D7FF) == '9' && ck::plainLetter(0x1F600) == 0, "plainLetter");
}

// otmf_icons.h (OpenTMF names) has the same values as the HZ_ICON_* list; tools/gen_otmf_icons.py --check compares all.
void testOtmfIcons() {
    check(OTMF_ICON_SETTINGS == HZ_ICON_SETTINGS && std::string(OTMF_ICON_SETTINGS_U8) == HZ_ICON_SETTINGS_U8, "otmf icon: settings");
    check(OTMF_ICON_MENU == HZ_ICON_MENU && std::string(OTMF_ICON_MENU_U8) == HZ_ICON_MENU_U8, "otmf icon: menu");
    check(OTMF_ICON_LAYOUT_GRID == HZ_ICON_LAYOUT_GRID && std::string(OTMF_ICON_LAYOUT_GRID_U8) == HZ_ICON_LAYOUT_GRID_U8,
          "otmf icon: layout grid");
    check(OTMF_ICON_COUNT >= 50, "otmf icon count");
}

} // namespace

int main() {
    testScale();
    testAnchor();
    testProductName();
    testToastQueue();
    testStripCodes();
    testFontsAndFrame();
    testAtlasSizes();
    testOtmfIcons();
    std::printf("horizon-ui-core: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
