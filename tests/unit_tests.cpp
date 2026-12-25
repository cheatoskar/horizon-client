// Unit tests for the host's pure logic: profile.json, plugin.json, hotkeys, settings, JSON writer.
#include <windows.h>
#include <shlobj.h>
#pragma comment(lib, "shell32.lib")

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "common/exit_safe_thread.h"
#include "common/forever_variant.h"
#include "common/hotkeys.h"
#include "common/json.h"
#include "common/modules.h"
#include "common/profile.h"
#include "common/settings.h"
#include "common/setup.h"
#include "common/util.h"
#include "horizon_plugin.h"
#include "host/game/browsersearch_core.h"
#include "host/game/browsersearch_sites.h"
#include "horizon_ui/gamefont_core.h"
#include "host/game/forever_poll.h"
#include "host/game/trackindex_core.h"
#include "host/game/trackindex_sites.h"
#include "host/bridge_logic.h"
#include "host/d3dchain.h"
#include "host/exe_known.h"
#include "host/keepbindings_sites.h"
#include "host/onlinefix_names.h"
#include "host/input_gate.h"
#include "gamectl/gamectl_pick.h"
#include "gamectl/gamectl_ghost.h"
#include "gamectl/gamectl_replay.h"
#include "host/stats_log.h"
#include "horizon_ui/toast_queue.h"
#include "../tests/abi12/abi12_sizes.h"
#include "horizon_ui/ui_theme.h"
#include "horizon_ui/ckui.h" // ck::look (no ImGui part without imgui.h)

// ABI 1.3 layout: one minor for three branches' additions, appended after the 1.2 tables in a fixed order
// (open_page, notify, bridge_request, bridge_state; post_present at the end of the device callbacks).
// ABI12_* are the sizes the 1.2 test plugin (tests/abi12) is built with.
static_assert(sizeof(void*) == 4, "the plugin ABI is 32-bit x86");
static_assert(HORIZON_ABI == 1 && HORIZON_ABI_MINOR == 13, "ABI 1.13");
static_assert(offsetof(HorizonGameInfo, variant) == offsetof(HorizonGameInfo, safe_mode) + 4 && sizeof(HorizonGameInfo) == offsetof(HorizonGameInfo, variant) + 8,
              "1.11 appends variant and install_folder to HorizonGameInfo");
// ABI 1.8 themes: HorizonStyle grows at the end; the 1.7 style ended with font_mono at 240 bytes.
static_assert(offsetof(HorizonStyle, font_mono) + sizeof(void*) == 240 && offsetof(HorizonStyle, theme) == 240, "1.8 style fields start after 1.7");
static_assert(offsetof(HorizonStyle, accent_deep) == 248 && offsetof(HorizonStyle, radius_pill) == 520, "1.8 style layout");
static_assert(offsetof(HorizonStyle, font_label) == 532 && offsetof(HorizonStyle, font_small) + sizeof(void*) == 544, "the 1.8 style ends at 544");
static_assert(offsetof(HorizonStyle, menu_flags) == 544 && offsetof(HorizonStyle, menu_tint) == 548 && offsetof(HorizonStyle, menu_blur) == 564,
              "1.9 style fields start after 1.8");
static_assert(offsetof(HorizonStyle, menu_blur_h) == 572 && offsetof(HorizonStyle, font_display) == 576, "the 1.9 style ends at 580");
static_assert(offsetof(HorizonStyle, widget_alpha) == 580 && offsetof(HorizonStyle, card) == 584 && sizeof(HorizonStyle) == 600,
              "nothing else in the 1.10 style");
static_assert(HORIZON_HOST_FLAG_CAPTURE == 0x01u && HORIZON_HOST_FLAG_PHOTO == 0x02u && HORIZON_HOST_FLAG_COMPETITION_PATCH == 0x200u, "ABI 1.10 host flags");
static_assert(offsetof(HorizonPanelDef, default_bg) == offsetof(HorizonPanelDef, default_h) + sizeof(float), "ABI 1.10 panel default_bg");
static_assert(HORIZON_PANEL_ON_MAP == 0x40u && (HORIZON_PANEL_ON_MAP & (HORIZON_PANEL_OWN_TABS | HORIZON_PANEL_SQUARE | HORIZON_PANEL_NO_BACKGROUND | HORIZON_PANEL_START_HIDDEN | HORIZON_PANEL_HUD | HORIZON_PANEL_MENU_PAGE)) == 0, "ABI 1.10 panel flag");
static_assert(HORIZON_MENU_FULLSCREEN == 0x01u && HORIZON_MENU_BLUR == 0x02u, "ABI 1.9 menu flags");
static_assert(HORIZON_THEME_STADIUM == 0u && HORIZON_THEME_EXCHANGE == 1u && HORIZON_THEME_CLASSIC == 2u, "ABI 1.9: theme values");
static_assert(offsetof(HorizonHostApi, select_panel) == offsetof(HorizonHostApi, suspend_widgets) + sizeof(void*),
              "ABI 1.9: select_panel is the one field after suspend_widgets");
// ABI 1.13: video_frame is the one field after select_panel; the panel bits and the frame's layout
static_assert(offsetof(HorizonHostApi, video_frame) == offsetof(HorizonHostApi, select_panel) + sizeof(void*) &&
                  sizeof(HorizonHostApi) == offsetof(HorizonHostApi, video_frame) + sizeof(void*),
              "ABI 1.13: video_frame follows select_panel and ends the table");
static_assert(HORIZON_PANEL_VIDEO == 0x100u && HORIZON_PANEL_VIDEO_ON == 0x200u &&
                  ((HORIZON_PANEL_VIDEO | HORIZON_PANEL_VIDEO_ON) & (HORIZON_PANEL_MENU_PAGE | HORIZON_PANEL_HUD | HORIZON_PANEL_START_HIDDEN |
                                                                    HORIZON_PANEL_NO_BACKGROUND | HORIZON_PANEL_SQUARE | HORIZON_PANEL_OWN_TABS |
                                                                    HORIZON_PANEL_ON_MAP | HORIZON_PANEL_IN_RACE)) == 0,
              "ABI 1.13: the video bits are their own");
static_assert(HORIZON_VIDEO_EXPORT == 1u && HORIZON_VIDEO_PHOTO == 2u, "ABI 1.13: video frame kinds");
static_assert(offsetof(HorizonVideoFrame, time_ms) == 12 && offsetof(HorizonVideoFrame, scale) == 24 && sizeof(HorizonVideoFrame) == 28,
              "ABI 1.13: HorizonVideoFrame layout");
static_assert(HORIZON_PANEL_OWN_TABS == 0x20u && !(HORIZON_PANEL_OWN_TABS & (HORIZON_PANEL_MENU_PAGE | HORIZON_PANEL_HUD | HORIZON_PANEL_START_HIDDEN |
                                                                      HORIZON_PANEL_NO_BACKGROUND | HORIZON_PANEL_SQUARE)),
              "ABI 1.9: HORIZON_PANEL_OWN_TABS is its own bit");
static_assert(HORIZON_PANEL_SQUARE == 0x10u && !(HORIZON_PANEL_SQUARE & (HORIZON_PANEL_MENU_PAGE | HORIZON_PANEL_HUD | HORIZON_PANEL_START_HIDDEN | HORIZON_PANEL_NO_BACKGROUND)), "ABI 1.7: HORIZON_PANEL_SQUARE is its own bit");
static_assert(offsetof(HorizonHostApi, host_flags) + sizeof(void*) == ABI12_HOST_API_SIZE, "1.2 table ends with host_flags");
static_assert(offsetof(HorizonHostApi, open_page) == ABI12_HOST_API_SIZE, "open_page is the first 1.3 field");
static_assert(offsetof(HorizonHostApi, notify) == ABI12_HOST_API_SIZE + 4, "notify follows open_page");
static_assert(offsetof(HorizonHostApi, bridge_request) == ABI12_HOST_API_SIZE + 8, "bridge_request follows notify");
static_assert(offsetof(HorizonHostApi, bridge_state) == ABI12_HOST_API_SIZE + 12, "bridge_state follows bridge_request");
static_assert(offsetof(HorizonHostApi, ui_metrics) == ABI12_HOST_API_SIZE + 16, "ui_metrics (1.4) follows the 1.3 table");
static_assert(offsetof(HorizonHostApi, suspend_widgets) == ABI12_HOST_API_SIZE + 20, "suspend_widgets (1.5) follows ui_metrics");
static_assert(sizeof(HorizonHostApi) == ABI12_HOST_API_SIZE + 32, "1.5 ended with suspend_widgets; 1.9 added select_panel, 1.13 video_frame");
static_assert(offsetof(HorizonUiMetrics, page_h) == 32 && sizeof(HorizonUiMetrics) == 36, "HorizonUiMetrics layout");
static_assert(offsetof(HorizonDeviceCallbacks, post_present) == ABI12_DEVICE_CALLBACKS_SIZE, "post_present appended");
static_assert(sizeof(HorizonDeviceCallbacks) == ABI12_DEVICE_CALLBACKS_SIZE + 4, "nothing else in the 1.3 callbacks");
static_assert(sizeof(HorizonPluginInfo) == ABI12_PLUGIN_INFO_SIZE, "HorizonPluginInfo unchanged");

using namespace horizon;

static int g_failed = 0, g_passed = 0;
#define CHECK(cond)                                                                \
    do {                                                                           \
        if (cond) {                                                                \
            g_passed++;                                                            \
        } else {                                                                   \
            g_failed++;                                                            \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                 \
        }                                                                          \
    } while (0)

// Themes (General -> Display): the tokens per theme and per game, and what plugins see through HorizonStyle (ABI 1.8)
// from new hosts, old hosts (a 1.7 style without the theme fields) and no host.
static bool sameRgb(const ui::Rgba& c, uint32_t hex) {
    const ui::Rgba h = ui::hexRgba(hex);
    return std::fabs(c.r - h.r) < 0.002f && std::fabs(c.g - h.g) < 0.002f && std::fabs(c.b - h.b) < 0.002f;
}
static bool sameColour(const HorizonColor& c, const ui::Rgba& t) {
    return std::fabs(c.r - t.r) < 0.002f && std::fabs(c.g - t.g) < 0.002f && std::fabs(c.b - t.b) < 0.002f && std::fabs(c.a - t.a) < 0.002f;
}
static void testThemes() {
    using namespace horizon::ui;
    // Stadium: the same for every game
    const Tokens st = themeTokens(kThemeStadium, HORIZON_GAME_TMNF);
    CHECK(st.theme == kThemeStadium);
    CHECK(sameRgb(st.accent, 0x40e894) && sameRgb(st.accentInk, 0x06120d) && sameRgb(st.bg, 0x081013));
    CHECK(sameRgb(st.text, 0xeef6f2) && sameRgb(st.muted, 0xa9bdb5) && sameRgb(st.text2, 0xcfdcd6) && sameRgb(st.headerBand, 0x0d2148));
    CHECK(st.radius == 0.0f && st.radiusSm == 0.0f && st.radiusLg == 0.0f && st.radiusWidget == 0.0f && st.upperLabels);
    CHECK(std::fabs(st.skew - 0.2493f) < 0.001f);
    CHECK(std::fabs(st.rowSelected.a - 0.14f) < 0.001f && std::fabs(st.row.a - 0.055f) < 0.001f);
    CHECK(std::fabs(st.widgetBg.a - 0.45f) < 0.001f && std::fabs(st.widgetGhost.a - 0.35f) < 0.001f && std::fabs(st.widgetYou.a - 0.45f) < 0.001f);
    CHECK(sameRgb(st.ahead, 0x7ab8ff) && sameRgb(st.behind, 0xff7a6b));
    CHECK(sameRgb(themeTokens(kThemeStadium, HORIZON_GAME_TMUF).accent, 0x40e894));
    CHECK(sameRgb(themeTokens(kThemeStadium, 0).accent, 0x40e894));
    // Exchange: the website's greys and the game's colour (bright for lines, deep for filled buttons)
    struct G {
        uint32_t game, bright, deep;
    };
    const G games[] = {{HORIZON_GAME_TMNF, 0xd92828, 0xaa1c1c}, {HORIZON_GAME_TMUF, 0x3987e5, 0x1d5f96}, {HORIZON_GAME_ESWC, 0xc98500, 0x8a5c00},
                       {HORIZON_GAME_SUNRISE, 0xd95926, 0xa03d16}, {HORIZON_GAME_ORIGINAL, 0x9085e9, 0x5d4fc2}, {0, 0xd92828, 0xaa1c1c},
                       {0x80, 0xd92828, 0xaa1c1c}};
    for (const G& g : games) {
        const Tokens ex = themeTokens(kThemeExchange, g.game);
        CHECK(ex.theme == kThemeExchange && sameRgb(ex.accent, g.bright) && sameRgb(ex.accentDeep, g.deep));
        CHECK(sameRgb(ex.accentGround, g.bright) && std::fabs(ex.accentGround.a - 0.16f) < 0.001f);
        CHECK(sameRgb(ex.widgetYou, g.bright) && std::fabs(ex.widgetYou.a - 0.45f) < 0.001f);
    }
    const Tokens ex = themeTokens(kThemeExchange, HORIZON_GAME_TMUF);
    CHECK(sameRgb(ex.bg, 0x303030) && sameRgb(ex.surface, 0x3e3e3e) && sameRgb(ex.surface2, 0x494949) && sameRgb(ex.surface3, 0x525252));
    CHECK(sameRgb(ex.header, 0x222222) && sameRgb(ex.field, 0x2a2a2a) && sameRgb(ex.fieldBorder, 0x585858));
    CHECK(sameRgb(ex.text, 0xeeeeee) && sameRgb(ex.text2, 0xdddddd) && sameRgb(ex.muted, 0xa8aaae) && sameRgb(ex.accentInk, 0xffffff));
    CHECK(ex.radius == 10.0f && ex.radiusSm == 6.0f && ex.radiusPill == 15.0f && ex.radiusWidget == 4.0f && ex.skew == 0.0f && !ex.upperLabels);
    CHECK(std::fabs(ex.widgetBg.a - 0.66f) < 0.001f && std::fabs(ex.widgetGhost.a - 0.12f) < 0.001f && sameRgb(ex.behind, 0xff8a7a));
    // the setting: 1 Exchange, anything else Stadium (the default)
    CHECK(themeFromSetting(1) == kThemeExchange && themeFromSetting(0) == kThemeStadium && themeFromSetting(7) == kThemeStadium &&
          themeFromSetting(-1) == kThemeStadium);
    CHECK(themeTokens(42, HORIZON_GAME_TMUF).theme == kThemeStadium);

    // what plugins read (ckui): a 1.8 host's style as it is
    HorizonStyle s = {};
    s.size = sizeof(HorizonStyle);
    s.scale = 1.5f;
    s.accent = HorizonColor{0.85f, 0.16f, 0.16f, 1.0f};
    s.theme = HORIZON_THEME_EXCHANGE;
    s.style_flags = 0;
    s.skew = 0.0f;
    s.radius_pill = 22.5f;
    s.accent_deep = HorizonColor{0.67f, 0.11f, 0.11f, 1.0f};
    s.widget_you = HorizonColor{0.85f, 0.16f, 0.16f, 0.45f};
    int fontBody = 0, fontLabel = 0;
    s.font_body = &fontBody;
    s.font_label = &fontLabel;
    CHECK(HORIZON_STYLE_HAS(&s, theme) && HORIZON_STYLE_HAS(&s, font_small));
    ck::Look L = ck::look(&s);
    CHECK(!L.legacy && ck::exchange(L) && !L.upper && L.radiusPill == 22.5f && L.scale == 1.5f);
    CHECK(L.accentDeep.r == 0.67f && L.widgetYou.a == 0.45f && L.fontLabel == &fontLabel);
    CHECK(L.fontBold == &fontBody && L.fontSmall == &fontBody); // not given: the body font
    s.theme = HORIZON_THEME_STADIUM;
    s.style_flags = HORIZON_STYLE_UPPER_LABELS;
    s.skew = 0.2493f;
    L = ck::look(&s);
    CHECK(!ck::exchange(L) && L.upper && L.skew == 0.2493f);
    CHECK(ck::caps(L, "Settings###settings") == "SETTINGS###settings" && ck::caps(L, "Edit layout##x") == "EDIT LAYOUT##x");
    // an older host (1.7): its style ends at font_mono; the theme fields are made from what it has
    HorizonStyle old = s;
    old.size = static_cast<uint32_t>(offsetof(HorizonStyle, theme));
    old.theme = HORIZON_THEME_EXCHANGE; // stale memory past the end must not be read
    old.skew = 9.0f;
    old.radius_sm = 15.0f;
    CHECK(!HORIZON_STYLE_HAS(&old, theme) && HORIZON_STYLE_HAS(&old, font_mono));
    L = ck::look(&old);
    CHECK(L.legacy && L.theme == HORIZON_THEME_STADIUM && !L.upper && L.skew == 0.0f && L.radiusPill == 15.0f);
    CHECK(L.accentDeep.r == old.accent.r && L.fontLabel == &fontBody && L.fontBold == &fontBody);
    CHECK(ck::caps(L, "Settings") == "Settings");
    // a style that stops one field short of the end counts as older too (no partial 1.8 fields)
    HorizonStyle cut = s;
    cut.size = static_cast<uint32_t>(offsetof(HorizonStyle, font_small));
    CHECK(HORIZON_STYLE_HAS(&cut, font_bold) && !HORIZON_STYLE_HAS(&cut, font_small) && ck::look(&cut).legacy);
    // no host style at all: Stadium
    L = ck::look(static_cast<const HorizonStyle*>(nullptr));
    const Tokens def = themeTokens(kThemeStadium, 0);
    CHECK(!L.legacy && !ck::exchange(L) && L.upper && sameColour(L.accent, def.accent) && sameColour(L.widgetBg, def.widgetBg) &&
          sameColour(L.accentInk, def.accentInk) && sameColour(L.headerBand, def.headerBand) && std::fabs(L.skew - def.skew) < 0.001f);
    CHECK(sameColour(L.menuTint, def.menuTint));
}

// ABI 1.9 and round 2 of the themes: the glass tint, the menu layout per theme, the first-start screen, the cycler.
// Classic (theme 2): the tokens of 0.3, read and written as host.json ui.theme 2; plugins draw it as an older host's look.
// The Background levels (ui.background) and the tint's alpha.
static void testClassicAndBackground() {
    using namespace horizon::ui;
    CHECK(themeFromSetting(2) == kThemeClassic && themeFromSetting(1) == kThemeExchange && themeFromSetting(0) == kThemeStadium);
    CHECK(themeFromSetting(3) == kThemeStadium && themeFromSetting(-1) == kThemeStadium);
    CHECK(std::string(themeName(kThemeClassic)) == "Classic" && std::string(themeName(kThemeExchange)) == "Exchange" &&
          std::string(themeName(9)) == "Stadium");
    CHECK(cardLayout(kThemeClassic) && cardLayout(kThemeExchange) && !cardLayout(kThemeStadium) && !cardLayout(5));
    const Tokens c = themeTokens(kThemeClassic, HORIZON_GAME_TMUF); // the game does not change Classic
    const Tokens c2 = themeTokens(kThemeClassic, HORIZON_GAME_TMNF);
    CHECK(c.theme == kThemeClassic && c.accent.r == c2.accent.r && c.accent.g == c2.accent.g);
    CHECK(std::fabs(c.accent.r * 255.0f - 255.0f) < 0.01f && std::fabs(c.accent.g * 255.0f - 107.0f) < 0.01f &&
          std::fabs(c.accent.b * 255.0f - 26.0f) < 0.01f); // #ff6b1a
    CHECK(std::fabs(c.bg.r * 255.0f - 10.0f) < 0.01f && std::fabs(c.bg.b * 255.0f - 17.0f) < 0.01f && std::fabs(c.bg.a - 0.97f) < 0.001f);
    CHECK(std::fabs(c.surface.r * 255.0f - 27.0f) < 0.01f && std::fabs(c.text2.r * 255.0f - 195.0f) < 0.01f);
    CHECK(c.radiusSm == 10.0f && c.radius == 14.0f && c.radiusLg == 20.0f && c.radiusWidget == 0.0f && c.skew == 0.0f && !c.upperLabels);
    CHECK(c.header.a == 0.0f && c.headerBand.a == 0.0f && c.fieldBorder.a == 0.0f && c.row.a == 0.0f);
    CHECK(std::fabs(c.button.r * 255.0f - 42.0f) < 0.01f && std::fabs(c.widgetYou.a - 0.30f) < 0.001f);
    // the menu: Classic opens as a window until the player picks one
    CHECK(!menuFullscreen(kMenuByTheme, kThemeClassic) && menuFullscreen(kMenuFullscreen, kThemeClassic));
    // Background: Light .40, Medium .62 (default), Dark .80; anything else Medium
    CHECK(backgroundFromSetting(0) == kBackgroundLight && backgroundFromSetting(2) == kBackgroundDark);
    CHECK(backgroundFromSetting(1) == kBackgroundMedium && backgroundFromSetting(7) == kBackgroundMedium && backgroundFromSetting(-3) == kBackgroundMedium);
    CHECK(std::fabs(backgroundAlpha(kBackgroundLight) - 0.40f) < 0.001f && std::fabs(backgroundAlpha(kBackgroundMedium) - 0.62f) < 0.001f &&
          std::fabs(backgroundAlpha(kBackgroundDark) - 0.80f) < 0.001f && std::fabs(backgroundAlpha(42) - 0.62f) < 0.001f);
    CHECK(backgroundAlpha(kBackgroundLight) < backgroundAlpha(kBackgroundMedium) && backgroundAlpha(kBackgroundMedium) < backgroundAlpha(kBackgroundDark));

    // what plugins read from a Classic style: the legacy look (no capitals, upright), the host's own tokens
    HorizonStyle s = {};
    s.size = sizeof(HorizonStyle);
    s.theme = HORIZON_THEME_CLASSIC;
    s.accent = HorizonColor{1.0f, 0.42f, 0.10f, 1.0f};
    s.radius_sm = 10.0f;
    s.menu_tint = HorizonColor{0.04f, 0.05f, 0.07f, 0.80f};
    ck::Look L = ck::look(&s);
    CHECK(L.legacy && !ck::exchange(L) && L.theme == HORIZON_THEME_CLASSIC && !L.upper && L.skew == 0.0f);
    CHECK(L.accent.g == 0.42f && L.radiusSm == 10.0f && L.menuTint.a == 0.80f);
    s.theme = HORIZON_THEME_EXCHANGE;
    CHECK(!ck::look(&s).legacy && ck::exchange(ck::look(&s)));
    s.theme = HORIZON_THEME_STADIUM;
    CHECK(!ck::look(&s).legacy && !ck::exchange(ck::look(&s)));
    s.theme = 7; // a theme of a later host: neither, drawn from the tokens (Stadium's shapes)
    CHECK(!ck::look(&s).legacy && !ck::exchange(ck::look(&s)));
}

static void testMenuLook() {
    using namespace horizon::ui;
    // the tint over the blurred game
    const Tokens st = themeTokens(kThemeStadium, HORIZON_GAME_TMNF), ex = themeTokens(kThemeExchange, HORIZON_GAME_TMUF);
    CHECK(std::fabs(st.menuTint.r * 255.0f - 6.0f) < 0.01f && std::fabs(st.menuTint.g * 255.0f - 12.0f) < 0.01f &&
          std::fabs(st.menuTint.b * 255.0f - 16.0f) < 0.01f && std::fabs(st.menuTint.a - 0.62f) < 0.001f);
    CHECK(std::fabs(ex.menuTint.r * 255.0f - 20.0f) < 0.01f && std::fabs(ex.menuTint.a - 0.60f) < 0.001f);
    // the menu: fullscreen or a window; until the player picks one, Stadium fullscreen and Exchange a window
    CHECK(menuFullscreen(kMenuByTheme, kThemeStadium) && !menuFullscreen(kMenuByTheme, kThemeExchange));
    CHECK(menuFullscreen(kMenuFullscreen, kThemeExchange) && !menuFullscreen(kMenuWindow, kThemeStadium));
    CHECK(menuFullscreen(7, kThemeStadium) && !menuFullscreen(-1, kThemeExchange)); // unknown values: the theme's own
    // the first-start screen: once, and not on an install that has display settings already
    CHECK(welcomeWanted(false, false, false));  // new install
    CHECK(welcomeWanted(false, true, false));   // host.json without any ui.* key
    CHECK(!welcomeWanted(false, true, true));   // an install the player set up
    CHECK(!welcomeWanted(true, false, false) && !welcomeWanted(true, true, true)); // done
    CHECK(welcomeWanted(false, false, true));   // ui.* keys but no host.json of its own (the shared setup): first start of this game
    CHECK(welcomeWantedVersion(0) && welcomeWantedVersion(kWelcomeVersion - 1) && !welcomeWantedVersion(kWelcomeVersion)); // once per version
    {
        // HORIZON_PANEL_ON_MAP: WR Hunter's Records in its own window (HUD | SQUARE | ON_MAP), the case of 2026-11-27
        const uint32_t rec = HORIZON_PANEL_HUD | HORIZON_PANEL_SQUARE | HORIZON_PANEL_ON_MAP;
        CHECK(panelHiddenOffMap(rec, false, false, HORIZON_STATE_MAIN_MENU));   // main menu, menu closed: hidden
        CHECK(panelHiddenOffMap(rec, false, false, HORIZON_STATE_LOADING) && panelHiddenOffMap(rec, false, false, HORIZON_STATE_EDITOR) &&
              panelHiddenOffMap(rec, false, false, HORIZON_STATE_UNKNOWN));
        CHECK(panelHiddenOffMap(rec, true, false, HORIZON_STATE_MAIN_MENU));    // the Horizon menu open off a map: still hidden
        CHECK(!panelHiddenOffMap(rec, true, false, HORIZON_STATE_SOLO_RACE));   // the menu open on a map: shown
        CHECK(!panelHiddenOffMap(rec, false, true, HORIZON_STATE_MAIN_MENU));   // layout mode: shown
        CHECK(!panelHiddenOffMap(rec, false, false, HORIZON_STATE_SOLO_RACE) && !panelHiddenOffMap(rec, false, false, HORIZON_STATE_END_RACE) &&
              !panelHiddenOffMap(rec, false, false, HORIZON_STATE_NET_RACE) && !panelHiddenOffMap(rec, false, false, HORIZON_STATE_REPLAY));
        CHECK(!panelHiddenOffMap(HORIZON_PANEL_HUD | HORIZON_PANEL_SQUARE, false, false, HORIZON_STATE_MAIN_MENU)); // without the flag: as before
        // HORIZON_PANEL_IN_RACE: WR Hunter's run widgets, hidden in a replay (TMO 2026-12-07), shown in a race and its end screen
        const uint32_t run = rec | HORIZON_PANEL_IN_RACE;
        CHECK(panelHiddenOffMap(run, false, false, HORIZON_STATE_REPLAY) && panelHiddenOffMap(run, false, false, HORIZON_STATE_MAIN_MENU));
        CHECK(!panelHiddenOffMap(run, false, false, HORIZON_STATE_SOLO_RACE) && !panelHiddenOffMap(run, false, false, HORIZON_STATE_END_RACE) &&
              !panelHiddenOffMap(run, false, false, HORIZON_STATE_NET_RACE));
        CHECK(!panelHiddenOffMap(run, false, true, HORIZON_STATE_REPLAY));       // layout mode: shown
        CHECK(!panelHiddenOffMap(HORIZON_PANEL_HUD | HORIZON_PANEL_IN_RACE, false, false, HORIZON_STATE_REPLAY)); // IN_RACE needs ON_MAP
    }
    {
        // ABI 1.13: widgets in videos and photos. Input Display (HUD | VIDEO | VIDEO_ON), TMX top (VIDEO only), the sample's
        // Clock before 1.13 (HUD only)
        const uint32_t inputs = HORIZON_PANEL_HUD | HORIZON_PANEL_NO_BACKGROUND | HORIZON_PANEL_VIDEO | HORIZON_PANEL_VIDEO_ON;
        const uint32_t top = HORIZON_PANEL_HUD | HORIZON_PANEL_ON_MAP | HORIZON_PANEL_VIDEO;
        CHECK(panelVideoDefault(inputs, false) && !panelVideoDefault(top, false));
        CHECK(panelVideoDefault(top, true));                                     // "Hide in photos and videos" was off before 1.13
        CHECK(!panelVideoDefault(HORIZON_PANEL_HUD | HORIZON_PANEL_VIDEO_ON, true)); // VIDEO_ON alone: the plugin can't draw into videos
        CHECK(panelInVideo(inputs, HORIZON_VIDEO_EXPORT, true, false, true, false));
        CHECK(!panelInVideo(inputs, HORIZON_VIDEO_PHOTO, true, false, true, false)); // photos: their own choice, off by default
        CHECK(panelInVideo(inputs, HORIZON_VIDEO_PHOTO, false, true, true, false));
        CHECK(!panelInVideo(inputs, HORIZON_VIDEO_EXPORT, true, true, false, false)); // not on screen (a tab, hidden)
        CHECK(!panelInVideo(inputs, HORIZON_VIDEO_EXPORT, true, true, true, true));   // minimised to its icon
        CHECK(!panelInVideo(HORIZON_PANEL_HUD, HORIZON_VIDEO_EXPORT, true, true, true, false)); // a plugin that can't (no VIDEO)
        CHECK(!panelInVideo(HORIZON_PANEL_MENU_PAGE | HORIZON_PANEL_VIDEO, HORIZON_VIDEO_EXPORT, true, true, true, false)); // not a widget
        CHECK(!panelInVideo(inputs, 0, true, true, true, false) && !panelInVideo(inputs, 3, true, true, true, false)); // unknown kinds
    }
    // the cycler steps and wraps
    CHECK(ck::cycleIndex(0, 3, 1) == 1 && ck::cycleIndex(2, 3, 1) == 0 && ck::cycleIndex(0, 3, -1) == 2 && ck::cycleIndex(1, 3, -1) == 0);
    CHECK(ck::cycleIndex(-1, 4, 1) == 0 && ck::cycleIndex(-1, 4, -1) == 3 && ck::cycleIndex(9, 4, 1) == 0 && ck::cycleIndex(2, 0, 1) == 2);
    CHECK(ck::cycleIndex(0, 1, 1) == 0 && ck::cycleIndex(0, 1, -1) == 0);

    // what plugins read: a 1.9 style gives the display font and the tint; a 1.8 one the title font and the theme's tint
    HorizonStyle s = {};
    s.size = sizeof(HorizonStyle);
    s.theme = HORIZON_THEME_EXCHANGE;
    int title = 0, display = 0;
    s.font_title = &title;
    s.font_display = &display;
    s.menu_tint = HorizonColor{0.1f, 0.2f, 0.3f, 0.5f};
    s.menu_flags = HORIZON_MENU_FULLSCREEN | HORIZON_MENU_BLUR;
    CHECK(HORIZON_STYLE_HAS(&s, font_display) && HORIZON_STYLE_HAS(&s, menu_blur));
    ck::Look L = ck::look(&s);
    CHECK(L.fontDisplay == &display && L.menuTint.b == 0.3f && L.menuTint.a == 0.5f);
    HorizonStyle v18 = s;
    v18.size = static_cast<uint32_t>(offsetof(HorizonStyle, menu_flags));
    CHECK(HORIZON_STYLE_HAS(&v18, font_small) && !HORIZON_STYLE_HAS(&v18, menu_flags) && !HORIZON_STYLE_HAS(&v18, font_display));
    L = ck::look(&v18);
    CHECK(!L.legacy && L.fontDisplay == &title && std::fabs(L.menuTint.a - 0.60f) < 0.001f && std::fabs(L.menuTint.r * 255.0f - 20.0f) < 0.01f);
    v18.theme = HORIZON_THEME_STADIUM;
    L = ck::look(&v18);
    CHECK(std::fabs(L.menuTint.a - 0.62f) < 0.001f && std::fabs(L.menuTint.b * 255.0f - 16.0f) < 0.01f);
    // a 1.9 style cut inside the new fields: no display font, no blur
    HorizonStyle cut = s;
    cut.size = static_cast<uint32_t>(offsetof(HorizonStyle, font_display));
    CHECK(HORIZON_STYLE_HAS(&cut, menu_blur_h) && !HORIZON_STYLE_HAS(&cut, font_display) && ck::look(&cut).fontDisplay == &title);
}

static void testProfile() {
    // the full format
    Profile p = parseProfile(R"({
      "format": 1, "profile": "My ESWC", "game": "eswc", "safe_mode": false, "menu_key": "Ctrl+Tab", "bar": false,
      "plugins": [ {"id": "eswc-autosave", "version": "2.0.0", "enabled": true},
                   {"id": "legacy-randomizer", "enabled": false},
                   "sample" ],
      "written_by": "TM Horizon 0.3.0", "written_at": "2026-11-11T19:00:00Z", "unknown_key": 5 })");
    CHECK(p.valid);
    CHECK(p.name == "My ESWC");
    CHECK(p.menuKey == "Ctrl+Tab");
    CHECK(!p.bar);
    CHECK(p.plugins.size() == 3);
    CHECK(p.find("eswc-autosave") && p.find("eswc-autosave")->version == "2.0.0");
    CHECK(p.find("legacy-randomizer") && !p.find("legacy-randomizer")->enabled);
    CHECK(p.find("sample") && p.find("sample")->enabled);
    CHECK(p.writtenBy == "TM Horizon 0.3.0");
    // UTF-8 BOM (PowerShell's Out-File) is fine
    CHECK(parseProfile("\xEF\xBB\xBF{\"format\":1}").valid);
    // safe mode, empty list
    Profile s = parseProfile(R"({"format":1,"safe_mode":true})");
    CHECK(s.valid && s.safeMode && s.plugins.empty() && s.bar);
    // errors: not JSON, no format, newer format, plugins not an array
    CHECK(!parseProfile("{nope").valid);
    CHECK(!parseProfile(R"({"plugins":[]})").valid);
    Profile newer = parseProfile(R"({"format":2})");
    CHECK(!newer.valid && newer.error.find("newer") != std::string::npos);
    CHECK(!parseProfile(R"({"format":1,"plugins":{}})").valid);
    // bad entries are skipped with a warning, the rest loads
    Profile w = parseProfile(R"({"format":1,"plugins":[{"id":"../evil"},{"id":"Upper"},5,{"id":"ok-1"},{"id":"ok-1"}]})");
    CHECK(w.valid && w.plugins.size() == 1 && w.warnings.size() == 4);
}

static void testManifest() {
    PluginManifest m = parsePluginManifest(R"({"id":"eswc-autosave","name":"ESWC Autosave","version":"2.0.0",
        "games":["eswc"],"online":"online-ok","abi":1})", "eswc-autosave");
    CHECK(m.valid && m.dll == "eswc-autosave.dll" && m.games == HORIZON_GAME_ESWC && !m.soloOnly && m.abi == 1 && m.enabledByDefault);
    CHECK(!parsePluginManifest(R"({"id":"other"})", "eswc-autosave").valid);  // id must match the folder
    CHECK(!parsePluginManifest(R"({"dll":"..\\x.dll"})", "a").valid);         // dll must stay in the folder
    PluginManifest d = parsePluginManifest(R"({"enabled_by_default":false})", "x");
    CHECK(d.valid && d.soloOnly && !d.enabledByDefault && d.dll == "x.dll" && !d.startupOnly);
    CHECK(parsePluginManifest(R"({"startup_only":true})", "x").startupOnly);
    CHECK(parsePluginManifest(R"({"icon":"icon.png"})", "x").icon == "icon.png");
    CHECK(parsePluginManifest(R"({"icon":"..\\x.png"})", "x").icon.empty()); // icon must stay in the folder
    CHECK(parsePluginManifest(R"({"icon":"sub/x.png"})", "x").icon.empty());
    // "ui": the size of the module's own window (logical px), defaults 480x320 / 820x560
    PluginManifest ui0 = parsePluginManifest(R"({})", "x");
    CHECK(ui0.uiMinW == 480.0f && ui0.uiMinH == 320.0f && ui0.uiPrefW == 820.0f && ui0.uiPrefH == 560.0f);
    PluginManifest ui1 = parsePluginManifest(R"({"ui":{"min_w":520,"min_h":360,"pref_w":860,"pref_h":600}})", "x");
    CHECK(ui1.valid && ui1.uiMinW == 520.0f && ui1.uiMinH == 360.0f && ui1.uiPrefW == 860.0f && ui1.uiPrefH == 600.0f);
    PluginManifest ui2 = parsePluginManifest(R"({"ui":{"min_w":700,"pref_w":600,"min_h":"x","pref_h":99999}})", "x");
    CHECK(ui2.valid && ui2.uiMinW == 700.0f && ui2.uiPrefW == 700.0f && ui2.uiMinH == 320.0f && ui2.uiPrefH == 560.0f);
    // save_replay names
    CHECK(replayStemFromName(L"My run.Replay.Gbx") == L"My run");
    CHECK(replayStemFromName(L"a\\b/c:d*?.replay.gbx") == L"a_b_c_d__");
    CHECK(replayStemFromName(L"trailing. . ") == L"trailing");
    CHECK(replayStemFromName(std::wstring(300, L'x')).size() == 120);
    CHECK(gameBitFromName("TMUF") == HORIZON_GAME_TMUF && gameBitFromName("x") == 0);
}

static void testHotkeys() {
    KeyCombo k;
    CHECK(parseKey("Insert", k) && k.vk == VK_INSERT && !k.ctrl && keyText(k) == "Insert");
    CHECK(parseKey("ctrl+tab", k) && k.vk == VK_TAB && k.ctrl && keyText(k) == "Ctrl+Tab");
    CHECK(parseKey("Shift+F11", k) && k.vk == VK_F11 && k.shift && keyText(k) == "Shift+F11");
    CHECK(parseKey("Ctrl+Shift+Alt+A", k) && k.vk == 'A' && k.ctrl && k.shift && k.alt);
    CHECK(parseKey("", k) && k.empty());
    CHECK(parseKey("None", k) && k.empty());
    CHECK(!parseKey("Ctrl", k));            // a modifier alone
    CHECK(!parseKey("F9+F10", k));          // two keys
    CHECK(!parseKey("Hyper+Q", k));         // unknown name
    CHECK(parseKey("0x78", k) && k.vk == VK_F9);

    HotkeyRegistry r;
    KeyCombo f9, ins;
    parseKey("F9", f9);
    parseKey("Insert", ins);
    int fired = 0;
    auto cb = [](void* u) { ++*static_cast<int*>(u); };
    const int menu = r.add("host", "Horizon", "menu", "Open menu", ins, nullptr, cb, &fired);
    const int save = r.add("eswc-autosave", "ESWC Autosave", "save", "Save replay now", f9, nullptr, cb, &fired);
    const int other = r.add("x", "X Mod", "go", "Go", f9, nullptr, cb, &fired);
    CHECK(r.find(save)->active && !r.find(save)->conflict.empty());     // first wins, conflict shown
    CHECK(!r.find(other)->active && r.find(other)->conflict.find("ESWC Autosave") != std::string::npos);
    CHECK(r.matching(f9).size() == 1);
    // a stored user binding wins over the default
    const std::string stored = "Ctrl+F9";
    const int third = r.add("y", "Y", "act", "Act", f9, &stored, cb, &fired);
    CHECK(keyText(r.find(third)->key) == "Ctrl+F9" && r.find(third)->active);
    // rebinding solves the conflict
    CHECK(r.rebind(other, "F10"));
    CHECK(r.find(other)->active && r.find(save)->conflict.empty());
    CHECK(!r.rebind(other, "Bogus"));
    // keys of other mods are marked, not disabled
    std::vector<ExternalKey> ext;
    KeyCombo f8;
    parseKey("F8", f8);
    ext.push_back(ExternalKey{f8, "TM Vibrant Shaders"});
    r.setExternal(ext);
    CHECK(r.rebind(menu, "F8"));
    CHECK(r.find(menu)->active && r.find(menu)->conflict.find("TM Vibrant Shaders") != std::string::npos);
    r.removeOwner("x");
    CHECK(r.find(other) == nullptr);
}

static void testSettings() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring path = std::wstring(tmp) + L"horizon_unit_test\\settings\\p.json";
    DeleteFileW(path.c_str());
    {
        SettingsFile s;
        CHECK(s.load(path)); // missing = empty
        CHECK(s.getInt("Mode", 7) == 7);
        s.setString("Mode", "best \"quoted\" \\ \xC3\xA4");
        s.setNumber("ScanReplays", 1);
        s.setNumber("Volume", 0.25);
        CHECK(s.dirty());
        CHECK(s.saveIfDirty());
        CHECK(!s.dirty());
    }
    SettingsFile t;
    CHECK(t.load(path));
    CHECK(t.getString("Mode", "") == "best \"quoted\" \\ \xC3\xA4");
    CHECK(t.getInt("ScanReplays", 0) == 1);
    CHECK(t.getFloat("Volume", 0) == 0.25f);
    CHECK(t.getInt("Mode", 3) == 3); // not a number
    CHECK(!t.loadText("[1,2]"));
}

// The shared setup: which keys stay per game, copy/replace, merging saves of two games, export/import, anchors.
static bool autosaveOnly(const std::string& id, void*) { return id == "eswc-autosave"; }
static bool localPick(const std::string& key, void*) { return setup::isLocalHostKey(key, &autosaveOnly, nullptr); }
static bool sharedPick(const std::string& key, void*) { return !setup::isLocalHostKey(key, &autosaveOnly, nullptr); }

static void testSharedSetup() {
    // key classes
    CHECK(setup::pluginOfKey("plugin.wr-hunter.enabled") == "wr-hunter");
    CHECK(setup::pluginOfKey("panel.scripts.w-clock-clock-d7a888") == "scripts");
    CHECK(setup::pluginOfKey("hotkey.horizon.menu") == "horizon");
    CHECK(setup::pluginOfKey("ui.content_scale").empty() && setup::pluginOfKey("plugin.").empty());
    CHECK(setup::pluginGameSpecific(HORIZON_GAME_LEGACY));
    CHECK(setup::pluginGameSpecific(HORIZON_GAME_ESWC));
    CHECK(!setup::pluginGameSpecific(HORIZON_GAME_ALL));
    CHECK(!setup::pluginGameSpecific(0));
    CHECK(localPick("bridge.key", nullptr) && localPick("bridge.instance", nullptr) && localPick("bridge.enabled", nullptr));
    CHECK(localPick("setup.shared", nullptr) && localPick("OnlineFix", nullptr) && localPick("pwin.tmx-browser", nullptr));
    CHECK(localPick("TrackIndex", nullptr)); // the index is per game install
    CHECK(localPick("plugin.eswc-autosave.enabled", nullptr) && localPick("panel.eswc-autosave.status", nullptr));
    CHECK(!localPick("plugin.scripts.enabled", nullptr) && !localPick("panel.scripts.w-clock-clock-d7a888", nullptr));
    CHECK(!localPick("ui.content_scale", nullptr) && !localPick("widgets.opacity", nullptr) && !localPick("hotkey.horizon.menu", nullptr));
    CHECK(!localPick("toasts.dnd", nullptr) && !localPick("bar", nullptr));
    CHECK(!setup::isLocalHostKey("plugin.eswc-autosave.enabled", nullptr, nullptr)); // no plugin list: shared
    CHECK(!setup::isExportableHostKey("bridge.key") && !setup::isExportableHostKey("setup.shared"));
    CHECK(setup::isExportableHostKey("OnlineFix") && setup::isExportableHostKey("panel.scripts.w-x"));
    // new install shared, existing install its own
    CHECK(setup::sharedDefault(false) == 1 && setup::sharedDefault(true) == 0);

    // "Copy from this game": the shared host.json gets this game's shared keys, nothing per game
    SettingsFile game, shared;
    CHECK(game.loadText(R"({"bridge.key":"secret","bridge.instance":"abc","setup.shared":1,"OnlineFix":0,"ui.content_scale":110,
        "panel.scripts.w-clock-clock-d7a888":"1,1,0,0,1,100,1110,18,0,0,0,1.00","plugin.eswc-autosave.enabled":1,"plugin.wr-hunter.enabled":1})"));
    CHECK(shared.loadText(R"({"ui.content_scale":90,"widgets.opacity":40,"bridge.key":"stray"})"));
    setup::copyKeys(game, shared, &sharedPick, nullptr, true);
    CHECK(shared.getInt("ui.content_scale", 0) == 110);
    CHECK(!shared.has("widgets.opacity")); // replaced: the game had none
    CHECK(shared.has("bridge.key"));        // not a shared key: left alone by the copy
    CHECK(shared.getInt("plugin.wr-hunter.enabled", 0) == 1 && !shared.has("plugin.eswc-autosave.enabled"));
    CHECK(shared.getString("panel.scripts.w-clock-clock-d7a888", "") == "1,1,0,0,1,100,1110,18,0,0,0,1.00");
    CHECK(!shared.has("OnlineFix") && !shared.has("setup.shared") && !shared.has("bridge.instance"));
    // values keep their type
    SettingsFile typed;
    typed.copyKey(game, "ui.content_scale");
    CHECK(typed.toText().find("\"ui.content_scale\": 110") != std::string::npos);
    typed.copyKey(game, "missing");
    CHECK(!typed.has("missing"));
    // the merged view a game reads: shared keys from the shared file, the rest from its own
    SettingsFile merged;
    setup::copyKeys(game, merged, &localPick, nullptr, false);
    setup::copyKeys(shared, merged, &sharedPick, nullptr, false);
    CHECK(merged.getString("bridge.key", "") == "secret" && merged.getInt("ui.content_scale", 0) == 110 && merged.getInt("OnlineFix", 1) == 0);

    // merging saves: two games write the same shared file, neither loses the other's change
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring path = std::wstring(tmp) + L"horizon_unit_test\\Horizon Client\\shared\\host.json";
    DeleteFileW(path.c_str());
    SettingsFile a, b;
    a.setMerging(true);
    b.setMerging(true);
    CHECK(a.load(path) && b.load(path));
    a.setNumber("ui.content_scale", 105);
    CHECK(a.saveIfDirty());
    b.setNumber("widgets.opacity", 50);
    CHECK(b.saveIfDirty());
    CHECK(b.getInt("ui.content_scale", 0) == 105); // b picked up a's key while saving
    a.remove("ui.content_scale");
    a.setString("hotkey.horizon.menu", "F2");
    CHECK(a.saveIfDirty());
    SettingsFile c;
    CHECK(c.load(path));
    CHECK(!c.has("ui.content_scale") && c.getInt("widgets.opacity", 0) == 50 && c.getString("hotkey.horizon.menu", "") == "F2");
    // Reset: clear() drops what is on disk too
    a.clear();
    a.setNumber("bar", 0);
    CHECK(a.saveIfDirty());
    CHECK(c.load(path) && c.keys().size() == 1 && c.getInt("bar", 1) == 0);
    // a normal (not merging) file still writes exactly what it holds
    SettingsFile plain;
    CHECK(plain.load(path));
    plain.setNumber("x", 1);
    CHECK(plain.saveIfDirty() && c.load(path) && c.keys().size() == 2);

    // export / import
    std::vector<setup::PluginSettings> ps = {{"scripts", R"({"enabled.clock":1,"clock.hideAfter":"0"})"}, {"wr-hunter", "{}"}, {"Bad Id", R"({"a":1})"}};
    const std::string file = setup::exportText(R"({"ui.content_scale":110,"bridge.key":"secret","nested":{"x":1}})", ps, "TrackMania Nations ESWC", "0.3.1");
    setup::Imported im;
    std::string err;
    CHECK(setup::importText(file, im, err));
    CHECK(im.game == "TrackMania Nations ESWC" && im.hostVersion == "0.3.1");
    SettingsFile ih;
    CHECK(ih.loadText(im.hostJson));
    CHECK(ih.getInt("ui.content_scale", 0) == 110 && !ih.has("bridge.key") && !ih.has("nested"));
    CHECK(im.plugins.size() == 1 && im.plugins[0].id == "scripts"); // empty and bad ids left out
    SettingsFile is;
    CHECK(is.loadText(im.plugins[0].json) && is.getInt("enabled.clock", 0) == 1 && is.getString("clock.hideAfter", "") == "0");
    CHECK(!setup::importText(R"({"format":"something-else","version":1})", im, err) && !err.empty());
    CHECK(!setup::importText(R"({"format":"horizon-setup","version":2})", im, err) && err.find("newer") != std::string::npos);
    CHECK(!setup::importText("not json", im, err));
    CHECK(setup::importText(R"({"format":"horizon-setup","version":1})", im, err) && im.plugins.empty());

    // anchors: a widget keeps its edge at any window size
    float x = 0, y = 0;
    // a widget split in three (WR Hunter's run widget): the old entry, stacked, without its anchor
    {
        const std::string old = "1,0,0,0,1,90,1500,300,220,90,0,1.25,2,0,0.10000,0.20000";
        CHECK(setup::splitEntry(old, 0, 3) == "1,0,0,0,1,90,1500,300,220,30,0,1.25");
        CHECK(setup::splitEntry(old, 2, 3) == "1,0,0,0,1,90,1500,360,220,30,0,1.25");
        CHECK(setup::splitEntry("0,0,0,0,1,100,-1,-1,0,0,0,1.00", 1, 3) == "0,0,0,0,1,100,-1,-1,0,0,0,1.00"); // unplaced stays unplaced
        CHECK(setup::splitEntry("", 0, 3).empty() && setup::splitEntry("1,2,3", 0, 3).empty() && setup::splitEntry(old, 3, 3).empty());
    }
    setup::Anchor tr = setup::anchorOf(1110, 18, 152, 60, 1280, 960); // top right at 1280x960
    CHECK(tr.valid && tr.ax == 1.0f && tr.ay == 0.0f);
    setup::placeAt(tr, 152, 60, 1280, 960, x, y);
    CHECK(x == 1110.0f && y == 18.0f);
    setup::placeAt(tr, 152, 60, 1920, 1080, x, y);
    CHECK(std::fabs((1920.0f - x - 152.0f) - 18.0f * 1920.0f / 1280.0f) < 1.0f && std::fabs(y - 18.0f * 1080.0f / 960.0f) < 1.0f);
    setup::placeAt(tr, 152, 60, 800, 600, x, y); // smaller window: still at the right edge, on screen
    CHECK(x + 152.0f <= 800.0f && x > 600.0f && y >= 0.0f);
    setup::Anchor bl = setup::anchorOf(10, 900, 200, 50, 1280, 960);
    CHECK(bl.ax == 0.0f && bl.ay == 1.0f);
    setup::placeAt(bl, 200, 50, 2560, 1440, x, y);
    CHECK(std::fabs(x - 20.0f) < 1.0f && std::fabs((1440.0f - y - 50.0f) - 10.0f * 1440.0f / 960.0f) < 1.0f);
    setup::Anchor mid = setup::anchorOf(565, 400, 150, 100, 1280, 960);
    CHECK(mid.ax == 0.5f && mid.ay == 0.5f);
    setup::placeAt(mid, 150, 100, 1280, 960, x, y);
    CHECK(x == 565.0f && y == 400.0f);
    CHECK(!setup::anchorOf(-1, -1, 10, 10, 1280, 960).valid && !setup::anchorOf(10, 10, 10, 10, 0, 0).valid);
}

// modules.json: groups and first-start defaults; plugin.json "enabled_by_default": "paired".
static void testModulesConfig() {
    std::string text;
    CHECK(readFile(L"packaging\\modules.json", text) || readFile(L"..\\packaging\\modules.json", text));
    ModulesConfig c = parseModulesConfig(text);
    CHECK(c.valid);
    const ModuleGroup* le = c.group("legacy-essentials");
    CHECK(le && le->name == "Legacy Essentials" && le->icon == "icons/legacy-essentials.png");
    CHECK(le && le->members.size() == 4 && le->members[2].host && le->members[2].id == "login-fix" && le->members[0].label == "Autosave");
    CHECK(c.groupOf("controller-hotplug") == le && c.groupOf("game-settings") == le && !c.groupOf("wr-hunter") && !c.groupOf("login-fix"));
    CHECK(c.defaultFor("legacy-randomizer") == 0 && c.defaultFor("wr-hunter") == -1);
    bool prevScripts = false;
    for (const auto& d : c.previousDefaults) prevScripts = prevScripts || (d.first == "scripts" && d.second);
    CHECK(prevScripts);
    // a module in two groups stays in the first; bad ids and empty groups are dropped; newer format refused
    ModulesConfig two = parseModulesConfig(R"({"format":1,"groups":[{"id":"a","name":"A","members":[{"id":"x"}]},
        {"id":"b","name":"B","members":[{"id":"x"},{"id":"Bad Id"}]},{"id":"c","name":"C","icon":"../x.png","members":[{"id":"y"}]}]})");
    CHECK(two.valid && two.groups.size() == 1 && two.groupOf("x") && two.groupOf("x")->id == "a");
    CHECK(!parseModulesConfig(R"({"format":2})").valid && !parseModulesConfig("nope").valid);
    // "paired": off until this game is paired with TM Horizon
    PluginManifest up = parsePluginManifest(R"({"id":"tmx-upload","enabled_by_default":"paired"})", "tmx-upload");
    CHECK(up.valid && !up.enabledByDefault && up.defaultWhenPaired);
    PluginManifest on = parsePluginManifest(R"({"id":"x"})", "x");
    CHECK(on.enabledByDefault && !on.defaultWhenPaired);
}

static void testJsonRoundTrip() {
    Json o;
    std::string err;
    CHECK(JsonParser::parse(R"({"a":"x\ny\t\"z\"","b":[1,2.5,true,null],"c":{}})", o, err));
    std::string out;
    jsonWrite(out, o);
    Json back;
    CHECK(JsonParser::parse(out, back, err));
    CHECK(back.get("a") && back.get("a")->str == "x\ny\t\"z\"");
    CHECK(back.get("b") && back.get("b")->arr.size() == 4 && back.get("b")->arr[1].num == 2.5);
}

static void testIds() {
    CHECK(validId("eswc-autosave") && validId("legacy-randomizer") && validId("a.b_c"));
    CHECK(!validId("") && !validId(".x") && !validId("A") && !validId("a/b") && !validId("a..b") && !validId("a b"));
}

// ---------------------------------------------------------------- Forever polling (fake game memory)
namespace {
struct FakeMem : fpoll::Mem {
    std::map<uint32_t, uint32_t> w;
    std::map<uint32_t, fpoll::Kind> k;
    std::wstring text;
    uint32_t textAddr = 0;
    bool read32(uintptr_t a, uint32_t* o) override {
        auto it = w.find(static_cast<uint32_t>(a));
        if (it == w.end()) return false;
        *o = it->second;
        return true;
    }
    fpoll::Kind kindOf(uintptr_t o) override {
        auto it = k.find(static_cast<uint32_t>(o));
        return it == k.end() ? fpoll::Kind::Unknown : it->second;
    }
    bool readWide(uintptr_t a, uint32_t len, wchar_t* out) override {
        if (a != textAddr || len > text.size()) return false;
        for (uint32_t i = 0; i < len; i++) out[i] = text[i];
        return true;
    }
};
const uint32_t kApp = 0x100000, kCh = 0x200000, kRace = 0x300000, kInfo = 0x400000, kPar = 0x500000;

// A menu: app only. Then a map (challenge with a name), a race, the player info.
void setApp(FakeMem& m, bool challenge, uint32_t race, fpoll::Kind raceKind) {
    m.k[kApp] = fpoll::Kind::App;
    m.w[kApp + 0x198] = challenge ? kCh : 0;
    m.w[kApp + 0x414] = 0;
    m.w[kApp + 0x454] = race;
    if (challenge) {
        m.k[kCh] = fpoll::Kind::Challenge;
        m.w[kCh + 0x108] = 6; // name length
        m.w[kCh + 0x10c] = 0x600000;
        m.w[kCh + 0xb4] = kPar;
        m.w[kCh + 0xf8] = 0;
        m.w[kPar + 0x20] = 41000; m.w[kPar + 0x1c] = 43000; m.w[kPar + 0x18] = 48000; m.w[kPar + 0x14] = 60000; m.w[kPar + 0x28] = 0;
        m.textAddr = 0x600000;
        m.text = L"$o$f00A01 x";
    }
    if (race) {
        m.k[kRace] = raceKind;
        m.w[kRace + 0x98] = kInfo;
        m.k[kInfo] = fpoll::Kind::PlayerInfo;
    }
}
void setInfo(FakeMem& m, uint32_t state, int32_t time, uint32_t best) {
    m.w[kInfo + 0x314] = state;
    m.w[kInfo + 0x2b0] = static_cast<uint32_t>(time);
    m.w[kInfo + 0x2b4] = best;
}
fpoll::Obs poll(FakeMem& m) {
    fpoll::Obs o;
    fpoll::Layout L;
    fpoll::observe(m, L, kApp, &o);
    return o;
}
} // namespace

static void testForeverObserve() {
    FakeMem m;
    // menu: app only
    setApp(m, false, 0, fpoll::Kind::Unknown);
    fpoll::Obs o = poll(m);
    CHECK(o.app && !o.challenge && !o.race && !o.haveInfo);
    CHECK(fpoll::stateOf(o) == HORIZON_STATE_MAIN_MENU);
    // no app yet (startup) or a wrong object at the app global
    fpoll::Obs none;
    fpoll::Layout L;
    FakeMem empty;
    CHECK(!fpoll::observe(empty, L, kApp, &none) && !none.app);
    CHECK(fpoll::stateOf(none) == HORIZON_STATE_LOADING);
    // map set, race not there yet: loading
    setApp(m, true, 0, fpoll::Kind::Unknown);
    o = poll(m);
    CHECK(o.challenge == kCh && o.nameLen == 6 && fpoll::stateOf(o) == HORIZON_STATE_LOADING);
    // solo race: driving, then the end screen
    setApp(m, true, kRace, fpoll::Kind::RaceSolo);
    setInfo(m, 1, 12345, fpoll::kNoTime);
    o = poll(m);
    CHECK(o.haveInfo && o.infoPath == 1 && o.raceState == 1 && o.raceTime == 12345 && o.best == fpoll::kNoTime);
    CHECK(fpoll::stateOf(o) == HORIZON_STATE_SOLO_RACE && fpoll::playModeOf(o) == HORIZON_MODE_SOLO);
    setInfo(m, 2, 45123, 45123);
    CHECK(fpoll::stateOf(poll(m)) == HORIZON_STATE_END_RACE);
    // a race state outside 0..2 is not trusted
    setInfo(m, 7, 0, 0);
    o = poll(m);
    CHECK(!o.haveInfo && fpoll::stateOf(o) == HORIZON_STATE_SOLO_RACE);
    // network race, replay race, editors
    setApp(m, true, kRace, fpoll::Kind::RaceNet);
    setInfo(m, 1, 100, fpoll::kNoTime);
    o = poll(m);
    CHECK(fpoll::stateOf(o) == HORIZON_STATE_NET_RACE && fpoll::playModeOf(o) == HORIZON_MODE_NET);
    setApp(m, true, kRace, fpoll::Kind::RaceOther);
    o = poll(m);
    CHECK(fpoll::stateOf(o) == HORIZON_STATE_REPLAY && !o.haveInfo);
    setApp(m, true, 0, fpoll::Kind::Unknown);
    m.w[kApp + 0x414] = 0x700000;
    m.k[0x700000] = fpoll::Kind::EditorOther;
    CHECK(fpoll::stateOf(poll(m)) == HORIZON_STATE_EDITOR && fpoll::playModeOf(poll(m)) == HORIZON_MODE_EDITOR_TEST);
    m.k[0x700000] = fpoll::Kind::EditorReplay;
    CHECK(fpoll::stateOf(poll(m)) == HORIZON_STATE_REPLAY && fpoll::playModeOf(poll(m)) == HORIZON_MODE_REPLAY);
    m.k[0x700000] = fpoll::Kind::Unknown; // an object that is not a known editor class is ignored
    CHECK(fpoll::stateOf(poll(m)) == HORIZON_STATE_LOADING);
    // TMNF/TMUF keep a CTrackManiaEditorPuzzle in the Editor slot under every race (log 2026-11-13: online showed
    // "Editor"). A network race is the network race, a solo race under the puzzle editor the solo race.
    setApp(m, true, kRace, fpoll::Kind::RaceNet);
    setInfo(m, 1, 100, fpoll::kNoTime);
    m.w[kApp + 0x414] = 0x700000;
    m.k[0x700000] = fpoll::Kind::EditorPuzzle;
    o = poll(m);
    CHECK(o.editor && fpoll::stateOf(o) == HORIZON_STATE_NET_RACE && fpoll::playModeOf(o) == HORIZON_MODE_NET);
    m.k[0x700000] = fpoll::Kind::EditorOther; // any editor object under a network race: still the network race
    CHECK(fpoll::stateOf(poll(m)) == HORIZON_STATE_NET_RACE);
    m.k[kRace] = fpoll::Kind::RaceSolo;
    m.k[0x700000] = fpoll::Kind::EditorPuzzle;
    o = poll(m);
    CHECK(fpoll::stateOf(o) == HORIZON_STATE_SOLO_RACE && fpoll::playModeOf(o) == HORIZON_MODE_SOLO);
    setInfo(m, 2, 45123, 45123);
    CHECK(fpoll::stateOf(poll(m)) == HORIZON_STATE_END_RACE);
    m.k[0x700000] = fpoll::Kind::EditorOther; // the map editor's test drive stays the editor
    o = poll(m);
    CHECK(fpoll::stateOf(o) == HORIZON_STATE_EDITOR && fpoll::playModeOf(o) == HORIZON_MODE_EDITOR_TEST);
    m.w[kApp + 0x454] = 0; // the puzzle editor without a race: the editor
    m.k[0x700000] = fpoll::Kind::EditorPuzzle;
    CHECK(fpoll::stateOf(poll(m)) == HORIZON_STATE_EDITOR);
    // the fallback path: target info missing, player array race+0x28 -> [0] -> +0x1c
    setApp(m, true, kRace, fpoll::Kind::RaceSolo);
    m.w[kRace + 0x98] = 0;
    m.w[kRace + 0x24] = 1;
    m.w[kRace + 0x28] = 0x800000;
    m.w[0x800000] = 0x810000;
    m.w[0x810000 + 0x1c] = kInfo;
    setInfo(m, 0, -2000, fpoll::kNoTime);
    o = poll(m);
    CHECK(o.haveInfo && o.infoPath == 2 && o.raceState == 0 && o.raceTime == -2000);
    // the target points at a wrong object class: fallback as well
    m.w[kRace + 0x98] = 0x900000;
    m.k[0x900000] = fpoll::Kind::App;
    CHECK(poll(m).infoPath == 2);
    // a bad player count blocks the fallback
    m.w[kRace + 0x24] = 0;
    CHECK(!poll(m).haveInfo);
}

static void testForeverRespawns() {
    // a synthetic run: start, respawn counter 0 -> 1 -> 3 (two in one frame) while running, finish with 3
    auto frame = [](uint32_t state, int32_t time, int32_t respawns) {
        fpoll::Obs o;
        o.app = true;
        o.challenge = 0x2000;
        o.nameLen = 6;
        o.race = 0x3000;
        o.raceKind = fpoll::Kind::RaceSolo;
        o.info = 0x1000;
        o.haveInfo = true;
        o.raceState = state;
        o.raceTime = time;
        o.best = fpoll::kNoTime;
        o.respawns = respawns;
        return o;
    };
    fpoll::Tracker t;
    t.step(frame(0, -1500, 0));
    fpoll::Step s = t.step(frame(1, 10, 0));
    CHECK(s.raceStart && s.respawned == 0);
    CHECK(t.step(frame(1, 5000, 0)).respawned == 0);
    s = t.step(frame(1, 7000, 1));
    CHECK(s.respawned == 1 && s.respawns == 1);
    CHECK(t.step(frame(1, 7100, 1)).respawned == 0);
    s = t.step(frame(1, 9000, 3));
    CHECK(s.respawned == 2 && s.respawns == 3);
    s = t.step(frame(2, 30000, 3));
    CHECK(s.finish && s.respawns == 3 && s.respawned == 0);
    // a new run: the counter back to 0 is no respawn; unreadable (-1) never counts
    t.step(frame(0, -1500, 0));
    s = t.step(frame(1, 10, 0));
    CHECK(s.raceStart && s.respawned == 0);
    CHECK(t.step(frame(1, 500, -1)).respawned == 0);
    CHECK(t.step(frame(1, 900, 2)).respawned == 0); // after an unreadable frame: no guess
    CHECK(t.step(frame(1, 1200, 3)).respawned == 1);
}

static void testForeverTracker() {
    using fpoll::Obs;
    auto frame = [](uintptr_t ch, uint32_t nameLen, uintptr_t race, uint32_t state, int32_t time, uint32_t best) {
        Obs o;
        o.app = true;
        o.challenge = ch;
        o.nameLen = nameLen;
        if (race) {
            o.race = race;
            o.raceKind = fpoll::Kind::RaceSolo;
            o.info = 0x1000;
            o.haveInfo = true;
            o.raceState = state;
            o.raceTime = time;
            o.best = best;
        }
        return o;
    };
    fpoll::Tracker t;
    // menu: nothing
    fpoll::Step s = t.step(frame(0, 0, 0, 0, 0, 0));
    CHECK(!s.mapLoaded && !s.mapGone && !s.raceStart && !s.finish);
    // map set with its name: MAP_LOADED once
    s = t.step(frame(0x2000, 6, 0, 0, 0, 0));
    CHECK(s.mapLoaded);
    CHECK(!t.step(frame(0x2000, 6, 0, 0, 0, 0)).mapLoaded);
    // race appears, countdown (0), start (1)
    s = t.step(frame(0x2000, 6, 0x3000, 0, -1500, fpoll::kNoTime));
    CHECK(!s.raceStart && !s.finish);
    s = t.step(frame(0x2000, 6, 0x3000, 1, 10, fpoll::kNoTime));
    CHECK(s.raceStart);
    CHECK(!t.step(frame(0x2000, 6, 0x3000, 1, 5000, fpoll::kNoTime)).raceStart);
    // finish 1 -> 2: first finish is a PB, the time is read once
    s = t.step(frame(0x2000, 6, 0x3000, 2, 45123, 45123));
    CHECK(s.finish && s.finishTime == 45123 && s.pb);
    CHECK(!t.step(frame(0x2000, 6, 0x3000, 2, 45123, 45123)).finish); // stays on the end screen: no second finish
    // restart through the countdown, slower run: finish, not a PB
    s = t.step(frame(0x2000, 6, 0x3000, 0, -1500, 45123));
    CHECK(!s.raceStart);
    s = t.step(frame(0x2000, 6, 0x3000, 1, 5, 45123));
    CHECK(s.raceStart);
    s = t.step(frame(0x2000, 6, 0x3000, 2, 46000, 45123));
    CHECK(s.finish && s.finishTime == 46000 && !s.pb);
    // restart from the end screen with a faster run: PB
    t.step(frame(0x2000, 6, 0x3000, 0, -1500, 45123));
    CHECK(t.step(frame(0x2000, 6, 0x3000, 1, 5, 45123)).raceStart);
    s = t.step(frame(0x2000, 6, 0x3000, 2, 44000, 45123));
    CHECK(s.finish && s.pb);
    // restart while driving, without a countdown frame in between: the time goes back
    t.step(frame(0x2000, 6, 0x3000, 0, -1500, 44000));
    t.step(frame(0x2000, 6, 0x3000, 1, 100, 44000));
    t.step(frame(0x2000, 6, 0x3000, 1, 9000, 44000));
    CHECK(t.step(frame(0x2000, 6, 0x3000, 1, 40, 44000)).raceStart);
    // back to the menu, then another map: map gone, new MAP_LOADED, the session best starts over
    s = t.step(frame(0, 0, 0, 0, 0, 0));
    CHECK(s.mapGone);
    s = t.step(frame(0x2800, 5, 0, 0, 0, 0));
    CHECK(s.mapLoaded);
    t.step(frame(0x2800, 5, 0x3800, 0, -1500, fpoll::kNoTime));
    t.step(frame(0x2800, 5, 0x3800, 1, 5, fpoll::kNoTime));
    s = t.step(frame(0x2800, 5, 0x3800, 2, 60000, 60000));
    CHECK(s.finish && s.pb);
    // a best time the game already had (earlier run) that is not worse: not a PB even as first finish of this map
    t.step(frame(0, 0, 0, 0, 0, 0));
    t.step(frame(0x2900, 5, 0, 0, 0, 0));
    t.step(frame(0x2900, 5, 0x3900, 0, -1500, 40000));
    t.step(frame(0x2900, 5, 0x3900, 1, 5, 40000));
    s = t.step(frame(0x2900, 5, 0x3900, 2, 41000, 40000));
    CHECK(s.finish && !s.pb);
}

static void testForeverTrackerEdges() {
    using fpoll::Obs;
    fpoll::Tracker t;
    auto race = [](uint32_t state, int32_t time, fpoll::Kind kind, uintptr_t info) {
        Obs o;
        o.app = true;
        o.challenge = 0x2000;
        o.nameLen = 4;
        o.race = 0x3000;
        o.raceKind = kind;
        o.info = info;
        o.haveInfo = kind == fpoll::Kind::RaceSolo || kind == fpoll::Kind::RaceNet;
        o.raceState = state;
        o.raceTime = time;
        return o;
    };
    // the host starts on the end screen: a stale finished state is not a finish
    fpoll::Step s = t.step(race(2, 30000, fpoll::Kind::RaceSolo, 0x1000));
    CHECK(s.mapLoaded && !s.finish && !s.raceStart);
    // the host starts mid-run: counts as a start
    fpoll::Tracker u;
    s = u.step(race(1, 8000, fpoll::Kind::RaceSolo, 0x1000));
    CHECK(s.raceStart);
    // replays and video races give no run events
    fpoll::Tracker r;
    r.step(race(0, 0, fpoll::Kind::RaceOther, 0));
    s = r.step(race(1, 5, fpoll::Kind::RaceOther, 0));
    CHECK(!s.raceStart && !s.finish);
    // a new info object (new race) is a new run: no finish from the old state
    fpoll::Tracker n;
    n.step(race(1, 9000, fpoll::Kind::RaceSolo, 0x1000));
    s = n.step(race(2, 100, fpoll::Kind::RaceSolo, 0x1200));
    CHECK(!s.finish);
    // the map name never shows: MAP_LOADED after the wait
    fpoll::Tracker w;
    Obs noName = race(0, 0, fpoll::Kind::Unknown, 0);
    noName.nameLen = 0;
    noName.race = 0;
    bool got = false;
    int at = 0;
    for (int i = 1; i <= 200 && !got; i++) {
        got = w.step(noName).mapLoaded;
        at = i;
    }
    CHECK(got && at == fpoll::Tracker::kMapWaitFrames);
    // pieces
    CHECK(utf8(fpoll::stripCodes(L"$o$f00A01 $$ W$wor$ld", 21)) == "A01 $ Word");
    CHECK(fpoll::stripCodes(L"ab$", 3) == L"ab");
    CHECK(fpoll::mapTime(0) == -1 && fpoll::mapTime(45000) == 45000 && fpoll::mapTime(0xffffffffu) == -1);
    CHECK(fpoll::validTime(1) && !fpoll::validTime(0) && !fpoll::validTime(fpoll::kNoTime));
}

// ABI 1.3: toasts (queue, do not disturb, hold while driving, capture pause) and the bridge's pure parts
static void testToasts() {
    ToastQueue q;
    auto item = [](const char* t, bool important = false) {
        ToastItem i;
        i.title = t;
        i.durationMs = 1000;
        i.important = important;
        return i;
    };
    ToastConditions c;
    for (int i = 0; i < 5; i++) q.push(item("t"));
    q.step(0, c);
    CHECK(q.visible().size() == ToastQueue::kMaxVisible && q.pending().size() == 2);
    q.step(1300, c); // the first three ran out
    CHECK(q.history().size() == 3 && !q.history()[0].missed);
    q.step(0, c);
    CHECK(q.visible().size() == 2 && q.pending().empty());
    // capture: timers paused, nothing moves
    c.hidden = true;
    q.push(item("during capture"));
    q.step(5000, c);
    CHECK(q.visible().size() == 2 && q.pending().size() == 1);
    c.hidden = false;
    // do not disturb: straight into the history as missed; important ones still show
    q.step(1300, c);
    ToastQueue d;
    ToastConditions dnd;
    dnd.dnd = true;
    d.push(item("quiet"));
    d.push(item("loud", true));
    d.step(0, dnd);
    CHECK(d.visible().size() == 1 && d.visible()[0].title == "loud" && d.history().size() == 1 && d.history()[0].missed);
    // hold while driving
    ToastQueue h;
    ToastConditions drive;
    drive.driving = true;
    drive.holdWhileDriving = true;
    h.push(item("later"));
    h.step(100, drive);
    CHECK(h.visible().empty() && h.pending().size() == 1);
    drive.driving = false;
    h.step(100, drive);
    CHECK(h.visible().size() == 1);
    // fade
    ToastItem f = item("f");
    f.shownMs = 0;
    CHECK(ToastQueue::alpha(f) == 0.0f);
    f.shownMs = 500;
    CHECK(ToastQueue::alpha(f) == 1.0f);
    // limits
    ToastQueue big;
    for (int i = 0; i < 40; i++) big.push(item("x"));
    CHECK(big.pending().size() == ToastQueue::kMaxPending && big.history().size() == 16);
    ToastItem longOne = item("y");
    longOne.durationMs = 999999;
    big.push(longOne);
    CHECK(big.pending().back().durationMs == 30000);
}

static void testBridgeLogic() {
    bridge::HttpAnswer a;
    CHECK(bridge::parseAnswer("HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: 4\r\n\r\nabcdEXTRA", &a));
    CHECK(a.status == 200 && a.contentType == "image/jpeg" && a.body == "abcd");
    CHECK(bridge::parseAnswer("HTTP/1.1 429 Too Many\r\nRetry-After: 3\r\n\r\n", &a) && a.status == 429 && a.retryAfterS == 3);
    CHECK(!bridge::parseAnswer("garbage", &a));
    CHECK(!bridge::parseAnswer("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nshort", &a));
    bridge::RateLimit rl(4.0, 8.0);
    int ok = 0;
    for (int i = 0; i < 20; i++) ok += rl.take(1000) ? 1 : 0;
    CHECK(ok == 8);
    CHECK(!rl.take(1100) && rl.take(1300)); // 0.4 then 1.2 tokens
    std::vector<bridge::Event> ev;
    long long last = 0;
    CHECK(bridge::parseEvents(R"({"ok":true,"last":7,"events":[{"id":5,"kind":"upload","level":"ok","title":"Upload done","text":"A01"},
                                  {"id":7,"kind":"mod","level":"info","title":""}]})", &ev, &last));
    CHECK(ev.size() == 1 && ev[0].title == "Upload done" && last == 7);
    CHECK(!bridge::parseEvents("{oops", &ev, &last));
    // play_map: extra fields, kept without a title, other games ignored
    ev.clear();
    CHECK(bridge::parseEvents(R"({"ok":true,"last":9,"events":[{"id":8,"kind":"play_map","level":"info","title":"A01-Race","text":"",
                                  "at":1794000000000,"game":"tmn","path":"Challenges/Downloaded/12345.Challenge.Gbx"},
                                  {"id":9,"kind":"play_map","title":"","game":"tms","path":"x.Challenge.Gbx"}]})", &ev, &last));
    CHECK(ev.size() == 2 && last == 9);
    CHECK(ev[0].game == "tmn" && ev[0].path == "Challenges/Downloaded/12345.Challenge.Gbx" && ev[0].at == 1794000000000ll && ev[0].title == "A01-Race");
    CHECK(bridge::playMapFor(ev[0], "tmn") && !bridge::playMapFor(ev[0], "tms") && !bridge::playMapFor(ev[0], ""));
    CHECK(bridge::playMapFor(ev[1], "tms") && !bridge::playMapFor(ev[1], "tmnf"));
    bridge::Event up;
    up.kind = "upload";
    up.game = "tmn";
    CHECK(!bridge::playMapFor(up, "tmn"));
    CHECK(bridge::playMapGame(HORIZON_GAME_ESWC) && bridge::playMapGame(HORIZON_GAME_SUNRISE) && bridge::playMapGame(HORIZON_GAME_ORIGINAL));
    CHECK(!bridge::playMapGame(HORIZON_GAME_TMNF) && !bridge::playMapGame(HORIZON_GAME_TMUF));
    CHECK(bridge::playMapFresh(0, 5000000) && bridge::playMapFresh(4000000, 4100000) && !bridge::playMapFresh(1000000, 1000000 + 120001));
    CHECK(bridge::eventsPath(false, -1, true) == "/v1/client/events?caps=play_map");
    CHECK(bridge::eventsPath(true, 12, true) == "/v1/client/events?since=12&wait=20&caps=play_map");
    CHECK(bridge::eventsPath(true, 12, false) == "/v1/client/events?since=12&wait=20" && bridge::eventsPath(false, 0, false) == "/v1/client/events");
    CHECK(bridge::eventsPath(true, 12, true, 4242) == "/v1/client/events?since=12&wait=20&caps=play_map&pid=4242");
    CHECK(bridge::eventsPath(false, -1, true, 7) == "/v1/client/events?caps=play_map&pid=7" && bridge::eventsPath(true, 1, false, 7) == "/v1/client/events?since=1&wait=20");
    // map paths: relative to Tracks, '/' or '\', .Challenge.Gbx in any case
    CHECK(bridge::mapRelPath("Challenges/Downloaded/12345.Challenge.Gbx") == "Challenges\\Downloaded\\12345.Challenge.Gbx");
    CHECK(bridge::mapRelPath("Challenges\\Downloaded\\A01 Race (1).challenge.gbx") == "Challenges\\Downloaded\\A01 Race (1).challenge.gbx");
    CHECK(bridge::mapRelPath("x.CHALLENGE.GBX") == "x.CHALLENGE.GBX");
    CHECK(bridge::mapRelPath("Challenges/Downloaded/\xc3\xa9t\xc3\xa9.Challenge.Gbx") != ""); // UTF-8 names
    CHECK(bridge::mapRelPath("") == "" && bridge::mapRelPath(".Challenge.Gbx") == "" && bridge::mapRelPath("a/.Challenge.Gbx") == "");
    CHECK(bridge::mapRelPath("../x.Challenge.Gbx") == "" && bridge::mapRelPath("a/../../x.Challenge.Gbx") == "" && bridge::mapRelPath("a\\..\\x.Challenge.Gbx") == "");
    CHECK(bridge::mapRelPath("./x.Challenge.Gbx") == "" && bridge::mapRelPath("a//x.Challenge.Gbx") == "" && bridge::mapRelPath("a./x.Challenge.Gbx") == "");
    CHECK(bridge::mapRelPath("C:/x.Challenge.Gbx") == "" && bridge::mapRelPath("C:x.Challenge.Gbx") == "" && bridge::mapRelPath("/x.Challenge.Gbx") == "");
    CHECK(bridge::mapRelPath("\\x.Challenge.Gbx") == "" && bridge::mapRelPath("\\\\server\\share\\x.Challenge.Gbx") == "" && bridge::mapRelPath("//server/x.Challenge.Gbx") == "");
    CHECK(bridge::mapRelPath("x.Challenge.Gbx:stream") == "" && bridge::mapRelPath("x.Challenge.Gbx::$DATA") == "");
    CHECK(bridge::mapRelPath("x.Replay.Gbx") == "" && bridge::mapRelPath("x.Challenge.Gbx.exe") == "" && bridge::mapRelPath("x.Challenge.Gbx ") == "");
    CHECK(bridge::mapRelPath("a\x01/x.Challenge.Gbx") == "" && bridge::mapRelPath("a?/x.Challenge.Gbx") == "" && bridge::mapRelPath("a\"b.Challenge.Gbx") == "");
    CHECK(bridge::mapRelPath("CON.Challenge.Gbx") == "" && bridge::mapRelPath("nul/x.Challenge.Gbx") == "" && bridge::mapRelPath("Com1.Challenge.Gbx") == "");
    CHECK(bridge::mapRelPath("Console.Challenge.Gbx") != "" && bridge::mapRelPath("COM10.Challenge.Gbx") != "");
    CHECK(bridge::mapRelPath(std::string(390, 'a') + ".Challenge.Gbx") == "");
    std::string key;
    CHECK(bridge::parsePair(R"({"ok":true,"key":"0123456789abcdef0123"})", &key) == "ok" && key.size() == 20);
    CHECK(bridge::parsePair(R"({"ok":false,"status":"pending"})", &key) == "pending");
    CHECK(bridge::parsePair(R"({"ok":true,"key":"short"})", &key) == "");
    CHECK(bridge::validPath("/v1/tmx/search?game=tmnf&name=a%20b"));
    CHECK(!bridge::validPath("/v1/client/pair") && !bridge::validPath("/v2/x") && !bridge::validPath("/v1/a b") && !bridge::validPath(nullptr));
    CHECK(std::string(bridge::siteCode(HORIZON_GAME_ESWC)) == "tmn" && std::string(bridge::siteCode(HORIZON_GAME_TMUF)) == "tmuf");
    CHECK(bridge::toastKind("error") == HORIZON_TOAST_ERROR && bridge::toastKind("x") == HORIZON_TOAST_INFO);
}

// Statistics lines for TM Horizon (profile.json stats_dir): a whole run as the host dispatches it
static void testStatsLines() {
    Profile p = parseProfile(R"({"format":1,"plugins":[],"stats_dir":"  C:\\Users\\me\\host-stats\\tmnf  "})");
    CHECK(p.valid && p.statsDir == "C:\\Users\\me\\host-stats\\tmnf");
    CHECK(parseProfile(R"({"format":1,"plugins":[]})").statsDir.empty());

    stats::Recorder r;
    HorizonMapInfo mi = {};
    HorizonEvent e = {};
    e.map = &mi;
    e.play_mode = HORIZON_MODE_SOLO;
    e.type = HORIZON_EVENT_MAP_LOADED;
    const std::string uid = "7GK45NEyMOif7S9jicImvQNz7gf";
    std::string l = r.line(e, uid, "A01 \"Race\"", "", "Stadium", 1794326400123LL);
    CHECK(l == "{\"v\":1,\"t\":1794326400123,\"ev\":\"map\",\"uid\":\"7GK45NEyMOif7S9jicImvQNz7gf\",\"name\":\"A01 \\\"Race\\\"\",\"env\":\"Stadium\"}\n");
    e.type = HORIZON_EVENT_RACE_START;
    CHECK(r.line(e, uid, "", "", "", 1) == "{\"v\":1,\"t\":1,\"ev\":\"start\",\"uid\":\"7GK45NEyMOif7S9jicImvQNz7gf\"}\n");
    e.type = HORIZON_EVENT_RESPAWN;
    e.respawns = -1; // unknown: counted here
    r.line(e, uid, "", "", "", 2);
    l = r.line(e, uid, "", "", "", 3);
    CHECK(l.find("\"ev\":\"respawn\"") != std::string::npos && l.find("\"respawns\":2}") != std::string::npos);
    e.type = HORIZON_EVENT_FINISH;
    e.time_ms = 45230;
    e.is_local_player = 1;
    e.is_pb = 1;
    l = r.line(e, uid, "", "", "", 4);
    CHECK(l == "{\"v\":1,\"t\":4,\"ev\":\"finish\",\"uid\":\"7GK45NEyMOif7S9jicImvQNz7gf\",\"time_ms\":45230,\"respawns\":2,\"local\":true,\"pb\":true,\"mode\":\"solo\"}\n");
    // the host's own respawn count wins when it has one; a restart resets it
    e.type = HORIZON_EVENT_RACE_START;
    r.line(e, uid, "", "", "", 5);
    e.type = HORIZON_EVENT_FINISH;
    e.respawns = 0;
    e.is_pb = 0;
    e.play_mode = HORIZON_MODE_NET;
    l = r.line(e, uid, "", "", "", 6);
    CHECK(l.find("\"respawns\":0,") != std::string::npos && l.find("\"pb\":false") != std::string::npos && l.find("\"mode\":\"net\"") != std::string::npos);
    // replays and editor test drives write nothing, nor do other events
    e.play_mode = HORIZON_MODE_REPLAY;
    CHECK(r.line(e, uid, "", "", "", 7).empty());
    e.play_mode = HORIZON_MODE_EDITOR_TEST;
    CHECK(r.line(e, uid, "", "", "", 7).empty());
    e.play_mode = HORIZON_MODE_SOLO;
    e.type = HORIZON_EVENT_CHECKPOINT;
    CHECK(r.line(e, uid, "", "", "", 7).empty());
    e.type = HORIZON_EVENT_FINISH;
    e.time_ms = 0;
    CHECK(r.line(e, uid, "", "", "", 7).empty());
    // no uid known: the line goes out without it (TM Horizon skips it)
    e.type = HORIZON_EVENT_RACE_START;
    CHECK(r.line(e, "", "", "", "", 8).find("uid") == std::string::npos);
    // file per month, appended
    const std::string f = stats::fileName(stats::nowMs());
    CHECK(f.size() == 13 && f[4] == '-' && f.substr(7) == ".jsonl");
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"horizon-stats-test\\nested";
    DeleteFileW((dir + L"\\t.jsonl").c_str());
    CHECK(stats::append(dir, "t.jsonl", "{\"a\":1}\n") && stats::append(dir, "t.jsonl", "{\"b\":2}\n"));
    std::string back;
    CHECK(readFile(dir + L"\\t.jsonl", back) && back == "{\"a\":1}\n{\"b\":2}\n");
    DeleteFileW((dir + L"\\t.jsonl").c_str());
    CHECK(!stats::append(L"", "t.jsonl", "x"));
}

// Keep bindings (Sunrise, Original): the exes' bytes at the call, the redirected call, refusal of anything else.
static void testKeepBindings() {
    using namespace horizon::keepbind;
    // what both exes hold (checked with pefile): 8b442410 8b4068 50 8bce e8 e6090000
    const uint8_t exe[15] = {0x8b, 0x44, 0x24, 0x10, 0x8b, 0x40, 0x68, 0x50, 0x8b, 0xce, 0xe8, 0xe6, 0x09, 0x00, 0x00};
    CHECK(check(sunrise(), exe) == State::Original && check(original(), exe) == State::Original);
    uint8_t c[5];
    callBytes(sunrise().call, sunrise().defaultsFn, c);
    CHECK(c[0] == 0xe8 && c[1] == 0x16 && c[2] == 0x0a && c[3] == 0 && c[4] == 0); // 0x821D50 - 0x82133A
    callBytes(original().call, original().defaultsFn, c);
    CHECK(c[1] == 0x16 && c[2] == 0x0a); // 0x820230 - 0x81F81A
    uint8_t kept[15];
    memcpy(kept, exe, 10);
    memcpy(kept + 10, c, 5);
    CHECK(check(sunrise(), kept) == State::Kept && check(original(), kept) == State::Kept);
    uint8_t other[15];
    memcpy(other, exe, 15);
    other[11] = 0x12; // a call elsewhere
    CHECK(check(sunrise(), other) == State::Other);
    memcpy(other, exe, 15);
    other[3] = 0x14; // other code before the call
    CHECK(check(sunrise(), other) == State::Other);
    memcpy(other, exe, 15);
    other[10] = 0x90; // no call
    CHECK(check(original(), other) == State::Other);
    CHECK(sunrise().call == 0x00821335 && original().call == 0x0081f815 && sunrise().appProfiles == 0x178);
}

// Login fix on Sunrise: only the two master names (any case, whole name) go to the master's IP address.
static void testSunriseMasterNames() {
    CHECK(std::string(kSunriseMasterIp) == "91.121.54.245");
    const char* g = sunriseMasterName("game.trackmaniasunrise.com");
    CHECK(g && std::string(g) == "game.trackmaniasunrise.com");
    const char* w = sunriseMasterName("WWW.TrackManiaSunrise.COM");
    CHECK(w && std::string(w) == "www.trackmaniasunrise.com");
    CHECK(sunriseMasterName("Game.TrackmaniaSunrise.com") == g);
    CHECK(!sunriseMasterName(nullptr) && !sunriseMasterName(""));
    CHECK(!sunriseMasterName("trackmaniasunrise.com") && !sunriseMasterName("game.trackmanianations.com"));
    CHECK(!sunriseMasterName("game.trackmaniasunrise.com.") && !sunriseMasterName("game.trackmaniasunrise.co"));
    CHECK(!sunriseMasterName("xgame.trackmaniasunrise.com") && !sunriseMasterName("game.trackmaniasunrise.com:443"));
    CHECK(!sunriseMasterName("91.121.54.245") && !sunriseMasterName("player.trackmania.com"));
}

// Exe identification: only the pinned builds run; TM Original only as the Online Patch v2 exe.
static void testExeIdentification() {
    const std::string tmo = "75e129d769f4595ddde54a8ef484162915bc2bf998c1a2139cc963294fe8175e";
    ExeMatch m = matchExe(tmo, 0x5d337477, 7883264, "TMORIGINAL.EXE");
    CHECK(m.exe && m.exe->game == HORIZON_GAME_ORIGINAL && m.why.empty());
    CHECK(std::string(bridge::siteCode(m.exe->game)) == "tmo");
    m = matchExe(tmo, 0x5d337477, 7883265, "TMORIGINAL.EXE"); // same hash, other size: refused
    CHECK(!m.exe && m.why.find("file size") != std::string::npos);
    m = matchExe(tmo, 0x5d337478, 7883264, "TMORIGINAL.EXE");
    CHECK(!m.exe && m.why.find("timestamp") != std::string::npos);
    // another TM Original exe (retail, patch v1, a re-patched copy): named as TM Original, refused
    m = matchExe(std::string(64, 'a'), 0x5d337477, 7883264, "TMORIGINAL.EXE");
    CHECK(!m.exe && m.why.find("TrackMania Original, but not the supported exe") == 0);
    m = matchExe(std::string(64, 'a'), 0x12345678, 1, "tmoriginal.exe");
    CHECK(!m.exe && m.why.find("TrackMania Original") == 0);
    m = matchExe(std::string(64, 'a'), 0x12345678, 1, "Other.exe");
    CHECK(!m.exe && m.why.find("unknown exe") == 0);
    // with the large address flag (one bit in the header): the same game, the untouched exe's hash for the plugins
    bool large = false;
    CHECK(untouchedExeHash("cf494e57bf5c3db43075e0edb4322c12c86e78a0a5c1e2d5cb1213d5ec3ac068", &large) == tmo && large);
    CHECK(untouchedExeHash(tmo, &large) == tmo && !large);
    CHECK(untouchedExeHash(std::string(64, 'a'), &large) == std::string(64, 'a') && !large);
    // the other games still match, with and without a size check
    m = matchExe("983bd12724739dcb0f876aeb3a4259154b068940f5167f57ede750ca452d8068", 0x5ce7272f, 0, "TmNationsESWC.exe");
    CHECK(m.exe && m.exe->game == HORIZON_GAME_ESWC);
    m = matchExe("e59dfc7eaa5314e85b2b0df6f40ef7ba01a23bd5a9525f84407f5dff301df4fe", 0x5cc8f0cf, 7904768, "TmSunrise.exe");
    CHECK(m.exe && m.exe->game == HORIZON_GAME_SUNRISE);
    m = matchExe("8c5325d04a10d5e6921afb9931770279cca8cdfc7f66425b6365d0a870f5694a", 0x4d431494, 10685290, "TmForever.exe");
    CHECK(m.exe && m.exe->game == HORIZON_GAME_TMNF);
    size_t n = 0;
    const KnownExe* k = knownExes(&n);
    int originals = 0;
    for (size_t i = 0; i < n; i++)
        if (k[i].game == HORIZON_GAME_ORIGINAL) originals++;
    CHECK(originals == 1 && gameBitFromName("original") == HORIZON_GAME_ORIGINAL && std::string(gameKey(HORIZON_GAME_ORIGINAL)) == "original");
}

// play_map_file: the copied map is found among the infos the rescan added by its gold time, never by counting.
// TM Sunrise (owner's log): "challenge infos 207 -> 208, 2 new", the old code refused with "expected 1, got 2".
// The menu's hold-back against a fake buffered keyboard/mouse: no key stays down in the game.
static bool g_physRight = false, g_physLeftButton = false;
static bool fakePhys(int kind, DWORD ofs) {
    if (kind == InputGate::kKeyboard) return ofs == 0xCD && g_physRight; // DIK_RIGHT
    return ofs == InputGate::kMouseButton0 && g_physLeftButton;
}
static GateEvent g_buf[8];
static DWORD gateRead(InputGate& g, int kind, bool blocked, std::initializer_list<std::pair<DWORD, DWORD>> evs) {
    DWORD n = 0;
    for (const auto& e : evs) {
        g_buf[n] = GateEvent{e.first, e.second, 0, n + 1, 0};
        n++;
    }
    g.filter(kind, blocked, g_buf, sizeof(GateEvent), &n, 8, &fakePhys);
    return n;
}
// The left button alone stays away from the game, a click is never split.
static void testClickGate() {
    ClickGate g;
    auto read = [&](std::initializer_list<std::pair<DWORD, DWORD>> evs) {
        GateEvent e[8] = {};
        DWORD n = 0;
        for (const auto& v : evs) { e[n].dwOfs = v.first; e[n].dwData = v.second; n++; }
        g.filter(e, sizeof(GateEvent), &n);
        std::string t;
        for (DWORD i = 0; i < n; i++) t += std::to_string(e[i].dwOfs) + (e[i].dwData & 0x80 ? "+" : "-");
        return t;
    };
    auto state = [&](BYTE b0, BYTE b1) {
        BYTE s[16] = {};
        s[0] = 5; s[8] = 120; s[12] = b0; s[13] = b1;
        g.filterState(s, sizeof(s));
        return s[0] == 5 && s[8] == 120 && s[13] == b1 ? int(s[12]) : -1;
    };
    CHECK(read({{12, 0x80}, {12, 0}}) == "12+12-" && state(0x80, 0) == 0x80);
    g.set(true);
    CHECK(read({{0, 5}, {12, 0x80}, {8, 120}, {13, 0x80}, {12, 0}}) == "0-8-13+");
    CHECK(state(0x80, 0x80) == 0);
    CHECK(read({{12, 0x80}}).empty());
    g.set(false); // given back while the button is down: the rest of this click stays away too
    CHECK(state(0x80, 0) == 0 && state(0, 0) == 0 && state(0x80, 0) == 0x80);
    CHECK(read({{12, 0}, {12, 0x80}}) == "12+");
    g.set(true); // the game holds the button: it hears the release
    CHECK(read({{12, 0}}) == "12-");
}

// A plugin's Ctrl shortcut stays away from the game, the key alone does not.
static void testCtrlGate() {
    CtrlGate g;
    const DWORD kX = 0x2D, kC = 0x2E;
    g.set(int(kX), true);
    auto read = [&](std::initializer_list<std::pair<DWORD, DWORD>> evs, bool ctrl) {
        GateEvent e[8] = {};
        DWORD n = 0;
        for (const auto& v : evs) { e[n].dwOfs = v.first; e[n].dwData = v.second; n++; }
        g.filter(e, sizeof(GateEvent), &n, ctrl);
        std::string t;
        for (DWORD i = 0; i < n; i++) t += std::to_string(e[i].dwOfs) + (e[i].dwData & 0x80 ? "+" : "-");
        return t;
    };
    auto state = [&](bool x, bool c, bool ctrl) {
        BYTE s[256] = {};
        s[kX] = x ? 0x80 : 0;
        s[kC] = c ? 0x80 : 0;
        g.filterState(s, sizeof(s), ctrl);
        return std::string(s[kX] ? "x" : "") + (s[kC] ? "c" : "");
    };
    CHECK(read({{kX, 0x80}, {kX, 0}}, false) == "45+45-");
    CHECK(read({{kX, 0x80}, {kC, 0x80}}, true) == "46+");
    CHECK(read({{kX, 0}, {kC, 0}}, false) == "46-"); // Ctrl was let go first: the release stays away with its press
    CHECK(state(true, true, false) == "xc" && state(true, false, true) == "x"); // held before Ctrl: still held
    CHECK(state(false, false, true).empty() && state(true, true, true) == "c");
    CHECK(state(true, false, false).empty() && state(false, false, false).empty() && state(true, false, false) == "x");
    g.clear();
    CHECK(read({{kX, 0x80}}, true) == "45+");
}

static void testInputGate() {
    const int K = InputGate::kKeyboard, M = InputGate::kMouse;
    const DWORD kRight = 0xCD, kUp = 0xC8, kButton0 = InputGate::kMouseButton0;
    {
        // press -> menu opens -> release while blocked -> the release reaches the game, a new press does not
        InputGate g;
        g_physRight = true;
        CHECK(gateRead(g, K, false, {{kRight, 0x80}}) == 1 && g.held(K, kRight));
        g_physRight = false;
        CHECK(gateRead(g, K, true, {{kRight, 0x00}, {kUp, 0x80}}) == 1 && g_buf[0].dwOfs == kRight && g_buf[0].dwData == 0);
        CHECK(!g.held(K, kRight));
        CHECK(gateRead(g, K, true, {{kUp, 0x00}}) == 0); // release of a key the game never saw: dropped
        CHECK(gateRead(g, K, false, {}) == 0);            // menu closed: nothing to add
    }
    {
        // press -> menu opens -> the release never comes through -> menu closes: a release is added
        InputGate g;
        g_physRight = true;
        gateRead(g, K, false, {{kRight, 0x80}});
        g_physRight = false;
        gateRead(g, K, true, {});
        CHECK(gateRead(g, K, false, {{kUp, 0x80}}) == 2 && g_buf[0].dwOfs == kUp && g_buf[1].dwOfs == kRight && g_buf[1].dwData == 0);
        CHECK(!g.held(K, kRight) && g.held(K, kUp));
    }
    {
        // a key still held through the menu stays down (no release made up)
        InputGate g;
        g_physRight = true;
        gateRead(g, K, false, {{kRight, 0x80}});
        gateRead(g, K, true, {});
        CHECK(gateRead(g, K, false, {}) == 0 && g.held(K, kRight));
        g_physRight = false;
    }
    {
        // a full buffer: the added release waits for the next read
        InputGate g;
        g_physRight = true;
        gateRead(g, K, false, {{kRight, 0x80}});
        g_physRight = false;
        gateRead(g, K, true, {});
        DWORD n = 8;
        for (DWORD i = 0; i < 8; i++) g_buf[i] = GateEvent{kUp, (i % 2) ? 0u : 0x80u, 0, i + 1, 0};
        g.filter(K, false, g_buf, sizeof(GateEvent), &n, 8, &fakePhys);
        CHECK(n == 8 && g.held(K, kRight));
        CHECK(gateRead(g, K, false, {}) == 1 && g_buf[0].dwOfs == kRight && !g.held(K, kRight));
    }
    {
        // mouse: button 0 down -> menu -> its release passes, axes are dropped while blocked
        InputGate g;
        g_physLeftButton = true;
        gateRead(g, M, false, {{kButton0, 0x80}});
        g_physLeftButton = false;
        CHECK(gateRead(g, M, true, {{0 /* X axis */, 5}, {kButton0, 0x00}}) == 1 && g_buf[0].dwOfs == kButton0 && !g.held(M, kButton0));
    }
    // Typing in the menu (owner 2026-11-13: Enter/Backspace respawned the car): DirectInput, buffered and full state
    const DWORD kReturn = 0x1C, kBack = 0x0E; // DIK_RETURN, DIK_BACK
    {
        InputGate g;
        // menu open: Enter and Backspace, down and up, reach the game not at all
        CHECK(gateRead(g, K, true, {{kReturn, 0x80}, {kBack, 0x80}, {kReturn, 0x00}, {kBack, 0x00}}) == 0);
        CHECK(!g.held(K, kReturn) && !g.held(K, kBack));
        // menu closed: the game sees its keys
        CHECK(gateRead(g, K, false, {{kReturn, 0x80}}) == 1 && g_buf[0].dwOfs == kReturn && g.held(K, kReturn));
        CHECK(gateRead(g, K, false, {{kReturn, 0x00}}) == 1 && !g.held(K, kReturn));
        // pressed while the menu is open, released after it closed: the release passes (nothing to stick)
        CHECK(gateRead(g, K, true, {{kBack, 0x80}}) == 0);
        CHECK(gateRead(g, K, false, {{kBack, 0x00}}) == 1 && g_buf[0].dwOfs == kBack && g_buf[0].dwData == 0);
    }
    {
        InputGate g;
        BYTE st[256] = {};
        st[kReturn] = 0x80;
        st[kBack] = 0x80;
        g.filterState(K, true, st, sizeof(st)); // menu open: all keys up for the game
        CHECK(st[kReturn] == 0 && st[kBack] == 0 && !g.held(K, kReturn));
        st[kReturn] = 0x80;
        g.filterState(K, false, st, sizeof(st)); // menu closed: the device state as it is
        CHECK(st[kReturn] == 0x80 && g.held(K, kReturn));
        g.filterState(K, true, st, sizeof(st)); // menu opens with Enter held: the game sees it released
        CHECK(st[kReturn] == 0 && !g.held(K, kReturn));
    }
}

// Competition Patch loaded after the host started: found within a second, then for good (dinput.cpp handsOff).
static bool g_cpLoaded = false;
static int g_cpProbes = 0;
static bool fakeCpProbe() {
    g_cpProbes++;
    return g_cpLoaded;
}
static void testCpWatch() {
    CpWatch w;
    const DWORD t0 = 0xFFFFFE00u; // across the GetTickCount wrap
    CHECK(!w.present(t0, &fakeCpProbe) && g_cpProbes == 1 && !w.seen() && !w.takeFirst());
    g_cpLoaded = true; // CP appears after install
    CHECK(!w.present(t0 + 500, &fakeCpProbe) && g_cpProbes == 1); // not asked again within the second
    CHECK(w.present(t0 + 1000, &fakeCpProbe) && g_cpProbes == 2 && w.seen());
    CHECK(w.takeFirst() && !w.takeFirst()); // logged and unhooked once
    g_cpLoaded = false;
    CHECK(w.present(t0 + 5000, &fakeCpProbe) && g_cpProbes == 2); // for good, no more lookups
    CpWatch m;
    m.markPresent(); // found by the module scan at device creation
    CHECK(m.present(0, nullptr) && m.takeFirst());
}

// The window's key messages while Horizon has the keyboard (overlay.cpp wndProc).
// The pointer gate goes into user32's slot only when SetCursorPos is "jmp [slot]" to a two-dword system call stub.
static void testCursorSlotCheck() {
    const uint8_t jmp[6] = {0xFF, 0x25, 0x78, 0x56, 0x34, 0x12};
    CHECK(cursorJumpSlot(jmp, 6) == 0x12345678u);
    const uint8_t prologue[6] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC, 0x51}; // a real function, not a jump
    CHECK(cursorJumpSlot(prologue, 6) == 0 && cursorJumpSlot(jmp, 5) == 0);
    const uint8_t wow64[15] = {0xB8, 0x2A, 0x10, 0x00, 0x00, 0xBA, 0x00, 0x90, 0x2B, 0x77, 0xFF, 0xD2, 0xC2, 0x08, 0x00};
    const uint8_t win8[15] = {0xB8, 0x2A, 0x10, 0x00, 0x00, 0x64, 0xFF, 0x15, 0xC0, 0x00, 0x00, 0x00, 0xC2, 0x08, 0x00};
    const uint8_t native[13] = {0xB8, 0x2A, 0x10, 0x00, 0x00, 0xE8, 0x03, 0x00, 0x00, 0x00, 0xC2, 0x08, 0x00};
    CHECK(cursorStubTwoArgs(wow64, sizeof(wow64)) && cursorStubTwoArgs(win8, sizeof(win8)) && cursorStubTwoArgs(native, sizeof(native)));
    uint8_t three[15];
    memcpy(three, wow64, sizeof(three));
    three[13] = 0x0C; // ret 0Ch: three arguments
    uint8_t hooked[15];
    memcpy(hooked, wow64, sizeof(hooked));
    hooked[0] = 0xE9; // another mod's jump
    CHECK(!cursorStubTwoArgs(three, sizeof(three)) && !cursorStubTwoArgs(hooked, sizeof(hooked)) && !cursorStubTwoArgs(wow64, 12));
    // this PC: user32!SetCursorPos jumps through user32's slot to win32u's stub (read only; Windows 10/11)
    HMODULE user32 = LoadLibraryW(L"user32.dll"), win32u = GetModuleHandleW(L"win32u.dll");
    const uint8_t* entry = user32 ? reinterpret_cast<const uint8_t*>(GetProcAddress(user32, "SetCursorPos")) : nullptr;
    const uint8_t* nt = win32u ? reinterpret_cast<const uint8_t*>(GetProcAddress(win32u, "NtUserSetCursorPos")) : nullptr;
    if (entry && nt) {
        const uintptr_t slot = cursorJumpSlot(entry, 6);
        CHECK(slot != 0 && *reinterpret_cast<void* const*>(slot) == nt && cursorStubTwoArgs(nt, 32));
    } else {
        printf("  skip: no win32u!NtUserSetCursorPos on this Windows\n");
    }
}

static void testKeyMsgGate() {
    KeyMsgGate g;
    // menu open: Enter and Backspace (down, character, up) reach the game not at all
    CHECK(!g.pass(WM_KEYDOWN, VK_RETURN, true) && !g.pass(WM_CHAR, '\r', true) && !g.pass(WM_KEYUP, VK_RETURN, true));
    CHECK(!g.pass(WM_KEYDOWN, VK_BACK, true) && !g.pass(WM_CHAR, '\b', true) && !g.pass(WM_KEYUP, VK_BACK, true));
    CHECK(!g.pass(WM_SYSKEYDOWN, VK_RETURN, true) && !g.pass(WM_SYSCHAR, 'a', true) && !g.pass(WM_DEADCHAR, '^', true));
    // menu closed: the game sees its keys
    CHECK(g.pass(WM_KEYDOWN, VK_RETURN, false) && g.pass(WM_CHAR, '\r', false) && g.pass(WM_KEYUP, VK_RETURN, false));
    // a key the game holds when the menu opens: repeats are dropped, its release passes while the menu is open
    CHECK(g.pass(WM_KEYDOWN, VK_LEFT, false) && g.held(VK_LEFT));
    CHECK(!g.pass(WM_KEYDOWN, VK_LEFT, true));
    CHECK(g.pass(WM_KEYUP, VK_LEFT, true) && !g.held(VK_LEFT));
    CHECK(!g.pass(WM_KEYUP, VK_LEFT, true)); // a second release: the game no longer holds it
    // pressed while the menu is open, released after it closed: forwarded
    CHECK(!g.pass(WM_KEYDOWN, VK_BACK, true) && g.pass(WM_KEYUP, VK_BACK, false));
    // other messages are never held back
    CHECK(g.pass(WM_MOUSEMOVE, 0, true) && g.pass(WM_ACTIVATE, 0, true));
}

// ---- race against a replay on ESWC / Sunrise / Original (gamectl_replay.h)
// The real bytes at the addresses of the table (dumped from the three exes, link base 0x400000).
static std::vector<uint8_t> hexBytes(const char* h) {
    std::vector<uint8_t> v;
    for (const char* p = h; *p;) {
        if (*p == ' ') {
            p++;
            continue;
        }
        v.push_back(static_cast<uint8_t>(strtoul(std::string(p, 2).c_str(), nullptr, 16)));
        p += 2;
    }
    return v;
}

static void testReplaySignatures() {
    struct Dump {
        gamectl::Game game;
        const char *onPlay, *onOk, *rescan, *idFn;
    };
    const Dump dumps[] = {
        {gamectl::Game::Eswc, "c7 81 e0 02 00 00 18 00 00 00 c3",
         "83 ec 0c 53 55 33 db 56 8b f1 89 9e ec 02 00 00 8b 2d 44 f5 ca 00 3b eb 89 6c 24 14 89 5c 24 0c 0f 86 cd 00 00 00 57 a1 48 f5 ca 00",
         "8b 81 f0 01 00 00 85 c0 74 10 8b 89 f4 01 00 00 51 50 e8 b9 67 09 00 83 c4 08 c3", "8b 44 24 08 85 c0 53 8b 5c 24 08 ba 55 6e 61 73"},
        {gamectl::Game::Original, "c7 81 54 02 00 00 12 00 00 00 c3",
         "83 ec 0c 53 55 33 db 56 8b f1 89 9e 60 02 00 00 8b 2d 6c 86 bc 00 3b eb 89 6c 24 14 89 5c 24 0c 0f 86 cd 00 00 00 57 a1 70 86 bc 00",
         "8b 81 b8 01 00 00 85 c0 74 10 8b 89 bc 01 00 00 51 50 e8 69 a0 07 00 83 c4 08 c3", "8b 44 24 08 85 c0 53 8b 5c 24 08 74 36 80 38 00"},
        {gamectl::Game::Sunrise, "c7 81 54 02 00 00 12 00 00 00 c3",
         "83 ec 0c 53 55 33 db 56 8b f1 89 9e 60 02 00 00 8b 2d 38 d4 bc 00 3b eb 89 6c 24 14 89 5c 24 0c 0f 86 cd 00 00 00 57 a1 3c d4 bc 00",
         "8b 81 b8 01 00 00 85 c0 74 10 8b 89 bc 01 00 00 51 50 e8 49 a1 07 00 83 c4 08 c3", "6a ff 68 ef f9 9d 00 64 a1 00 00 00 00 50 64 89"},
    };
    for (const Dump& d : dumps) {
        const gamectl::ReplaySpec* r = gamectl::findReplaySpec(d.game);
        CHECK(r != nullptr);
        if (!r) continue;
        const auto onPlay = hexBytes(d.onPlay), onOk = hexBytes(d.onOk), rescan = hexBytes(d.rescan), idFn = hexBytes(d.idFn);
        const gamectl::Sig sp = gamectl::sigOnPlay(*r), so = gamectl::sigOnOk(*r, 0), sr = gamectl::sigRescan(*r, 0), si = gamectl::sigIdFn(*r);
        CHECK(sp.len == onPlay.size() && gamectl::sigMatches(sp, onPlay.data(), onPlay.size()));
        CHECK(so.len == onOk.size() && gamectl::sigMatches(so, onOk.data(), onOk.size()));
        CHECK(sr.len == rescan.size() && gamectl::sigMatches(sr, rescan.data(), rescan.size()));
        CHECK(si.len <= idFn.size() && gamectl::sigMatches(si, idFn.data(), idFn.size()));
        // one changed byte (another exe version) fails each signature
        auto bad = onPlay;
        bad[6] ^= 1;
        CHECK(!gamectl::sigMatches(sp, bad.data(), bad.size()));
        auto bad2 = onOk;
        bad2[20] ^= 1; // inside the address of s_ReplayRecordInfos
        CHECK(!gamectl::sigMatches(so, bad2.data(), bad2.size()));
        auto bad3 = rescan;
        bad3[19] ^= 1; // the call target
        CHECK(!gamectl::sigMatches(sr, bad3.data(), bad3.size()));
        // a relocated image: the absolute addresses move, the relative call does not
        const uint32_t delta = 0x01230000;
        auto moved = onOk;
        const uint32_t cnt = static_cast<uint32_t>(r->infos + delta), items = static_cast<uint32_t>(r->infos + 4 + delta);
        memcpy(&moved[18], &cnt, 4);
        memcpy(&moved[40], &items, 4);
        CHECK(gamectl::sigMatches(gamectl::sigOnOk(*r, delta), moved.data(), moved.size()));
        CHECK(!gamectl::sigMatches(gamectl::sigOnOk(*r, 0), moved.data(), moved.size()));
        CHECK(gamectl::sigMatches(gamectl::sigRescan(*r, delta), rescan.data(), rescan.size()));
    }
    // the play fiber's ChallengeType 7 branch (cmp [app+type], 7; jne; mov eax, [app+challenge]), dumped from the exes
    struct TypeDump {
        gamectl::Game game;
        const char* bytes;
    };
    const TypeDump types[] = {
        {gamectl::Game::Eswc, "83 be e8 02 00 00 07 0f 85 73 19 00 00 8b 86 1c 01 00 00"},
        {gamectl::Game::Original, "83 be a0 02 00 00 07 0f 85 08 19 00 00 8b 86 0c 01 00 00"},
        {gamectl::Game::Sunrise, "83 be a0 02 00 00 07 0f 85 08 19 00 00 8b 86 0c 01 00 00"},
    };
    for (const TypeDump& t : types) {
        const gamectl::ReplaySpec* r = gamectl::findReplaySpec(t.game);
        CHECK(r != nullptr);
        if (!r) continue;
        const auto b = hexBytes(t.bytes);
        const gamectl::Sig s = gamectl::sigTypeCheck(*r);
        CHECK(s.len == b.size() && gamectl::sigMatches(s, b.data(), b.size()));
        auto other = b;
        other[6] = 3; // a branch on another type
        CHECK(!gamectl::sigMatches(s, other.data(), other.size()));
        auto jump = b;
        jump[9] ^= 0x40; // the jump distance is free (another build of the same code)
        CHECK(gamectl::sigMatches(s, jump.data(), jump.size()));
    }
    CHECK(gamectl::kReplayChallengeType == 7);
    CHECK(gamectl::findReplaySpec(gamectl::Game::Eswc)->raceGhosts == 0x6f0 && gamectl::findReplaySpec(gamectl::Game::Original)->raceGhosts == 0x420 &&
          gamectl::findReplaySpec(gamectl::Game::Sunrise)->raceGhosts == 0x474);
    // TMNF/TMUF have no entry (the host hands the file to the game there), and the three differ where they must
    CHECK(gamectl::findReplaySpec(gamectl::Game::Tmnf) == nullptr && gamectl::findReplaySpec(gamectl::Game::Tmuf) == nullptr);
    CHECK(gamectl::findReplaySpec(gamectl::Game::Eswc)->playValue == 0x18 && gamectl::findReplaySpec(gamectl::Game::Sunrise)->playValue == 0x12);
    CHECK(gamectl::findReplaySpec(gamectl::Game::Eswc)->menusDialogResult == 0x2e0 &&
          gamectl::findReplaySpec(gamectl::Game::Original)->menusDialogResult == 0x254);
    // GBX heads of real replays: race replay class 0x2403F000 (Sunrise campaign), 0x2407E000 (ESWC, stunts); a map is not one
    const auto race = hexBytes("47 42 58 06 00 42 55 43 52 00 f0 03 24");
    const auto stunt = hexBytes("47 42 58 06 00 42 55 43 52 00 e0 07 24");
    const auto map = hexBytes("47 42 58 06 00 42 55 43 52 00 30 00 24");
    CHECK(gamectl::isReplayGbxHead(race.data(), race.size()) && gamectl::isReplayGbxHead(stunt.data(), stunt.size()));
    CHECK(!gamectl::isReplayGbxHead(map.data(), map.size()) && !gamectl::isReplayGbxHead(race.data(), 12));
}

// ---- a replay's ghost into the running solo race, TMNF/TMUF (gamectl_ghost.h)
// Fake code memory built from the tables themselves: every signature ("??" as 0) and every wiring entry written in.
// ghostCodeOk must accept it at any image base, and reject one wrong byte, one wrong call target or global. The tables
// against the real exes: tm-re\scripts\ghostsig.py ("ALL OK" for TMNF and TMUF).
struct FakeCode {
    std::map<uintptr_t, uint8_t> mem;
    void put(uintptr_t a, uint8_t b) { mem[a] = b; }
    void put32(uintptr_t a, uint32_t v) {
        for (int i = 0; i < 4; i++) put(a + i, static_cast<uint8_t>(v >> (8 * i)));
    }
};
static bool fakeRead(uintptr_t addr, uint8_t* out, size_t n, void* ctx) {
    auto* f = static_cast<FakeCode*>(ctx);
    for (size_t i = 0; i < n; i++) {
        auto it = f->mem.find(addr + i);
        if (it == f->mem.end()) return false;
        out[i] = it->second;
    }
    return true;
}
static FakeCode fakeGhostCode(const gamectl::GhostSpec& s, uintptr_t delta) {
    FakeCode f;
    size_t n = 0;
    const gamectl::GhostSig* sigs = gamectl::ghostSigs(&n);
    for (size_t k = 0; k < n; k++) {
        uintptr_t a = s.fn[sigs[k].fn] + delta + sigs[k].offset;
        for (const char* p = sigs[k].hex; *p;) {
            if (*p == ' ') {
                p++;
                continue;
            }
            f.put(a++, p[0] == '?' ? 0 : static_cast<uint8_t>(strtoul(std::string(p, 2).c_str(), nullptr, 16)));
            p += 2;
        }
    }
    const gamectl::GhostWire* w = gamectl::ghostWiring(&n);
    for (size_t k = 0; k < n; k++) {
        const uintptr_t at = s.fn[w[k].fn] + delta + w[k].offset;
        if (w[k].isCall) {
            f.put(at, 0xe8);
            f.put32(at + 1, static_cast<uint32_t>(s.fn[w[k].target] + delta - (at + 5)));
        } else {
            f.put32(at, static_cast<uint32_t>(s.global[w[k].target] + delta));
        }
    }
    return f;
}

static void testGhostTables() {
    using namespace gamectl;
    // only TMNF and TMUF (another exe gets nothing)
    CHECK(findGhostSpec(Game::Tmnf) && findGhostSpec(Game::Tmuf));
    CHECK(!findGhostSpec(Game::Eswc) && !findGhostSpec(Game::Sunrise) && !findGhostSpec(Game::Original) && !findGhostSpec(Game::Unknown));
    CHECK(findGhostSpec(Game::Tmnf)->fn[kResetGhost] == 0x004fc4e0 && findGhostSpec(Game::Tmuf)->fn[kResetGhost] == 0x004fc160);
    CHECK(findGhostSpec(Game::Tmnf)->global[kCrypted] == 0x00ce8e98 && findGhostSpec(Game::Tmuf)->global[kCrypted] == 0x00ceae98);
    // signature strings
    CHECK(hexSigLen("83 41 04 01") == 4 && hexSigLen("6a ?? 68") == 3 && hexSigLen("6a 0") == 0 && hexSigLen("zz") == 0);
    const uint8_t b[] = {0x6a, 0x12, 0x68};
    CHECK(hexSigMatches("6a ?? 68", b, 3) && !hexSigMatches("6a ?? 69", b, 3) && !hexSigMatches("6a ?? 68 00", b, 3));
    size_t n = 0;
    const GhostSig* sigs = ghostSigs(&n);
    bool allParse = n > 0;
    for (size_t k = 0; k < n; k++) allParse = allParse && hexSigLen(sigs[k].hex) > 0 && hexSigLen(sigs[k].hex) <= 256;
    CHECK(allParse);
    // the fake code passes at the link base and relocated, for both exes
    for (Game g : {Game::Tmnf, Game::Tmuf}) {
        const GhostSpec& s = *findGhostSpec(g);
        for (uintptr_t delta : {uintptr_t(0), uintptr_t(0x00350000)}) {
            FakeCode f = fakeGhostCode(s, delta);
            char why[96] = {};
            CHECK(ghostCodeOk(s, delta, &fakeRead, &f, why, sizeof(why)));
            // read at the wrong base: rejected
            CHECK(!ghostCodeOk(s, delta + 0x1000, &fakeRead, &f, why, sizeof(why)));
        }
        // one byte of ResetGhost's signature changed (ghost+0x90 -> +0x94)
        FakeCode f = fakeGhostCode(s, 0);
        f.put(s.fn[kResetGhost] + 24, 0x94);
        char why[96] = {};
        CHECK(!ghostCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "Ghosts_ResetGhost") != nullptr);
        // another mod hooks Duplicate (CoreMod 1.0.12: "e9 rel32 cc cc"): accepted and reported; the same at a function
        // that is only checked, or a hook that also changed bytes after the first instructions, is refused
        f = fakeGhostCode(s, 0);
        const uint8_t hook[] = {0xe9, 0x8b, 0x3b, 0x2c, 0x73, 0xcc, 0xcc};
        for (size_t i = 0; i < sizeof(hook); i++) f.put(s.fn[kDuplicate] + i, hook[i]);
        uint32_t hooked = 0;
        CHECK(ghostCodeOk(s, 0, &fakeRead, &f, why, sizeof(why), &hooked) && hooked == (1u << kDuplicate));
        f.put(s.fn[kDuplicate] + 7, 0x90);
        CHECK(!ghostCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "Duplicate") != nullptr);
        f = fakeGhostCode(s, 0);
        for (size_t i = 0; i < sizeof(hook); i++) f.put(s.fn[kGhostsRestart] + i, hook[i]);
        CHECK(!ghostCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "Ghosts_Restart") != nullptr);
        // Ghosts_Restart calls something else
        f = fakeGhostCode(s, 0);
        f.put32(s.fn[kGhostsRestart] + 0x1c + 1, 0x12345678);
        CHECK(!ghostCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "Ghosts_Restart") != nullptr);
        // LoadGhostFromIndex writes another global
        f = fakeGhostCode(s, 0);
        f.put32(s.fn[kLoadGhostFromIndex] + 0x33, 0x00c00000);
        CHECK(!ghostCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "LoadGhostFromIndex") != nullptr);
    }
    // the table of one exe does not pass on the other's code
    FakeCode nf = fakeGhostCode(*findGhostSpec(Game::Tmnf), 0);
    char why[96] = {};
    CHECK(!ghostCodeOk(*findGhostSpec(Game::Tmuf), 0, &fakeRead, &nf, why, sizeof(why)));
}

// The opponent list refresh (UpdatePositions): its own tables, the same fake code method.
static FakeCode fakeListCode(const gamectl::ListSpec& s, uintptr_t delta) {
    FakeCode f;
    size_t n = 0;
    const gamectl::ListSig* sigs = gamectl::listSigs(&n);
    for (size_t k = 0; k < n; k++) {
        uintptr_t a = s.fn[sigs[k].fn] + delta + sigs[k].offset;
        for (const char* p = sigs[k].hex; *p;) {
            if (*p == ' ') {
                p++;
                continue;
            }
            f.put(a++, p[0] == '?' ? 0 : static_cast<uint8_t>(strtoul(std::string(p, 2).c_str(), nullptr, 16)));
            p += 2;
        }
    }
    const uintptr_t at = s.fn[gamectl::kMainLoop] + delta + gamectl::kMainLoopListCall;
    f.put(at, 0xe8);
    f.put32(at + 1, static_cast<uint32_t>(s.fn[gamectl::kUpdatePositions] + delta - (at + 5)));
    return f;
}

static void testListTables() {
    using namespace gamectl;
    CHECK(findListSpec(Game::Tmnf) && findListSpec(Game::Tmuf) && !findListSpec(Game::Eswc) && !findListSpec(Game::Unknown));
    CHECK(findListSpec(Game::Tmnf)->fn[kUpdatePositions] == 0x004c42d0 && findListSpec(Game::Tmuf)->fn[kUpdatePositions] == 0x004c3f20);
    size_t n = 0;
    const ListSig* sigs = listSigs(&n);
    bool allParse = n > 0;
    for (size_t k = 0; k < n; k++) allParse = allParse && hexSigLen(sigs[k].hex) > 0 && hexSigLen(sigs[k].hex) <= 128;
    CHECK(allParse);
    for (Game g : {Game::Tmnf, Game::Tmuf}) {
        const ListSpec& s = *findListSpec(g);
        char why[64] = {};
        for (uintptr_t delta : {uintptr_t(0), uintptr_t(0x00350000)}) {
            FakeCode f = fakeListCode(s, delta);
            CHECK(listCodeOk(s, delta, &fakeRead, &f, why, sizeof(why)));
            CHECK(!listCodeOk(s, delta + 0x1000, &fakeRead, &f, why, sizeof(why)));
            // the vtable slot: only the game's GetRaceInterface at this base
            CHECK(raceInterfaceSlotOk(s, delta, s.fn[kGetRaceInterface] + delta) && !raceInterfaceSlotOk(s, delta, s.fn[kGetRaceInterface]  + delta + 0x10));
        }
        // the race class check inside UpdatePositions changed (push 0x24018000)
        FakeCode f = fakeListCode(s, 0);
        f.put(s.fn[kUpdatePositions] + 0x3f, 0x01);
        CHECK(!listCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "UpdatePositions") != nullptr);
        // another mod hooks UpdatePositions' start: accepted (it is called through the hook)
        f = fakeListCode(s, 0);
        const uint8_t hook[] = {0xe9, 0x11, 0x22, 0x33, 0x44, 0xcc};
        for (size_t i = 0; i < sizeof(hook); i++) f.put(s.fn[kUpdatePositions] + i, hook[i]);
        CHECK(listCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)));
        // GetRaceInterface reads another slot
        f = fakeListCode(s, 0);
        f.put(s.fn[kGetRaceInterface] + 4, 0x98);
        CHECK(!listCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "GetRaceInterface") != nullptr);
        // ChallengeMainLoop calls something else after AddSelectedGhosts
        f = fakeListCode(s, 0);
        f.put32(s.fn[kMainLoop] + kMainLoopListCall + 1, 0x12345678);
        CHECK(!listCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "ChallengeMainLoop") != nullptr);
        // the interface slot it calls is not +0xe8
        f = fakeListCode(s, 0);
        f.put(s.fn[kMainLoop] + 0x2338 + 0x1a, 0xec);
        CHECK(!listCodeOk(s, 0, &fakeRead, &f, why, sizeof(why)) && strstr(why, "ChallengeMainLoop") != nullptr);
    }
    // TMNF's table on TMUF code: rejected
    FakeCode nf = fakeListCode(*findListSpec(Game::Tmnf), 0);
    char why[64] = {};
    CHECK(!listCodeOk(*findListSpec(Game::Tmuf), 0, &fakeRead, &nf, why, sizeof(why)));
}

static void testGhostDecisions() {
    using namespace gamectl;
    GhostEnv e;
    e.specKnown = e.codeOk = true;
    e.state = State::SoloRace;
    e.raceIs1P = true;
    CHECK(ghostGuard(e) == Result::Ok);
    GhostEnv x = e;
    x.codeOk = false;
    CHECK(ghostGuard(x) == Result::NotSupported);
    x = e;
    x.specKnown = false;
    CHECK(ghostGuard(x) == Result::NotSupported);
    x = e;
    x.competitionPatch = true;
    CHECK(ghostGuard(x) == Result::CompPatch);
    x.state = State::NetRace; // Competition Patch is named first
    CHECK(ghostGuard(x) == Result::CompPatch);
    x = e;
    x.state = State::NetRace;
    CHECK(ghostGuard(x) == Result::WrongState);
    x.state = State::MainMenu;
    CHECK(ghostGuard(x) == Result::WrongState);
    x.state = State::Editor;
    CHECK(ghostGuard(x) == Result::WrongState);
    x = e;
    x.raceIs1P = false; // a race of another class (replay, turn based)
    CHECK(ghostGuard(x) == Result::WrongState);
    x = e;
    x.addedThisRace = kMaxAddedGhosts - 1;
    CHECK(ghostGuard(x) == Result::Ok);
    x.addedThisRace = kMaxAddedGhosts;
    CHECK(ghostGuard(x) == Result::WrongState);
    // map: uid and collection ids must both match; no map in the replay = another map
    const uint32_t a[2] = {0x40001234, 0x40000010}, same[2] = {0x40001234, 0x40000010}, otherUid[2] = {0x40001235, 0x40000010},
                   otherColl[2] = {0x40001234, 0x40000011}, none[2] = {0xffffffffu, 0};
    CHECK(sameMapIdent(true, a, true, same));
    CHECK(!sameMapIdent(true, a, true, otherUid) && !sameMapIdent(true, a, true, otherColl));
    CHECK(!sameMapIdent(true, a, false, same) && !sameMapIdent(false, a, true, same));
    CHECK(!sameMapIdent(true, none, true, none));
    // best finished ghost
    const int32_t t1[] = {-1, 52340, 51990, -1};
    CHECK(pickGhost(t1, 4) == 2);
    const int32_t t2[] = {-1, -1};
    CHECK(pickGhost(t2, 2) == -1 && pickGhost(t1, 0) == -1);
    const int32_t t3[] = {60000};
    CHECK(pickGhost(t3, 1) == 0);
    // live only before the start or while running, with a start time
    CHECK(startLive(true, 0, 123456) && startLive(true, 1, 123456));
    CHECK(!startLive(true, 2, 123456) && !startLive(false, 1, 123456) && !startLive(true, 1, 0) && !startLive(true, 1, 0xffffffffu));
}

static void testReplaySteps() {
    using namespace gamectl;
    ReplayRun run;
    ReplayWhy why = ReplayWhy::None;
    ReplayObs o;
    o.nowMs = 1000;
    CHECK(replayStep(run, o, &why) == ReplayAction::None); // idle: nothing happens
    // viewer page known: needs the layer shown, dialog result 0 and the viewer's page for 3 frames in a row
    replayStart(run, 1000);
    o.pageKnown = true;
    for (int i = 0; i < 20; i++, o.nowMs += 16) CHECK(replayStep(run, o, &why) == ReplayAction::None); // no dialog yet
    o.layerShown = true; // another dialog's page ("Please wait")
    for (int i = 0; i < 20; i++, o.nowMs += 16) CHECK(replayStep(run, o, &why) == ReplayAction::None);
    o.pageIsViewer = true;
    CHECK(replayStep(run, o, &why) == ReplayAction::None);
    o.nowMs += 16;
    CHECK(replayStep(run, o, &why) == ReplayAction::None);
    o.pageIsViewer = false; // flickers away: the count starts again
    o.nowMs += 16;
    CHECK(replayStep(run, o, &why) == ReplayAction::None && run.stable == 0);
    o.pageIsViewer = true;
    for (int i = 0; i < 2; i++, o.nowMs += 16) CHECK(replayStep(run, o, &why) == ReplayAction::None);
    CHECK(replayStep(run, o, &why) == ReplayAction::PressPlay && run.phase == ReplayPhase::Pressed && run.presses == 1);
    // pressed: the dialog closes -> done
    o.nowMs += 16;
    CHECK(replayStep(run, o, &why) == ReplayAction::None);
    o.layerShown = false;
    o.nowMs += 16;
    CHECK(replayStep(run, o, &why) == ReplayAction::Finished && why == ReplayWhy::DialogClosed && run.phase == ReplayPhase::Idle);

    // a non-zero dialog result (the player pressed something) is never overwritten
    replayStart(run, 5000);
    o = ReplayObs();
    o.nowMs = 5000;
    o.layerShown = true;
    o.pageKnown = true;
    o.pageIsViewer = true;
    o.dialogResult = 0x19;
    for (int i = 0; i < 10; i++, o.nowMs += 16) CHECK(replayStep(run, o, &why) == ReplayAction::None);

    // viewer never comes: gives up after the timeout, once
    replayStart(run, 0);
    o = ReplayObs();
    o.nowMs = kReplayViewerTimeoutMs;
    CHECK(replayStep(run, o, &why) == ReplayAction::None);
    o.nowMs = kReplayViewerTimeoutMs + 1;
    CHECK(replayStep(run, o, &why) == ReplayAction::GiveUp && why == ReplayWhy::ViewerTimeout && run.phase == ReplayPhase::Idle);
    CHECK(replayStep(run, o, &why) == ReplayAction::None);

    // page unknown (weak): 30 frames
    replayStart(run, 0);
    o = ReplayObs();
    o.layerShown = true;
    int n = 0;
    ReplayAction a = ReplayAction::None;
    for (; n < 100 && a == ReplayAction::None; o.nowMs += 16) {
        a = replayStep(run, o, &why);
        n++;
    }
    CHECK(a == ReplayAction::PressPlay && n == kReplayStableWeak);

    // the game left the menus before the press (race loading) and after it
    replayStart(run, 0);
    o = ReplayObs();
    o.inMenu = false;
    CHECK(replayStep(run, o, &why) == ReplayAction::Finished && why == ReplayWhy::Started);
    replayStart(run, 0);
    o = ReplayObs();
    o.layerShown = true;
    o.pageKnown = o.pageIsViewer = true;
    for (int i = 0; i < kReplayStableStrong; i++) a = replayStep(run, o, &why);
    CHECK(a == ReplayAction::PressPlay);
    o.inMenu = false;
    CHECK(replayStep(run, o, &why) == ReplayAction::Finished && why == ReplayWhy::Started);

    // pressed but the dialog stays: two more presses 2.5 s apart, then it gives up
    replayStart(run, 0);
    o = ReplayObs();
    o.layerShown = true;
    o.pageKnown = o.pageIsViewer = true;
    o.nowMs = 100;
    for (int i = 0; i < kReplayStableStrong; i++) a = replayStep(run, o, &why);
    CHECK(a == ReplayAction::PressPlay && run.presses == 1);
    o.nowMs += kReplayPressTimeoutMs;
    CHECK(replayStep(run, o, &why) == ReplayAction::None);
    o.nowMs += 1;
    CHECK(replayStep(run, o, &why) == ReplayAction::PressPlay && run.presses == 2);
    o.nowMs += kReplayPressTimeoutMs + 1;
    CHECK(replayStep(run, o, &why) == ReplayAction::PressPlay && run.presses == 3);
    o.nowMs += kReplayPressTimeoutMs + 1;
    CHECK(replayStep(run, o, &why) == ReplayAction::GiveUp && why == ReplayWhy::DialogStuck && run.phase == ReplayPhase::Idle);
}

// After the press: the race's ghost count is watched and logged once (gamectl_replay.h ghostWatchStep)
static void testGhostWatch() {
    using namespace gamectl;
    GhostWatch w;
    CHECK(ghostWatchStep(w, 0, true, 1) == GhostWatchWhy::None); // not started
    // menu while the map loads, then the race without ghosts (countdown), then the ghost
    ghostWatchStart(w, 1000);
    CHECK(ghostWatchStep(w, 1016, false, -1) == GhostWatchWhy::None);
    CHECK(ghostWatchStep(w, 1500, true, 0) == GhostWatchWhy::RaceUp && w.active);
    CHECK(ghostWatchStep(w, 1516, true, 0) == GhostWatchWhy::None);
    CHECK(ghostWatchStep(w, 2000, true, 1) == GhostWatchWhy::Ghosts && !w.active);
    CHECK(ghostWatchStep(w, 2016, true, 1) == GhostWatchWhy::None);
    // ghosts already there at the first race frame
    ghostWatchStart(w, 0);
    CHECK(ghostWatchStep(w, 400, true, 2) == GhostWatchWhy::Ghosts && !w.active);
    // the race runs without a ghost (what my test 2026-12-01 had): one line after kGhostWatchRaceMs
    ghostWatchStart(w, 0);
    CHECK(ghostWatchStep(w, 500, true, 0) == GhostWatchWhy::RaceUp);
    CHECK(ghostWatchStep(w, 500 + kGhostWatchRaceMs, true, 0) == GhostWatchWhy::None);
    CHECK(ghostWatchStep(w, 501 + kGhostWatchRaceMs, true, 0) == GhostWatchWhy::NoGhosts && !w.active);
    // an unreadable count counts as none
    ghostWatchStart(w, 0);
    CHECK(ghostWatchStep(w, 10, true, -1) == GhostWatchWhy::RaceUp);
    // the race is left before a ghost was seen
    ghostWatchStart(w, 0);
    CHECK(ghostWatchStep(w, 500, true, 0) == GhostWatchWhy::RaceUp);
    CHECK(ghostWatchStep(w, 900, false, -1) == GhostWatchWhy::Left && !w.active);
    // no race at all
    ghostWatchStart(w, 0);
    CHECK(ghostWatchStep(w, kGhostWatchMs, false, -1) == GhostWatchWhy::None);
    CHECK(ghostWatchStep(w, kGhostWatchMs + 1, false, -1) == GhostWatchWhy::NoRace && !w.active);
}

static void testPickNewChallenge() {
    int objs[16] = {};
    std::map<void*, int> gold;
    auto P = [&](int i) { return static_cast<void*>(&objs[i]); };
    std::vector<void*> before = {P(0), P(1), P(2), P(3)};
    for (int i = 0; i < 16; i++) gold[P(i)] = 30000 + i * 1000;
    gold[P(9)] = 44000; // the map just copied in
    auto goldOf = [&](void* info, int* ms) {
        auto it = gold.find(info);
        if (it == gold.end()) return false;
        *ms = it->second;
        return true;
    };
    int fresh = 0;
    // 4 -> 5 infos, but two pointers are new (the game rebuilt the info of another file): pick by gold time
    std::vector<void*> after = {P(0), P(8), P(2), P(3), P(9)};
    CHECK(gamectl::pickNewChallenge(before, after, goldOf, 44000, &fresh) == 4 && fresh == 2);
    // sorted by name: the new one can be anywhere
    after = {P(9), P(0), P(1), P(8), P(2), P(3), P(10), P(11)};
    CHECK(gamectl::pickNewChallenge(before, after, goldOf, 44000, &fresh) == 0 && fresh == 4);
    // one new info and the gold time does not match (offset unknown): the single new one
    after = {P(0), P(1), P(2), P(3), P(12)};
    CHECK(gamectl::pickNewChallenge(before, after, goldOf, 44000, &fresh) == 4 && fresh == 1);
    // several new, none matches: refused
    after = {P(0), P(12), P(13)};
    CHECK(gamectl::pickNewChallenge(before, after, goldOf, 44000, &fresh) == gamectl::kPickAmbiguous);
    // map without a gold time: only a single new info counts
    CHECK(gamectl::pickNewChallenge(before, {P(0), P(1), P(2), P(3), P(14)}, goldOf, 0, &fresh) == 4);
    CHECK(gamectl::pickNewChallenge(before, {P(0), P(14), P(15)}, goldOf, 0, &fresh) == gamectl::kPickAmbiguous);
    // nothing new: the game did not list the copy
    CHECK(gamectl::pickNewChallenge(before, before, goldOf, 44000, &fresh) == gamectl::kPickNoNew && fresh == 0);

    // By file name (what play_map_file uses): the list after a rescan, as the game leaves it.
    std::map<void*, std::string> name;
    auto nameOf = [&](void* info, char* buf, size_t cap) {
        auto it = name.find(info);
        if (it == name.end() || it->second.size() >= cap) return false;
        memcpy(buf, it->second.c_str(), it->second.size() + 1);
        return true;
    };
    const char* want = "HZ_0006124000.Challenge.Gbx";
    for (int i = 0; i < 16; i++) name[P(i)] = "Map" + std::to_string(i) + ".Challenge.Gbx";
    name[P(5)] = "A01-Race(00'59''12).Replay.Gbx"; // replay infos (never in the list, but must never match)
    name[P(6)] = "HZ_0006124000.Replay.Gbx";
    gold[P(5)] = gold[P(6)] = 44000;
    name.erase(P(7)); // an info without a file (Kind 7)
    gamectl::PickReport rep;
    // several new challenge infos (rebuilt ones with the same gold time too), replays around: the file name decides
    gold[P(10)] = gold[P(11)] = 44000;
    name[P(11)] = want;
    after = {P(0), P(5), P(10), P(1), P(6), P(7), P(12), P(11), P(2), P(3)};
    CHECK(gamectl::pickCopiedChallenge(before, after, nameOf, want, goldOf, 44000, &rep) == 7 &&
          rep.method == gamectl::PickMethod::FileName && rep.matches == 1 && rep.named == 9 && rep.newCount == 6);
    // the copy's info at an old address (freed and reused, or an old info of the same UID reused by Build)
    name[P(11)] = "Map11.Challenge.Gbx";
    name[P(2)] = "c:\\games\\tmn\\GameData\\Tracks\\Challenges\\Downloaded\\_Horizon\\hz_0006124000.challenge.gbx";
    CHECK(gamectl::pickCopiedChallenge(before, after, nameOf, want, goldOf, 44000, &rep) == 8 && rep.matches == 1);
    // names readable but none is the copy: not listed, no guessing by gold time
    name[P(2)] = "Map2.Challenge.Gbx";
    CHECK(gamectl::pickCopiedChallenge(before, after, nameOf, want, goldOf, 44000, &rep) == gamectl::kPickNoNew &&
          rep.method == gamectl::PickMethod::FileName);
    // a name that only ends like the copy's is another file
    name[P(12)] = "XHZ_0006124000.Challenge.Gbx";
    CHECK(gamectl::pickCopiedChallenge(before, after, nameOf, want, goldOf, 44000, &rep) == gamectl::kPickNoNew);
    // two infos with the copy's name: refused
    name[P(12)] = want;
    name[P(10)] = want;
    CHECK(gamectl::pickCopiedChallenge(before, after, nameOf, want, goldOf, 44000, &rep) == gamectl::kPickAmbiguous &&
          rep.matches == 2);
    // no file name readable at all (unknown layout): the gold time among the new pointers, as before
    auto noName = [](void*, char*, size_t) { return false; };
    after = {P(0), P(10), P(1), P(9), P(2), P(3)};
    gold[P(10)] = 31000;
    CHECK(gamectl::pickCopiedChallenge(before, after, noName, want, goldOf, 44000, &rep) == 3 &&
          rep.method == gamectl::PickMethod::GoldTime && rep.named == 0);
    CHECK(gamectl::sameFileName("HZ_1.Challenge.Gbx", "hz_1.challenge.gbx") && gamectl::sameFileName("a/HZ_1.Challenge.Gbx", "HZ_1.Challenge.Gbx") &&
          !gamectl::sameFileName("HZ_1.Challenge.Gbx.bak", "HZ_1.Challenge.Gbx") && !gamectl::sameFileName("", "x"));
}

// Host 0.3.3 crashed on every TmForever quit: ExitProcess ends the threads without the shutdown that joins them, and
// the joinable std::thread global (stats.cpp g_worker) called std::terminate at DLL detach. A std::thread here would
// abort this test program at the end of the block.
static HorizonGameInfo g_fakeInfo;
static const HorizonGameInfo* HORIZON_CALL fakeGameInfo() { return &g_fakeInfo; }

static void testForeverVariant() {
    // ---- the install: United has the other environments' packs
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    const std::wstring dir = wide(std::string(tmp)) + L"hz-variant-test\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW((dir + L"Packs").c_str(), nullptr);
    auto touch = [](const std::wstring& f) {
        HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    };
    CHECK(!foreverInstall(dir) && !unitedPacks(dir));
    touch(dir + L"Packs\\Game.pak");
    touch(dir + L"Packs\\Stadium.pak");
    CHECK(foreverInstall(dir) && !unitedPacks(dir));                  // Nations: Stadium only
    touch(dir + L"Packs\\Island.pak");
    CHECK(unitedPacks(dir) && unitedPacks(dir.substr(0, dir.size() - 1))); // United, with or without the backslash
    CHECK(!unitedPacks(L"") && !foreverInstall(L""));
    DeleteFileW((dir + L"Packs\\Game.pak").c_str());
    DeleteFileW((dir + L"Packs\\Stadium.pak").c_str());
    DeleteFileW((dir + L"Packs\\Island.pak").c_str());
    RemoveDirectoryW((dir + L"Packs").c_str());
    RemoveDirectoryW(dir.c_str());
    // ---- TMLoader's settings.yaml
    CHECK(yamlInstallPath("version: 1\r\ninstall: 'C:/Program Files (x86)/TmUnitedForever'\r\n") == "C:/Program Files (x86)/TmUnitedForever");
    CHECK(yamlInstallPath("  install:  \"D:\\TM\"  ") == "D:\\TM" && yamlInstallPath("name: x\n").empty());

    // ---- plugins: ck::gameVariant / siteCode / lookupSites, with and without the 1.11 fields
    HorizonHostApi api = {};
    api.game_info = &fakeGameInfo;
    g_fakeInfo = HorizonGameInfo();
    g_fakeInfo.size = sizeof(HorizonGameInfo);
    g_fakeInfo.game = HORIZON_GAME_TMNF;
    g_fakeInfo.variant = HORIZON_VARIANT_UNITED; // TMLoader United
    CHECK(ck::gameVariant(&api) == HORIZON_VARIANT_UNITED && std::string(ck::siteCode(&api)) == "tmuf");
    g_fakeInfo.variant = HORIZON_VARIANT_NATIONS;
    CHECK(std::string(ck::siteCode(&api)) == "tmnf");
    g_fakeInfo.variant = HORIZON_VARIANT_UNITED;
    g_fakeInfo.size = offsetof(HorizonGameInfo, variant); // a host before 1.11: the game id decides
    CHECK(ck::gameVariant(&api) == HORIZON_VARIANT_NATIONS && std::string(ck::siteCode(&api)) == "tmnf");
    g_fakeInfo.game = HORIZON_GAME_TMUF;
    CHECK(ck::gameVariant(&api) == HORIZON_VARIANT_UNITED && std::string(ck::siteCode(&api)) == "tmuf");
    g_fakeInfo.game = HORIZON_GAME_ESWC;
    CHECK(ck::gameVariant(&api) == HORIZON_VARIANT_UNKNOWN && std::string(ck::siteCode(&api)) == "tmn");
    CHECK(ck::lookupSites("tmuf") == std::vector<std::string>({"tmuf", "tmnf"}) && ck::lookupSites("tmnf") == std::vector<std::string>({"tmnf"}) &&
          ck::lookupSites("").empty());
}

static void testExitSafeThread() {
    std::atomic<bool> ran{false};
    {
        ExitSafeThread t;
        CHECK(!t.joinable());
        t = std::thread([&ran] { ran = true; }); // the same assignment the globals use
        CHECK(t.joinable());
        while (!ran) Sleep(1);
        // left joinable on purpose, like a global at ExitProcess
    }
    CHECK(ran);
    ExitSafeThread joined;
    joined = std::thread([] {});
    joined.join(); // normal shutdown still joins
    CHECK(!joined.joinable());
}

// Fast track lists (host/game/trackindex*.h): header block size, the fid path from (fake) game memory, the index file
// (hit, changed, reopen, torn end, other game code, second writer, compaction), the decision per read, the code table
// against the TMLoader 2.12.0 exe on disk (relocated like Windows does), and real map/replay files copied read-only
// from Documents\TrackMania\Tracks into a temp folder. HORIZON_BENCH_TRACKINDEX=1 adds timings (stat of every file
// under Tracks, read-only; lookups in an index of 19 000 entries).
namespace tidx_test {
using namespace horizon::tindex;

struct FakeMem final : Mem {
    std::map<uintptr_t, uint32_t> words;
    std::map<uintptr_t, std::wstring> texts;
    bool read32(uintptr_t a, uint32_t* out) override {
        auto it = words.find(a);
        if (it == words.end()) return false;
        *out = it->second;
        return true;
    }
    bool readWide(uintptr_t a, uint32_t len, wchar_t* out) override {
        auto it = texts.find(a);
        if (it == texts.end() || it->second.size() < len) return false;
        memcpy(out, it->second.data(), len * 2);
        return true;
    }
    void name(uintptr_t at, uintptr_t textAt, const std::wstring& t) {
        words[at] = static_cast<uint32_t>(t.size());
        words[at + 4] = static_cast<uint32_t>(textAt);
        texts[textAt] = t;
    }
};

static std::wstring tempDir() {
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    wchar_t d[MAX_PATH + 64];
    swprintf(d, MAX_PATH + 64, L"%shorizon-tindex-test-%lu\\", t, GetCurrentProcessId());
    CreateDirectoryW(d, nullptr);
    return d;
}

static void removeTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            const std::wstring p = dir + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) removeTree(p + L"\\");
            else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

static uint64_t fileSize(const std::wstring& p) {
    Stat st;
    return statPath(p.c_str(), &st) ? st.size : 0;
}

static void appendBytes(const std::wstring& p, const char* bytes, DWORD n) {
    HANDLE h = CreateFileW(p.c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD put = 0;
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, bytes, n, &put, nullptr);
        CloseHandle(h);
    }
}

static void testBlockAndPath() {
    // block: two chunks, the second one stays on disk (bit 31): 4 + 2 * 8 + 10
    uint8_t b[20] = {};
    const uint32_t v[5] = {2, 0x03043002, 10, 0x03043007, 0x80000005};
    memcpy(b, v, 20);
    CHECK(blockSize(b, 20) == 30);
    CHECK(blockSize(b, 19) == 0); // table not complete
    uint32_t zero = 0;
    CHECK(blockSize(reinterpret_cast<uint8_t*>(&zero), 4) == 0);
    uint8_t big[12] = {};
    const uint32_t bv[3] = {1, 0x03043002, kMaxBlock};
    memcpy(big, bv, 12);
    CHECK(blockSize(big, 12) == 0); // 12 + kMaxBlock > the limit

    CHECK(lowerPath(L"C:/Users/X/Documents/TrackMania/Tracks/A.Challenge.Gbx") == L"c:\\users\\x\\documents\\trackmania\\tracks\\a.challenge.gbx");
    CHECK(lowerPath(L"\u00c4RGER") == L"\u00e4rger");
    const std::wstring folder = lowerPath(L"C:\\Docs\\TrackMania\\Tracks\\");
    CHECK(indexable(lowerPath(L"C:\\Docs\\TrackMania\\Tracks\\Replays\\Autosaves\\x.Replay.Gbx"), folder));
    CHECK(!indexable(lowerPath(L"C:\\Docs\\TrackMania\\Tracks\\x.txt"), folder));
    CHECK(!indexable(lowerPath(L"C:\\Docs\\TrackMania\\Tracks2\\x.Gbx"), folder));
    CHECK(!indexable(lowerPath(L"C:\\Games\\TmForever\\GameData\\x.Gbx"), folder));

    // CSystemFidsDrive "C:\Docs\TrackMania\" <- folder "Tracks" <- folder "Replays\" <- file "a.Replay.Gbx"
    FidLayout L;
    L.vtFolder = 0x00f2ffb4;
    L.vtDrive = 0x00f3067c;
    FakeMem m;
    const uintptr_t drive = 0x100000, tracks = 0x200000, replays = 0x300000, fid = 0x400000;
    m.words[drive] = static_cast<uint32_t>(L.vtDrive);
    m.name(drive + 0x40, 0x110000, L"C:\\Docs\\TrackMania\\");
    m.words[tracks] = static_cast<uint32_t>(L.vtFolder);
    m.words[tracks + 0x14] = drive;
    m.name(tracks + 0x40, 0x210000, L"Tracks");
    m.words[replays] = static_cast<uint32_t>(L.vtFolder);
    m.words[replays + 0x14] = tracks;
    m.name(replays + 0x40, 0x310000, L"Replays\\");
    m.words[fid + 0x14] = replays;
    m.name(fid + 0x74, 0x410000, L"a.Replay.Gbx");
    std::wstring p;
    CHECK(fidPath(m, L, fid, &p) && p == L"C:\\Docs\\TrackMania\\Tracks\\Replays\\a.Replay.Gbx");
    // another kind of folder in the chain (a pack, a virtual folder): no path
    m.words[tracks] = 0x00f00000;
    CHECK(!fidPath(m, L, fid, &p));
    // a loop that never reaches a drive
    m.words[tracks] = static_cast<uint32_t>(L.vtFolder);
    m.words[tracks + 0x14] = replays;
    CHECK(!fidPath(m, L, fid, &p));
    m.words[tracks + 0x14] = drive;
    // a name with a 0 inside, an empty name, a relative drive
    m.name(fid + 0x74, 0x410000, std::wstring(L"a\0b", 3));
    CHECK(!fidPath(m, L, fid, &p));
    m.name(fid + 0x74, 0x410000, L"");
    CHECK(!fidPath(m, L, fid, &p));
    m.name(fid + 0x74, 0x410000, L"a.Replay.Gbx");
    m.name(drive + 0x40, 0x110000, L"TrackMania\\");
    CHECK(!fidPath(m, L, fid, &p));
}

static void testDecide() {
    CHECK(decide(false, true, Store::Look::Hit) == Decide::PassNotIndexed);
    CHECK(decide(true, false, Store::Look::Miss) == Decide::PassNotIndexed);
    CHECK(decide(true, true, Store::Look::Hit) == Decide::Serve);
    CHECK(decide(true, true, Store::Look::Miss) == Decide::ReadAndStore);
    CHECK(decide(true, true, Store::Look::Changed) == Decide::ReadAndStore);
    // a "no header data" record is never served: a read that failed once must not stick
    CHECK(decide(true, true, Store::Look::Hit, true) == Decide::ReadAndStore);
    CHECK(!storableBlock(0) && !storableBlock(1) && storableBlock(0x0a5b1c20));
    Stat a{100, 1000000000ull};
    Stat b{100, 1000000000ull};
    Stat c{101, 1000000000ull};
    const uint64_t later = 1000000000ull + 30000000ull; // 3 s after the write
    CHECK(storable(a, true, b, later, 0x03043000));
    CHECK(!storable(a, true, c, later, 0x03043000));           // changed while the game read it
    CHECK(!storable(a, false, b, later, 0x03043000));          // gone after the read
    CHECK(!storable(a, true, b, 1000000000ull + 10000000ull, 0x03043000)); // written 1 s ago, may still be written
    CHECK(!storable(a, true, b, later, 0xffffffffu));          // the game got no class id
}

static void testStore() {
    const std::wstring dir = tempDir();
    const std::wstring file = dir + L"headers.bin";
    const std::wstring p1 = L"C:\\Docs\\TrackMania\\Tracks\\A.Challenge.Gbx", p2 = L"C:\\Docs\\TrackMania\\Tracks\\Replays\\b.Replay.Gbx";
    const uint8_t d1[30] = {2, 0, 0, 0, 2, 0x30, 0x04, 0x03, 10, 0, 0, 0, 7, 0x30, 0x04, 0x03, 5, 0, 0, 0x80, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j'};
    const Stat s1{12345, 133000000000000000ull}, s2{678, 133000000000000001ull};
    uint32_t cls = 0;
    std::string data;
    bool noData = true;
    {
        Store st;
        std::string log;
        CHECK(st.open(file, 0x4d431494u, &log) && log.empty());
        CHECK(st.lookup(p1, s1, &cls, &data, &noData) == Store::Look::Miss);
        CHECK(st.put(p1, s1, 0x03043000, d1, sizeof(d1)));
        CHECK(st.put(p2, s2, 0x03093000, nullptr, kNoData));
        CHECK(st.lookup(L"c:\\docs\\trackmania\\tracks\\a.challenge.gbx", s1, &cls, &data, &noData) == Store::Look::Hit); // any case
        CHECK(cls == 0x03043000 && !noData && data == std::string(reinterpret_cast<const char*>(d1), sizeof(d1)));
        CHECK(st.lookup(p2, s2, &cls, &data, &noData) == Store::Look::Hit && noData && cls == 0x03093000 && data.empty());
        CHECK(st.lookup(p1, Stat{12345, s1.mtime + 1}, &cls, &data, &noData) == Store::Look::Changed);
        CHECK(st.lookup(p1, Stat{12346, s1.mtime}, &cls, &data, &noData) == Store::Look::Changed);
        CHECK(!st.put(p1, s1, 1, d1, kMaxBlock + 1)); // larger than any header block
        // a second game on the same data folder gets no index (one writer only)
        Store other;
        std::string why;
        CHECK(!other.open(file, 0x4d431494u, &why) && why.find("in use") != std::string::npos);
    }
    {
        // reopen: both still there; then the file changed (a newer record for p1 wins)
        Store st;
        CHECK(st.open(file, 0x4d431494u, nullptr) && st.count() == 2);
        CHECK(st.lookup(p1, s1, &cls, &data, &noData) == Store::Look::Hit && data.size() == sizeof(d1));
        const Stat s1b{12000, s1.mtime + 50000000ull};
        CHECK(st.put(p1, s1b, 0x03043000, d1, 20));
        CHECK(st.lookup(p1, s1, &cls, &data, &noData) == Store::Look::Changed);
        CHECK(st.lookup(p1, s1b, &cls, &data, &noData) == Store::Look::Hit && data.size() == 20);
        CHECK(st.deadBytes() > 0);
    }
    const uint64_t whole = fileSize(file);
    appendBytes(file, "HZR1garbage-from-a-crash", 24); // a torn record at the end
    {
        Store st;
        std::string log;
        CHECK(st.open(file, 0x4d431494u, &log) && log.find("torn") != std::string::npos && st.count() == 2);
        CHECK(fileSize(file) == whole);
        CHECK(st.lookup(p1, Stat{12000, s1.mtime + 50000000ull}, &cls, &data, &noData) == Store::Look::Hit);
        CHECK(st.lookup(p2, s2, &cls, &data, &noData) == Store::Look::Hit);
    }
    {
        // one flipped byte inside the second record: the first stays, the rest is cut
        HANDLE h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        Record r;
        std::vector<uint8_t> buf(static_cast<size_t>(whole));
        DWORD got = 0;
        ReadFile(h, buf.data(), static_cast<DWORD>(whole), &got, nullptr);
        const uint32_t first = parseRecord(buf.data() + 16, buf.size() - 16, &r);
        CHECK(first > 0 && r.path == p1);
        buf[16 + first + 20] ^= 0x40;
        SetFilePointer(h, 0, nullptr, FILE_BEGIN);
        WriteFile(h, buf.data(), got, &got, nullptr);
        CloseHandle(h);
        Store st;
        CHECK(st.open(file, 0x4d431494u, nullptr) && st.count() == 1);
        CHECK(st.lookup(p1, s1, &cls, &data, &noData) == Store::Look::Hit);
        CHECK(fileSize(file) == 16 + first);
    }
    {
        // another game code (another exe): start empty
        Store st;
        std::string log;
        CHECK(st.open(file, 0x12345678u, &log) && st.count() == 0 && log.find("another") != std::string::npos);
    }
    {
        // replaced records are most of the file: rewritten without them on the next open
        std::vector<uint8_t> blob(200 * 1024, 7);
        blob[0] = 1;
        Store st;
        CHECK(st.open(file, 0x4d431494u, nullptr));
        for (int i = 0; i < 100; i++) st.put(p1, Stat{static_cast<uint64_t>(i), 1}, 0x03043000, blob.data(), static_cast<uint32_t>(blob.size()));
        CHECK(st.put(p2, s2, 0x03093000, nullptr, kNoData));
        CHECK(fileSize(file) > 16ull * 1024 * 1024);
        st.close();
        std::string log;
        CHECK(st.open(file, 0x4d431494u, &log) && log.find("rewritten") != std::string::npos);
        CHECK(fileSize(file) < 1024 * 1024 && st.count() == 2);
        CHECK(st.lookup(p1, Stat{99, 1}, &cls, &data, &noData) == Store::Look::Hit && data.size() == blob.size());
        CHECK(st.lookup(p2, s2, &cls, &data, &noData) == Store::Look::Hit);
    }
    removeTree(dir);
}

// The code table: relocating every listed dword by a delta is what Windows does with the 2.12.0 exe; one changed
// byte (another build, another mod's jump) fails the site.
static std::vector<uint8_t> mapImage(const std::wstring& exe, uintptr_t newBase, uintptr_t* linkBase) {
    std::vector<uint8_t> f;
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    f.resize(GetFileSize(h, nullptr));
    DWORD got = 0;
    ReadFile(h, f.data(), static_cast<DWORD>(f.size()), &got, nullptr);
    CloseHandle(h);
    if (got != f.size() || f.size() < 0x400) return {};
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(f.data());
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(f.data() + dos->e_lfanew);
    *linkBase = nt->OptionalHeader.ImageBase;
    std::vector<uint8_t> img(nt->OptionalHeader.SizeOfImage);
    memcpy(img.data(), f.data(), nt->OptionalHeader.SizeOfHeaders);
    const auto* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        const size_t n = sec[i].SizeOfRawData < sec[i].Misc.VirtualSize || !sec[i].Misc.VirtualSize ? sec[i].SizeOfRawData : sec[i].Misc.VirtualSize;
        if (sec[i].VirtualAddress + n <= img.size() && sec[i].PointerToRawData + n <= f.size())
            memcpy(img.data() + sec[i].VirtualAddress, f.data() + sec[i].PointerToRawData, n);
    }
    const auto& rd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    const uint32_t delta = static_cast<uint32_t>(newBase - *linkBase);
    for (uint32_t off = rd.VirtualAddress; rd.Size && off < rd.VirtualAddress + rd.Size;) {
        const auto* blk = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(img.data() + off);
        if (blk->SizeOfBlock < 8) break;
        const auto* e = reinterpret_cast<const uint16_t*>(blk + 1);
        for (uint32_t k = 0; k < (blk->SizeOfBlock - 8) / 2; k++)
            if ((e[k] >> 12) == IMAGE_REL_BASED_HIGHLOW) {
                uint32_t v;
                memcpy(&v, img.data() + blk->VirtualAddress + (e[k] & 0xfff), 4);
                v += delta;
                memcpy(img.data() + blk->VirtualAddress + (e[k] & 0xfff), &v, 4);
            }
        off += blk->SizeOfBlock;
    }
    return img;
}

static void testSites() {
    const Site* s = sites();
    for (int i = 0; i < kSiteCount; i++) {
        uint8_t mem[56];
        memcpy(mem, s[i].bytes, s[i].len);
        CHECK(siteMatches(s[i], mem, 0));
        mem[s[i].len - 1] ^= 1;
        CHECK(!siteMatches(s[i], mem, 0));
    }
    // a hooked function starts with push -1; push imm32 (7 bytes, no relative operand), the trampoline copies them
    for (SiteId id : {kLoadHeaderUserData, kReplayRefresh, kChallengeRefresh, kFidCacheUpdate})
        CHECK(s[id].bytes[0] == 0x6a && s[id].bytes[1] == 0xff && s[id].bytes[2] == 0x68 && s[id].relocs[0] == 3 && kHookLen == 7);
    // the table against the exe TMLoader runs, mapped at another base like ASLR does
    wchar_t local[MAX_PATH] = {};
    GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    const std::wstring exe = std::wstring(local) + L"\\TMLoader\\database\\TmForever\\products\\TmForever\\2.12.0\\TmForever.exe";
    uintptr_t link = 0;
    const uintptr_t base = 0x00ab0000;
    std::vector<uint8_t> img = mapImage(exe, base, &link);
    if (img.empty()) {
        printf("note: %ls not found, the code table was not checked against the exe\n", exe.c_str());
        return;
    }
    CHECK(link == 0x00400000);
    const uintptr_t delta = base - link;
    for (int i = 0; i < kSiteCount; i++) {
        const bool ok = siteMatches(s[i], img.data() + (s[i].link - link), delta);
        if (!ok) printf("  site %s differs in the 2.12.0 exe\n", s[i].name);
        CHECK(ok);
        if (s[i].nrelocs) CHECK(!siteMatches(s[i], img.data() + (s[i].link - link), delta + 0x10000)); // relocated dwords really move
    }
    // the data addresses: both method tables hold their GetFullName at +0x98, after relocation
    uint32_t v = 0;
    memcpy(&v, img.data() + (kVtFidsFolder + 0x98 - link), 4);
    CHECK(v == 0x0042a6c0 + delta);
    memcpy(&v, img.data() + (kVtFidsDrive + 0x98 - link), 4);
    CHECK(v == 0x00431aa0 + delta);
}

// Real files: a few maps and replays copied (read only) out of Documents\TrackMania\Tracks into a temp folder. Their
// GBX header chunk tables fit the block limits, the index keeps their header bytes, and a changed copy is a miss.
static void findGbx(const std::wstring& dir, const wchar_t* suffix, std::vector<std::wstring>* out, size_t want, int depth) {
    if (out->size() >= want || depth > 4) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> subs;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) subs.push_back(dir + fd.cFileName + L"\\");
        else {
            const size_t n = wcslen(fd.cFileName), sn = wcslen(suffix);
            if (n > sn && !_wcsicmp(fd.cFileName + n - sn, suffix) && out->size() < want) out->push_back(dir + fd.cFileName);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (const auto& s : subs) findGbx(s, suffix, out, want, depth + 1);
}

// GBX header user data as it is in the file: "GBX", u16 version (6), 4 format bytes, u32 class id, u32 user data size,
// u32 chunk count, the table, the data. Returns the chunk count and table (count + entries) in head.
static bool gbxHead(const std::wstring& p, uint32_t* classId, uint32_t* userSize, std::vector<uint8_t>* head, std::vector<uint8_t>* user) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::vector<uint8_t> b(512 * 1024);
    DWORD got = 0;
    ReadFile(h, b.data(), static_cast<DWORD>(b.size()), &got, nullptr);
    CloseHandle(h);
    uint16_t ver = 0;
    if (got < 21 || memcmp(b.data(), "GBX", 3)) return false;
    memcpy(&ver, b.data() + 3, 2);
    if (ver != 6) return false;
    memcpy(classId, b.data() + 9, 4);
    memcpy(userSize, b.data() + 13, 4);
    if (*userSize < 4 || 17 + *userSize > got) return false;
    user->assign(b.begin() + 17, b.begin() + 17 + *userSize);
    uint32_t count = 0;
    memcpy(&count, user->data(), 4);
    if (count > kMaxChunks || 4 + 8ull * count > *userSize) return false;
    head->assign(user->begin(), user->begin() + 4 + 8 * count);
    return true;
}

static std::wstring documentsTracks() {
    wchar_t docs[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs))) return L"";
    return std::wstring(docs) + L"\\TrackMania\\Tracks\\";
}

static void testRealFiles() {
    const std::wstring tracks = documentsTracks();
    std::vector<std::wstring> src;
    findGbx(tracks, L".Challenge.Gbx", &src, 4, 0);
    const size_t maps = src.size();
    findGbx(tracks, L".Replay.Gbx", &src, maps + 4, 0);
    if (src.empty()) {
        printf("note: no maps or replays under %ls, real-file checks skipped\n", tracks.c_str());
        return;
    }
    const std::wstring dir = tempDir();
    const std::wstring copies = dir + L"Tracks\\";
    CreateDirectoryW(copies.c_str(), nullptr);
    Store st;
    CHECK(st.open(dir + L"headers.bin", 0x4d431494u, nullptr));
    std::vector<std::wstring> paths;
    int n = 0;
    for (const auto& s : src) {
        wchar_t name[32];
        swprintf(name, 32, L"f%d%s", n++, s.size() > 11 && !_wcsicmp(s.c_str() + s.size() - 11, L".Replay.Gbx") ? L".Replay.Gbx" : L".Challenge.Gbx");
        const std::wstring dst = copies + name;
        if (!CopyFileW(s.c_str(), dst.c_str(), TRUE)) continue; // reads the source only
        SetFileAttributesW(dst.c_str(), FILE_ATTRIBUTE_NORMAL);
        uint32_t cls = 0, userSize = 0;
        std::vector<uint8_t> head, user;
        if (!gbxHead(dst, &cls, &userSize, &head, &user)) continue;
        const uint32_t block = blockSize(head.data(), head.size());
        CHECK(block > 0 && block <= userSize); // the chunks the game keeps fit the limits
        const bool knownClass = cls == 0x03043000 || cls == 0x03093000 || cls == 0x24003000 || cls == 0x2403f000 ||
                                cls == 0x2407e000; // the older ids of maps and replays
        if (!knownClass) printf("  %ls: class %08x\n", s.c_str(), cls);
        CHECK(knownClass);
        Stat sa;
        CHECK(statPath(dst.c_str(), &sa) && sa.size == fileSize(s));
        CHECK(indexable(lowerPath(dst), lowerPath(copies)));
        CHECK(st.put(dst, sa, cls, user.data(), static_cast<uint32_t>(user.size())));
        paths.push_back(dst);
    }
    CHECK(!paths.empty());
    st.close();
    CHECK(st.open(dir + L"headers.bin", 0x4d431494u, nullptr) && st.count() == paths.size());
    for (const auto& p : paths) {
        Stat sa;
        uint32_t cls = 0, userSize = 0, gotCls = 0;
        std::vector<uint8_t> head, user;
        std::string data;
        bool noData = false;
        CHECK(statPath(p.c_str(), &sa) && gbxHead(p, &cls, &userSize, &head, &user));
        CHECK(st.lookup(p, sa, &gotCls, &data, &noData) == Store::Look::Hit && gotCls == cls &&
              data == std::string(user.begin(), user.end()));
    }
    // a changed copy (one byte added, a new write time): the game reads it again
    Sleep(20);
    appendBytes(paths[0], "x", 1);
    Stat changed;
    uint32_t cls = 0;
    std::string data;
    bool noData = false;
    CHECK(statPath(paths[0].c_str(), &changed) && st.lookup(paths[0], changed, &cls, &data, &noData) == Store::Look::Changed);
    // a deleted copy: no stat, so the game decides (it drops the info)
    DeleteFileW(paths.back().c_str());
    Stat gone;
    CHECK(!statPath(paths.back().c_str(), &gone));
    st.close();
    removeTree(dir);
}

static void benchTrackIndex() {
    wchar_t on[8] = {};
    if (!GetEnvironmentVariableW(L"HORIZON_BENCH_TRACKINDEX", on, 8) || on[0] != L'1') return;
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    // 1. stat of every .Gbx under Documents\TrackMania\Tracks (what a hit costs besides the index read)
    std::vector<std::wstring> all;
    const std::wstring tracks = documentsTracks();
    findGbx(tracks, L".Gbx", &all, 100000, -10);
    QueryPerformanceCounter(&a);
    size_t ok = 0;
    for (const auto& p : all) {
        Stat s;
        ok += statPath(p.c_str(), &s) ? 1 : 0;
    }
    QueryPerformanceCounter(&b);
    const double statMs = 1000.0 * (b.QuadPart - a.QuadPart) / f.QuadPart;
    printf("bench: stat of %zu files under %ls: %.0f ms (%.1f us a file), %zu ok\n", all.size(), tracks.c_str(), statMs,
           all.empty() ? 0.0 : statMs * 1000.0 / all.size(), ok);
    // 2. an index of 19 000 entries (11 KB each like a map with its thumbnail): open time and lookup time
    const std::wstring dir = tempDir();
    std::vector<uint8_t> blob(11 * 1024, 3);
    blob[0] = 1;
    {
        Store st;
        st.open(dir + L"headers.bin", 1, nullptr);
        for (int i = 0; i < 19000; i++) {
            wchar_t p[96];
            swprintf(p, 96, L"C:\\Docs\\TrackMania\\Tracks\\Challenges\\Downloaded\\map%05d.Challenge.Gbx", i);
            st.put(p, Stat{static_cast<uint64_t>(i), 7}, 0x03043000, blob.data(), static_cast<uint32_t>(blob.size()));
        }
    }
    Store st;
    QueryPerformanceCounter(&a);
    st.open(dir + L"headers.bin", 1, nullptr);
    QueryPerformanceCounter(&b);
    printf("bench: open of an index with %zu entries (%.0f MB): %.0f ms\n", st.count(), st.fileBytes() / 1048576.0,
           1000.0 * (b.QuadPart - a.QuadPart) / f.QuadPart);
    QueryPerformanceCounter(&a);
    size_t hits = 0;
    for (int i = 0; i < 19000; i++) {
        wchar_t p[96];
        swprintf(p, 96, L"C:\\Docs\\TrackMania\\Tracks\\Challenges\\Downloaded\\map%05d.Challenge.Gbx", i);
        uint32_t cls;
        std::string data;
        bool nd;
        hits += st.lookup(p, Stat{static_cast<uint64_t>(i), 7}, &cls, &data, &nd) == Store::Look::Hit ? 1 : 0;
    }
    QueryPerformanceCounter(&b);
    printf("bench: 19000 lookups with data: %.0f ms, %zu hits\n", 1000.0 * (b.QuadPart - a.QuadPart) / f.QuadPart, hits);
    st.close();
    removeTree(dir);
}

// The setting (on by default since 0.4.2): a host.json without the key (new install, or one from 0.4.1) is on, a 0 I
// set stays off, 2 measures, anything else is off. The host reads it as trackIndexSetting() does.
static void testSettingDefault() {
    auto mode = [](const char* json) {
        horizon::SettingsFile f;
        CHECK(f.loadText(json));
        return modeFromSetting(f.getInt("TrackIndex", kSettingDefault));
    };
    CHECK(mode("{}") == 1);
    CHECK(mode(R"({"OnlineFix":1,"bar":1})") == 1);
    CHECK(mode(R"({"TrackIndex":0})") == 0);
    CHECK(mode(R"({"TrackIndex":1})") == 1);
    CHECK(mode(R"({"TrackIndex":2})") == 2);
    CHECK(mode(R"({"TrackIndex":7})") == 0 && mode(R"({"TrackIndex":-1})") == 0);
    // safe mode (Shift at the start) keeps it off whatever the setting says
    CHECK(modeForStart(1, true) == 0 && modeForStart(2, true) == 0 && modeForStart(1, false) == 1 && modeForStart(0, false) == 0);
}

// Files deleted or moved since the last start: dropped at open (with an existence check) and left out of the rewrite;
// at the size limit a put fails and full() says so.
static bool existsInGoneDir(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
static void testStoreGoneAndFull() {
    const std::wstring dir = tempDir();
    const std::wstring file = dir + L"headers.bin";
    const std::wstring keep = dir + L"keep.Replay.Gbx", gone = dir + L"gone-with-a-longer-name.Replay.Gbx";
    for (const std::wstring& f : {keep, gone}) {
        HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    std::vector<uint8_t> blob(64 * 1024, 3);
    uint32_t cls = 0;
    std::string data;
    bool noData = false;
    {
        Store st;
        CHECK(st.open(file, 0x4d431494u, nullptr, &existsInGoneDir));
        CHECK(st.put(keep, Stat{1, 1}, 0x03093000, blob.data(), static_cast<uint32_t>(blob.size())));
        CHECK(st.put(gone, Stat{1, 1}, 0x03093000, blob.data(), static_cast<uint32_t>(blob.size())));
    }
    DeleteFileW(gone.c_str());
    {
        // without the check (as before): both still listed
        Store st;
        CHECK(st.open(file, 0x4d431494u, nullptr) && st.count() == 2);
    }
    {
        // with it: the deleted file's record is dropped and, being half of the file, rewritten away
        Store st;
        st.setLimits(kMaxFile, 32 * 1024);
        std::string log;
        CHECK(st.open(file, 0x4d431494u, &log, &existsInGoneDir) && st.count() == 1);
        CHECK(log.find("1 files no longer there dropped") != std::string::npos && log.find("rewritten") != std::string::npos);
        CHECK(fileSize(file) < 16 + 2 * blob.size());
        CHECK(st.lookup(keep, Stat{1, 1}, &cls, &data, &noData) == Store::Look::Hit && data.size() == blob.size());
        CHECK(st.lookup(gone, Stat{1, 1}, &cls, &data, &noData) == Store::Look::Miss);
    }
    {
        // the size limit: the put fails and full() says so (the host logs it once)
        Store st;
        CHECK(st.open(file, 0x4d431494u, nullptr) && !st.full());
        st.setLimits(fileSize(file) + blob.size() + 1024, 16ull * 1024 * 1024);
        CHECK(st.put(dir + L"a.Replay.Gbx", Stat{2, 2}, 0x03093000, blob.data(), static_cast<uint32_t>(blob.size())) && !st.full());
        CHECK(!st.put(dir + L"b.Replay.Gbx", Stat{2, 2}, 0x03093000, blob.data(), static_cast<uint32_t>(blob.size())) && st.full());
    }
    removeTree(dir);
}

static void run() {
    testSettingDefault();
    testBlockAndPath();
    testDecide();
    testStore();
    testStoreGoneAndFull();
    testSites();
    testRealFiles();
    benchTrackIndex();
}
} // namespace tidx_test

// Search in the game's lists (browsersearch_core.h, browsersearch_sites.h): matching, the list filter with fake data,
// reading the game's objects from fake memory, and the code table against the exes on disk.
namespace bsearch_test {
using namespace horizon::bsearch;

static void testText() {
    // format codes: colours (1..3 hex digits), $$, styles, links with their target
    const std::wstring a = L"$f00Red$oBold $$5 $l[http://x.y]Link$l $123$h[abc]Help";
    CHECK(stripCodes(a.data(), a.size()) == L"RedBold $5 Link Help");
    const std::wstring b = L"$fffA$0g$$$";
    CHECK(stripCodes(b.data(), b.size()) == L"Ag$");                // a 1-digit colour; a $ at the very end is dropped
    const std::wstring c = L"$09BC";
    CHECK(stripCodes(c.data(), c.size()) == L"C");                  // at most 3 digits
    CHECK(foldText(L"$i$sÉcole Über Straße") == L"ecole uber strasse");
    CHECK(foldText(L"ÆØÅ æøå Œ Þ ĳ Łódź Šťúř") == L"aeoa aeoa oe th ij lodz stur");
    CHECK(foldText(L"ΑΒΓ Ж") == L"αβγ ж");                          // other scripts: lower case only
    CHECK(foldText(L"×÷") == L"×÷");
    CHECK(timeText(45120) == L"0:45.12");
    CHECK(timeText(723400) == L"12:03.40");
    CHECK(timeText(0).empty() && timeText(-1).empty());
}

static void testQuery() {
    Query q = parseQuery(L"  A01  $f00Race ");
    CHECK(q.text == L"A01  $f00Race");
    CHECK(q.words.size() == 2 && q.words[0] == L"a01" && q.words[1] == L"race");
    CHECK(parseQuery(L"   ").empty());
    CHECK(parseQuery(L"").empty());
    // AND over fields, a word never spans two fields
    Entry e;
    e.name = L"$o$0f0Ägypten Run";
    e.nickname = L"$i$f00Spe€dy";
    e.login = L"speedy_tm";
    e.map = L"A01-Race";
    e.timeMs = 23450;
    const std::wstring hay = haystackOf(e);
    CHECK(matchFolded(parseQuery(L"agypten"), hay));
    CHECK(matchFolded(parseQuery(L"ÄGYPTEN run"), hay));
    CHECK(matchFolded(parseQuery(L"a01 speedy"), hay));
    CHECK(matchFolded(parseQuery(L"0:23.45"), hay));
    CHECK(matchFolded(parseQuery(L"spe€dy"), hay));
    CHECK(!matchFolded(parseQuery(L"a01 slow"), hay));
    CHECK(!matchFolded(parseQuery(L"runspe"), hay));   // "Run" ends one field, "Spe€dy" starts the next
    CHECK(parseQuery(L"$f00$o").empty());                // codes are not text
    CHECK(matchFolded(parseQuery(L""), hay));
}

static void testFilterList() {
    std::vector<ListItem> items(5);
    items[0].folder = true;                                 // folders never go through the filter
    items[0].e.name = L"Campaign";
    items[1].e.name = L"$fffA01-Race";
    items[1].e.author = L"nadeo";
    items[2].e.name = L"Fun track";
    items[2].e.author = L"someone";
    items[3].e.name = L"A01 hidden";
    items[3].gameKeeps = false;                             // the game hides it itself: stays hidden
    items[4].e.name = L"replay_1";
    items[4].e.map = L"A01-Race";
    items[4].e.nickname = L"Fast";
    const std::vector<size_t> all = filterList(items, parseQuery(L""));
    CHECK(all == (std::vector<size_t>{0, 1, 2, 4}));       // empty search: the game's answer unchanged
    CHECK(filterList(items, parseQuery(L"a01")) == (std::vector<size_t>{0, 1, 4}));
    CHECK(filterList(items, parseQuery(L"a01 fast")) == (std::vector<size_t>{0, 4}));
    CHECK(filterList(items, parseQuery(L"NADEO")) == (std::vector<size_t>{0, 1}));
    CHECK(filterList(items, parseQuery(L"hidden")) == (std::vector<size_t>{0}));
    CHECK(onFromSetting(kSettingDefault) && !onFromSetting(0) && onFromSetting(7));
}

// Fake game memory: one block at 0x10000000, objects laid out by hand.
class FakeMem final : public Mem {
public:
    static constexpr uintptr_t kBase = 0x10000000;
    std::vector<uint8_t> m = std::vector<uint8_t>(0x10000);
    uintptr_t next = kBase + 0x100;
    bool read32(uintptr_t a, uint32_t* out) override { return readBytes(a, 4, out); }
    bool readBytes(uintptr_t a, size_t n, void* out) override {
        if (a < kBase || a + n > kBase + m.size()) return false;
        memcpy(out, m.data() + (a - kBase), n);
        return true;
    }
    void put32(uintptr_t a, uint32_t v) { memcpy(m.data() + (a - kBase), &v, 4); }
    uintptr_t alloc(size_t n) {
        const uintptr_t a = next;
        next += (n + 15) & ~size_t(15);
        return a;
    }
    uintptr_t wide(const std::wstring& s) {
        const uintptr_t a = alloc((s.size() + 1) * 2);
        memcpy(m.data() + (a - kBase), s.c_str(), (s.size() + 1) * 2);
        return a;
    }
    void putWide(uintptr_t at, const std::wstring& s) {
        put32(at, static_cast<uint32_t>(s.size()));
        put32(at + 4, static_cast<uint32_t>(wide(s)));
    }
    void putUtf8(uintptr_t at, const std::string& s) {
        const uintptr_t a = alloc(s.size() + 1);
        memcpy(m.data() + (a - kBase), s.c_str(), s.size() + 1);
        put32(at, static_cast<uint32_t>(s.size()));
        put32(at + 4, static_cast<uint32_t>(a));
    }
};

// A CMwId name table: pool at +4, bucket 0 {count +0xc, items +0x10}; ids 0x40000000 + slot.
struct FakeNames {
    uintptr_t global = 0, table = 0, pool = 0, items = 0;
    uint32_t count = 0, poolUsed = 0;
    void init(FakeMem& f) {
        global = f.alloc(4);
        table = f.alloc(0x20);
        pool = f.alloc(0x400);
        items = f.alloc(0x100);
        f.put32(global, static_cast<uint32_t>(table));
        f.put32(table + 4, static_cast<uint32_t>(pool));
        f.put32(table + 0x10, static_cast<uint32_t>(items));
    }
    uint32_t add(FakeMem& f, const char* s) {
        memcpy(f.m.data() + (pool + poolUsed - FakeMem::kBase), s, strlen(s) + 1);
        f.put32(items + count * 4, poolUsed);
        poolUsed += static_cast<uint32_t>(strlen(s) + 1);
        f.put32(table + 0xc, ++count);
        return 0x40000000u | (count - 1);
    }
};

static void testOrder() {
    // by name: the game's answer, whatever the times
    CHECK(compareEntries(Order::Name, false, false, 1, 500, 100) == 1);
    // folders keep the game's rule (they come first and by name) in both orders
    CHECK(compareEntries(Order::Newest, true, false, -1, 0, 900) == -1);
    CHECK(compareEntries(Order::Newest, false, true, 1, 900, 0) == 1);
    CHECK(compareEntries(Order::Newest, true, true, -1, 100, 900) == -1);
    // newest first, the same time by name, an unknown time last
    CHECK(compareEntries(Order::Newest, false, false, 1, 900, 100) == -1);
    CHECK(compareEntries(Order::Newest, false, false, -1, 100, 900) == 1);
    CHECK(compareEntries(Order::Newest, false, false, -1, 500, 500) == -1);
    CHECK(compareEntries(Order::Newest, false, false, -1, 0, 500) == 1);
    CHECK(orderFromSetting(1) == Order::Newest && orderFromSetting(0) == Order::Name && orderFromSetting(7) == Order::Name);
    // a list sorted with it: folders first by name, then files newest first
    struct F {
        const wchar_t* name;
        bool folder;
        uint64_t t;
    };
    std::vector<F> v = {{L"b.Replay", false, 300}, {L"Zfolder", true, 0}, {L"a.Replay", false, 100}, {L"Afolder", true, 0}, {L"c.Replay", false, 300}};
    std::sort(v.begin(), v.end(), [](const F& a, const F& b) {
        const int n = a.folder != b.folder ? (a.folder ? -1 : 1) : _wcsicmp(a.name, b.name);
        return compareEntries(Order::Newest, a.folder, b.folder, n, a.t, b.t) < 0;
    });
    CHECK(!wcscmp(v[0].name, L"Afolder") && !wcscmp(v[1].name, L"Zfolder") && !wcscmp(v[2].name, L"b.Replay") && !wcscmp(v[3].name, L"c.Replay") &&
          !wcscmp(v[4].name, L"a.Replay"));
}

// The menu's mapping and the bar's place, with the numbers of my layout log (2026-12-17, 2560x1369 window).
static void testBarGeometry() {
    const float navBox[6] = {-0.3906f, -0.0312f, 0.25f, 0.3906f, 0.0312f, 0.0f};    // QuadBgNavBar
    const float headBox[6] = {-0.4531f, -0.0312f, -0.01f, 0.4531f, 0.0312f, 0.0f};  // FrameHeader
    const MenuRect nav = controlRect(0.3594f, 0.6094f, navBox), head = controlRect(0.3594f, 0.6875f, headBox);
    CHECK(nav.x0 < nav.x1 && nav.y0 < nav.y1 && std::fabs(nav.x1 - 0.3594f) < 1e-4f && std::fabs(nav.y0 - 0.547f) < 1e-4f);
    const PixRect np = menuToPixels(nav, 2560, 1369), hp = menuToPixels(head, 2560, 1369);
    // mirrored x: the menu's +x is the window's left; the path row is 820..1820 px, the title row 57..114 px
    CHECK(std::fabs(np.l - 820.0f) < 1.0f && std::fabs(np.r - 1820.0f) < 1.0f);
    CHECK(std::fabs(hp.t - 57.0f) < 1.0f && std::fabs(hp.b - 114.0f) < 1.0f);
    // the game's picker: the window centre is (0, 0), the top left corner (+1, +0.75)
    MenuRect corner;
    corner.x0 = corner.x1 = 1.0f;
    corner.y0 = corner.y1 = 0.75f;
    const PixRect cp = menuToPixels(corner, 2560, 1369);
    CHECK(std::fabs(cp.l) < 0.01f && std::fabs(cp.t) < 0.01f);
    // replays: "Replays" (7 letters) ends at 1017 px, the count starts at 1782 px (my screenshot of that run)
    BarInput in;
    in.header = head;
    in.navBar = nav;
    in.titleChars = 7;
    const BarLayout L = barLayout(in, 2560, 1369);
    CHECK(L.ok && L.buttons == 2);
    CHECK(L.title.l > np.l && L.title.r < np.r && L.title.t >= hp.t && L.title.b <= hp.b);
    CHECK(L.field.l > 1017.0f && L.field.r < L.btnX[0] - L.btnRx);     // after "Replays", before the buttons
    CHECK(L.btnX[1] + L.btnRx < 1782.0f - 20.0f && L.btnRx > L.btnR * 1.3f);                       // the count keeps its place
    CHECK(L.field.t > L.title.t && L.field.b < L.title.b && L.btnR * 2 < L.title.h());
    CHECK(L.field.w() <= L.title.w() * 0.5f + 0.5f);
    // the same menu on a 1280x720 window scales with it; a tiny window gets no bar
    const BarLayout S = barLayout(in, 1280, 720);
    CHECK(S.ok && std::fabs(S.field.w() - L.field.w() * 0.5f) < 1.0f);
    CHECK(!barLayout(in, 320, 200).ok);
    // without the title's text: the field from a quarter of the width
    in.titleChars = 0;
    const BarLayout N = barLayout(in, 2560, 1369);
    CHECK(N.ok && std::fabs(N.field.l - (N.title.l + N.title.w() * 0.24f + N.title.h() * 0.3f)) < 0.5f);

    // tracks (FramePlayChallenge2): "Verfügbare Challenges:" ends at about 1287 px, "151" starts at about 1577 px;
    // the order switch goes to Select all's free slot in the path row (-0.1406, 0.5781), the game's button size
    const float tNavBox[6] = {-0.3281f, -0.0312f, 0.25f, 0.3281f, 0.0312f, 0.0f};
    const float tHeadBox[6] = {-0.2344f, -0.0156f, -0.01f, 0.2344f, 0.0156f, 0.0f};
    const float slotBox[6] = {0, 0, 0, 0.0312f, 0.0312f, 0};
    BarInput t;
    t.navBar = controlRect(0.3594f, 0.6094f, tNavBox);
    t.header = controlRect(0.3594f, 0.6875f, tHeadBox);
    t.titleChars = 22;
    t.startFrac = 0.62f;
    t.slot = true;
    t.slotRect = controlRect(-0.1406f, 0.5781f, slotBox);
    const BarLayout T = barLayout(t, 2560, 1369);
    CHECK(T.ok && T.buttons == 1);
    CHECK(T.field.l > 1287.0f + 10.0f && T.field.r < 1577.0f - 10.0f && T.field.w() >= T.title.h() * 3.5f);
    CHECK(std::fabs(T.title.t - L.title.t) < 0.5f && std::fabs(T.title.b - L.title.b) < 0.5f); // the same title row
    CHECK(std::fabs(T.btnX[0] - 1460.0f) < 1.0f && std::fabs(T.btnY - 157.0f) < 1.0f && std::fabs(T.btnR - 25.1f) < 0.5f &&
          std::fabs(T.btnRx - 35.2f) < 0.5f);
    // a longer title leaves too little room: no bar ('/' stays the game's dialog)
    t.titleChars = 30;
    CHECK(!barLayout(t, 2560, 1369).ok);
    CHECK(visibleLetters(L"$o$fffReplays ", 14) == 7 && visibleLetters(L"Verf\u00fcgbare Challenges:", 22) == 22);
}

// The game's menu font (gamefont_core.h): the table covers Latin-1, and against the file of the game on this PC
// (when it is there) the decoder and every glyph's place and ink width match.
static void testGameFont() {
    using namespace horizon::gamefont;
    size_t n = 0;
    const Glyph* g = glyphs(&n);
    CHECK(n == 188);
    bool all = true;
    for (unsigned cp = 0x21; cp <= 0xff; cp++) {
        if (cp >= 0x7f && cp <= 0xa0) continue;
        if (cp == 0xad) continue;
        bool found = false;
        for (size_t i = 0; i < n; i++) found = found || g[i].cp == cp;
        all = all && found;
    }
    CHECK(all);
    bool inside = true;
    for (size_t i = 0; i < n; i++)
        inside = inside && g[i].x + g[i].w <= kAtlasW && g[i].y + g[i].h <= kAtlasH && g[i].ink + 2 <= g[i].w && g[i].base <= kAscent + 1;
    CHECK(inside);
    const uint8_t abc[3] = {'a', 'b', 'c'};
    CHECK(fnv1a(abc, 3) == 0x1a47e90bu);
    const wchar_t* files[] = {L"C:\\Program Files (x86)\\TmUnitedForever\\GameData\\Menu\\Media\\Font\\United_Textures\\United_00.dds",
                              L"C:\\Program Files (x86)\\TmNationsForever\\GameData\\Menu\\Media\\Font\\United_Textures\\United_00.dds"};
    std::string file;
    for (const wchar_t* f : files)
        if (file.empty()) horizon::readFile(f, file);
    if (file.empty()) {
        std::printf("note  game font: no United_00.dds on this PC, file checks skipped\n");
        return;
    }
    const auto* f = reinterpret_cast<const uint8_t*>(file.data());
    CHECK(file.size() == kAtlasBytes && fnv1a(f, file.size()) == kAtlasFnv && atlasHeaderOk(f, file.size()));
    if (file.size() != kAtlasBytes) return;
    std::vector<uint8_t> a(static_cast<size_t>(kAtlasW) * kAtlasH);
    decodeDxt5Alpha(f + 128, kAtlasW, kAtlasH, a.data());
    bool ink = true;
    for (size_t i = 0; i < n; i++) {
        int x0 = 9999, x1 = -1;
        for (int y = g[i].y; y < g[i].y + g[i].h; y++)
            for (int x = g[i].x; x < g[i].x + g[i].w; x++)
                if (a[static_cast<size_t>(y) * kAtlasW + x] > 30) {
                    x0 = std::min(x0, x);
                    x1 = std::max(x1, x);
                }
        if (x1 < 0 || x1 - x0 + 1 != g[i].ink || x0 != g[i].x + 1) {
            if (ink) std::printf("FAIL  game font: glyph %02x ink %d-%d, table %d+%d\n", g[i].cp, x0, x1, g[i].x + 1, g[i].ink);
            ink = false;
        }
    }
    CHECK(ink);
}

static void testReaders() {
    FakeMem f;
    FakeNames names;
    names.init(f);
    const uint32_t idNadeo = names.add(f, "nadeo"), idStadium = names.add(f, "Stadium"), idUid = names.add(f, "UidA01xyz"),
                   idFrame = names.add(f, kReplayFrameName);
    std::string s;
    CHECK(idName(f, names.global, idNadeo, &s) && s == "nadeo");
    CHECK(idName(f, names.global, idFrame, &s) && s == "FrameViewReplay2");
    CHECK(!idName(f, names.global, 0xffffffffu, &s));               // not a name id
    CHECK(!idName(f, names.global, 0x40000000u | 50, &s));          // past the bucket's count
    CHECK(!idName(f, names.global, 0x40010000u, &s));               // another bucket (count 0)

    // a map info: file, folder flag, name, uid, collection, author
    auto mapInfo = [&](const std::wstring& name, const std::wstring& file, uint32_t uid) {
        const uintptr_t info = f.alloc(0x80), fid = f.alloc(0x80);
        f.put32(info + 0x14, static_cast<uint32_t>(fid));
        f.putWide(fid + 0x74, file);
        f.putWide(info + 0x1c, name);
        f.put32(info + 0x38, uid);
        f.put32(info + 0x3c, idStadium);
        f.put32(info + 0x40, idNadeo);
        return info;
    };
    const uintptr_t map1 = mapInfo(L"$fffA01-$f00Race", L"A01-Race.Challenge.Gbx", idUid);
    Entry e;
    CHECK(readMap(f, names.global, map1, &e));
    CHECK(e.name == L"$fffA01-$f00Race" && e.file == L"A01-Race" && e.author == L"nadeo" && e.collection == L"Stadium");
    CHECK(matchFolded(parseQuery(L"a01 nadeo stadium"), haystackOf(e)));

    // the track list {count, items}: the replay's map name by uid
    const uintptr_t infos = f.alloc(8), arr = f.alloc(8);
    f.put32(infos, 1);
    f.put32(infos + 4, static_cast<uint32_t>(arr));
    f.put32(arr, static_cast<uint32_t>(map1));
    MapNames maps;
    maps.build(f, infos);
    CHECK(maps.size() == 1 && maps.find(idUid) && *maps.find(idUid) == L"$fffA01-$f00Race");
    f.put32(infos, 5000000); // nonsense count: nothing read
    maps.build(f, infos);
    CHECK(maps.size() == 0);
    f.put32(infos, 1);
    maps.build(f, infos);

    // a replay info
    const uintptr_t rep = f.alloc(0x80), rfid = f.alloc(0x80);
    f.put32(rep + 0x14, static_cast<uint32_t>(rfid));
    f.putWide(rfid + 0x74, L"Speedy_A01-Race.Replay.Gbx");
    f.putWide(rep + 0x1c, L"Speedy_A01-Race");
    f.put32(rep + 0x34, idUid);
    f.put32(rep + 0x3c, idNadeo);
    f.put32(rep + 0x40, 23450);
    f.putWide(rep + 0x44, L"$i$f00Spéedy");
    f.putUtf8(rep + 0x4c, "speedy_tm");
    CHECK(readReplay(f, names.global, &maps, rep, &e));
    CHECK(e.name == L"Speedy_A01-Race" && e.file.empty() && e.nickname == L"$i$f00Spéedy" && e.login == L"speedy_tm");
    CHECK(e.map == L"$fffA01-$f00Race" && e.author == L"nadeo" && e.timeMs == 23450);
    CHECK(matchFolded(parseQuery(L"speedy 0:23.45 a01-race"), haystackOf(e)));
    CHECK(matchFolded(parseQuery(L"SPEEDY_TM"), haystackOf(e)));
    CHECK(!matchFolded(parseQuery(L"speedy b02"), haystackOf(e)));
    f.put32(rep + 0x44, 100000); // a broken length: the field is left out, the rest is read
    CHECK(readReplay(f, names.global, &maps, rep, &e) && e.nickname.empty() && e.login == L"speedy_tm");
    f.put32(rep + 0x1c, 100000); // a broken name: not read at all (the hook keeps the game's answer)
    CHECK(!readReplay(f, names.global, &maps, rep, &e));

    // the screen: app -> menus, dialogs, shown menus; main menu frame stack
    const uintptr_t app = f.alloc(0x200), menus = f.alloc(0x800), main = f.alloc(0x100), dialogs = f.alloc(0x80), dmenu = f.alloc(0x100);
    const uintptr_t shown = f.alloc(16), stack = f.alloc(16), frameRep = f.alloc(0x40), frameMap = f.alloc(0x40);
    f.put32(app + 0x194, static_cast<uint32_t>(menus));
    f.put32(app + 0x110, static_cast<uint32_t>(dialogs));
    f.put32(app + 0xc8, 1);
    f.put32(app + 0xcc, static_cast<uint32_t>(shown));
    f.put32(shown, static_cast<uint32_t>(main));
    f.put32(menus + 0x788, static_cast<uint32_t>(main));
    f.put32(dialogs + 0x70, static_cast<uint32_t>(dmenu));
    f.put32(main + 0x98, 2);
    f.put32(main + 0x9c, static_cast<uint32_t>(stack));
    f.put32(stack, static_cast<uint32_t>(frameMap));
    f.put32(stack + 4, static_cast<uint32_t>(frameRep));
    f.put32(frameRep + 0x18, idFrame);
    f.put32(frameMap + 0x18, names.add(f, "FramePlayChallenge2"));
    f.put32(menus + 0x124, static_cast<uint32_t>(frameMap));
    Screen sc;
    CHECK(readScreen(f, app, names.global, &sc));
    CHECK(sc.kind == Kind::Replays && !sc.dialog && sc.mainShown && sc.frameName == "FrameViewReplay2" && sc.menus == menus &&
          sc.dialogs == dialogs);
    f.put32(dmenu + 0xb0, 1); // a dialog of the game in front
    CHECK(readScreen(f, app, names.global, &sc) && sc.dialog && sc.kind == Kind::Replays);
    f.put32(dmenu + 0xb0, 0);
    f.put32(main + 0x98, 1); // back to the track browser
    CHECK(readScreen(f, app, names.global, &sc) && sc.kind == Kind::Maps && sc.frameName == "FramePlayChallenge2");
    // the loading screen: the menu and its frame stay, the list is not on screen
    CHECK(!sc.loading && listShown(sc) == Kind::Maps); // no load progress object yet
    const uintptr_t progress = f.alloc(0x50);
    f.put32(app + 0x70, static_cast<uint32_t>(progress));
    CHECK(readScreen(f, app, names.global, &sc) && !sc.loading && listShown(sc) == Kind::Maps);
    f.put32(progress + 0x2c, 1); // a track started from the list
    CHECK(readScreen(f, app, names.global, &sc) && sc.loading && sc.kind == Kind::Maps && listShown(sc) == Kind::None);
    f.put32(progress + 0x2c, 2); // loaded, the screen still in front
    CHECK(readScreen(f, app, names.global, &sc) && listShown(sc) == Kind::None);
    f.put32(progress + 0x2c, 7); // not a value of the game: the list as before
    CHECK(readScreen(f, app, names.global, &sc) && listShown(sc) == Kind::Maps);
    f.put32(progress + 0x2c, 0); // back in the replay list, the last map still set
    f.put32(app + 0x198, static_cast<uint32_t>(f.alloc(0x40)));
    f.put32(main + 0x98, 2);
    CHECK(readScreen(f, app, names.global, &sc) && listShown(sc) == Kind::Replays);
    f.put32(progress + 0x2c, 1); // a replay or a video export started from there
    CHECK(readScreen(f, app, names.global, &sc) && listShown(sc) == Kind::None);
    f.put32(progress + 0x2c, 0);
    f.put32(main + 0x98, 1);
    f.put32(app + 0xc8, 2); // a second menu on screen
    f.put32(shown + 4, static_cast<uint32_t>(dmenu));
    CHECK(readScreen(f, app, names.global, &sc) && sc.dialog);
    f.put32(shown, static_cast<uint32_t>(dmenu)); // the main menu is not among them (a race, the editor)
    f.put32(app + 0xc8, 1);
    CHECK(readScreen(f, app, names.global, &sc) && !sc.mainShown && sc.kind == Kind::None);
    f.put32(app + 0x194, 0); // no menus yet
    CHECK(!readScreen(f, app, names.global, &sc));
}

static void testSiteTables() {
    size_t nb = 0;
    const Build* b = builds(&nb);
    CHECK(nb == 2);
    for (size_t k = 0; k < nb; k++) {
        const Site* s = b[k].sites;
        for (int i = 0; i < kSiteCount; i++) {
            CHECK(s[i].len > 0 && s[i].len <= sizeof(s[i].bytes) && s[i].nrelocs <= 8 && s[i].link > 0x400000);
            for (uint8_t r = 0; r < s[i].nrelocs; r++) CHECK(s[i].relocs[r] + 4u <= s[i].len);
            uint8_t mem[136];
            memcpy(mem, s[i].bytes, s[i].len);
            CHECK(siteMatches(s[i], mem, 0));
            mem[s[i].len - 1] ^= 1;
            CHECK(!siteMatches(s[i], mem, 0));
        }
        // the hooks: both need 5 bytes of their own at the start
        CHECK(s[kReplayFilter].len >= kHookLen && s[kChallengeFilterThunk].len == kHookLen);
        // the game's replay filter is `fid+0x54 == 0` and nothing else
        const uint8_t replayFilter[15] = {0x8b, 0x4c, 0x24, 0x04, 0x33, 0xc0, 0x39, 0x41, 0x54, 0x0f, 0x94, 0xc0, 0xc2, 0x04, 0x00};
        CHECK(s[kReplayFilter].len == 15 && !memcmp(s[kReplayFilter].bytes, replayFilter, 15));
        // the map thunk jumps to the filter the hook calls
        CHECK(s[kChallengeFilterThunk].bytes[0] == 0xe9);
        CHECK(relTarget(s[kChallengeFilterThunk].link, s[kChallengeFilterThunk].bytes + 1) == s[kChallengeFilter].link);
        // the redraw passes this replay filter to the game's list code (push imm32, relocated)
        bool pushes = false;
        for (size_t o = 0; o + 5 <= s[kReplayRedraw].len; o++)
            if (s[kReplayRedraw].bytes[o] == 0x68 && dwordAt(s[kReplayRedraw], o + 1) == s[kReplayFilter].link) pushes = true;
        CHECK(pushes);
        // the dialog call checked is the one inside the function the fallback calls (its first bytes: push -1, SEH)
        CHECK(s[kAskStringFilterFn].link + s[kAskStringFilterFn].len == s[kAskStringFilter].link);
        CHECK(s[kAskStringFilterFn].bytes[0] == 0x6a && s[kAskStringFilterFn].bytes[1] == 0xff);
        // the prompt text the replay dialog borrows: push imm32 at the start of the AskStringFilter site
        CHECK(s[kAskStringFilter].bytes[0] == 0x68 && s[kAskStringFilter].nrelocs >= 1 && s[kAskStringFilter].relocs[0] == 1);
        // the order switch: the push's operand is the game's comparator, relocated; the call after it is QSort
        CHECK(s[kSortPush].bytes[kSortPushImm - 1] == 0x68 && dwordAt(s[kSortPush], kSortPushImm) == s[kCompareNames].link);
        bool sortReloc = false;
        for (uint8_t r = 0; r < s[kSortPush].nrelocs; r++) sortReloc |= s[kSortPush].relocs[r] == kSortPushImm;
        CHECK(sortReloc && s[kSortPush].bytes[kSortPushImm + 4] == 0xe8);
        // the picker's address: mov eax, [imm32] at +0x22, relocated
        bool pickReloc = false;
        for (uint8_t r = 0; r < s[kMousePosInZone].nrelocs; r++) pickReloc |= s[kMousePosInZone].relocs[r] == kPickerAt;
        CHECK(s[kMousePosInZone].bytes[kPickerAt - 1] == 0xa1 && pickReloc);
        // the name table address sits at +0x28 of the id lookup, relocated
        bool tableReloc = false;
        for (uint8_t r = 0; r < s[kIdName].nrelocs; r++) tableReloc |= s[kIdName].relocs[r] == kIdNameTableAt;
        CHECK(tableReloc);
    }
    // the exes on disk, mapped at another base like ASLR does
    wchar_t local[MAX_PATH] = {}, profile[MAX_PATH] = {};
    GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
    const std::wstring exes[2] = {std::wstring(local) + L"\\TMLoader\\database\\TmForever\\products\\TmForever\\2.12.0\\TmForever.exe",
                                  std::wstring(profile) + L"\\tools\\tm-re\\bin\\tmuf\\TmForever.exe"};
    for (size_t k = 0; k < nb; k++) {
        uintptr_t link = 0;
        const uintptr_t base = 0x00ab0000;
        std::vector<uint8_t> img = tidx_test::mapImage(exes[k], base, &link);
        if (img.empty()) {
            printf("note: %ls not found, the %s search table was not checked against it\n", exes[k].c_str(), b[k].name);
            continue;
        }
        CHECK(link == 0x00400000);
        const uintptr_t delta = base - link;
        for (int i = 0; i < kSiteCount; i++) {
            const Site& s = b[k].sites[i];
            const bool ok = siteMatches(s, img.data() + (s.link - link), delta);
            if (!ok) printf("  search site %s differs in %ls\n", s.name, exes[k].c_str());
            CHECK(ok);
            if (s.nrelocs) CHECK(!siteMatches(s, img.data() + (s.link - link), delta + 0x10000));
        }
        // the other build's table does not fit this exe (the host picks the right one or none)
        const Build& other = b[1 - k];
        bool all = true;
        for (int i = 0; i < kSiteCount && all; i++)
            all = siteMatches(other.sites[i], img.data() + (other.sites[i].link - link), delta);
        CHECK(!all);
        // the prompt is the game's L"Search filter:"
        uint32_t prompt = 0;
        memcpy(&prompt, img.data() + (b[k].sites[kAskStringFilter].link + 1 - link), 4);
        CHECK(prompt - delta > link && prompt - delta - link + 30 < img.size());
        if (prompt - delta > link && prompt - delta - link + 30 < img.size())
            CHECK(!memcmp(img.data() + (prompt - base), L"Search filter:", 30));
        // the folder method tables hold the checked GetFullName functions at +0x98 (relocated)
        uint32_t vf = 0;
        memcpy(&vf, img.data() + (b[k].vtFolder + 0x98 - link), 4);
        CHECK(vf == b[k].sites[kFolderFullName].link + delta);
        memcpy(&vf, img.data() + (b[k].vtDrive + 0x98 - link), 4);
        CHECK(vf == b[k].sites[kDriveFullName].link + delta);
        // the replay list global is the one the redraw passes to the list code
        bool pushesInfos = false;
        for (size_t o = 0; o + 5 <= b[k].sites[kReplayRedraw].len; o++)
            if (b[k].sites[kReplayRedraw].bytes[o] == 0x68 && dwordAt(b[k].sites[kReplayRedraw], o + 1) == b[k].replayInfos) pushesInfos = true;
        CHECK(pushesInfos);
        // the track list global is inside the image's data
        CHECK(b[k].challengeInfos - link < img.size());
    }
}

static void run() {
    testText();
    testQuery();
    testFilterList();
    testOrder();
    testBarGeometry();
    testGameFont();
    testReaders();
    testSiteTables();
}
} // namespace bsearch_test

// The device's Present/Reset slot (src/host/d3dchain.h) on a model of the method table: d3d9's method, our detour
// as d3dhook.cpp has it (re-entry goes on to the slot's first value), TM Vibrant Shaders' table detour (in front of
// what it found, calls on into it; its own re-entry passes through) and a mod that replaces the slot without calling
// on. watchStep is the 500 ms check. Every call must reach each hook in the chain exactly once, and the slot must
// settle (no two hooks taking turns in it). Plain functions: one slot stands for Present and Reset alike.
namespace chainmodel {
using Fn = void (*)();
Fn g_slot = nullptr;
Fn g_hostNext = nullptr, g_hostFirst = nullptr;
Fn g_modNext = nullptr;
int g_d3d9 = 0, g_host = 0, g_mod = 0, g_hostDepth = 0, g_modDepth = 0;
long g_reached = 0, g_reachedBefore = 0;
Fn g_before = nullptr; // the slot at the last check
int g_writes = 0;

void d3d9() { g_d3d9++; }
void d3d9Again() { g_d3d9++; } // the device's own method after a new table (not the first value)
void host() {
    if (g_hostDepth) {
        g_hostFirst();
        return;
    }
    g_hostDepth++;
    g_host++;
    g_reached++;
    g_hostNext();
    g_hostDepth--;
}
void mod() {
    if (g_modDepth) {
        g_modNext();
        return;
    }
    g_modDepth++;
    g_mod++;
    g_modNext();
    g_modDepth--;
}
void replacer() { // a mod that took the slot and calls d3d9 itself (an old wrapper)
    g_mod++;
    d3d9();
}

void reset() {
    g_slot = &d3d9;
    g_hostNext = g_hostFirst = nullptr;
    g_modNext = nullptr;
    g_reached = g_reachedBefore = 0;
    g_before = nullptr;
    g_writes = 0;
}
void hostHook() {
    if (!g_hostFirst) g_hostFirst = g_slot;
    g_hostNext = g_slot;
    g_slot = &host;
    g_writes++;
}
void modHook() {
    g_modNext = g_slot;
    g_slot = &mod;
    g_writes++;
}
// One frame of the game: a call through the slot. Returns d3d9 / host / mod counts as 100s/10s/1s.
int call() {
    g_d3d9 = g_host = g_mod = 0;
    g_slot();
    return g_d3d9 * 100 + g_host * 10 + g_mod;
}
// The 500 ms check: newRule as d3dhook.cpp now, else 0.4.3's (ours in front of anything else).
void watchStep(bool newRule) {
    const bool reached = g_reached != g_reachedBefore;
    g_reachedBefore = g_reached;
    const Fn before = g_before;
    g_before = g_slot;
    if (g_slot == &host) return;
    const d3dchain::Holder h = d3dchain::classify(reinterpret_cast<void*>(g_slot), reinterpret_cast<void*>(&host),
                                                  reinterpret_cast<void*>(g_hostFirst), reinterpret_cast<void*>(before), reached);
    if (!newRule || d3dchain::oursInFront(h)) {
        hostHook();
        g_before = nullptr;
    }
}
} // namespace chainmodel

static void testDeviceChain() {
    using namespace chainmodel;
    using d3dchain::Holder;
    int ours = 0, first = 0, other = 0;
    void* o = &ours;
    void* f = &first;
    void* x = &other;
    CHECK(d3dchain::classify(o, o, f, x, false) == Holder::Ours);
    CHECK(d3dchain::classify(o, o, f, o, true) == Holder::Ours);
    CHECK(d3dchain::classify(f, o, f, o, true) == Holder::TakenOut); // put back: ours in front even while Presents still came
    CHECK(d3dchain::classify(x, o, f, o, true) == Holder::Fresh);    // new since the last check: the next one tells
    CHECK(d3dchain::classify(x, o, f, o, false) == Holder::GoesAround); // and none reached ours: no waiting
    CHECK(d3dchain::classify(x, o, f, x, true) == Holder::CallsUs);
    CHECK(d3dchain::classify(x, o, f, x, false) == Holder::GoesAround);
    CHECK(!d3dchain::oursInFront(Holder::Ours) && !d3dchain::oursInFront(Holder::CallsUs) && !d3dchain::oursInFront(Holder::Fresh));
    CHECK(d3dchain::oursInFront(Holder::TakenOut) && d3dchain::oursInFront(Holder::GoesAround));

    // Host first, then TM Vibrant Shaders in front of ours (my session 2026-12-17 after its fix): left, no fight.
    // The first check after it came still counts Presents from before it (Fresh): the second tells.
    reset();
    hostHook();
    CHECK(call() == 110);
    modHook();
    for (int i = 0; i < 20; i++) {
        CHECK(call() == 111); // a frame, then the check
        watchStep(true);
    }
    CHECK(g_slot == &mod && g_writes == 2);
    // 0.4.3's rule on the same: ours on top again once; still each once (our re-entry goes to the first value).
    watchStep(false);
    CHECK(g_slot == &host && call() == 111);
    watchStep(false);
    CHECK(g_writes == 3); // the mod leaves a hook on top of its own alone: settled

    // The mod first, ours in front of it (the other start-up order): each once, nothing to do.
    reset();
    modHook();
    hostHook();
    for (int i = 0; i < 5; i++) {
        CHECK(call() == 111);
        watchStep(true);
    }
    CHECK(g_slot == &host && g_writes == 2);

    // The table holds d3d9's method again (the slot's first value, as after the failed Resets of my log 20:01):
    // ours in front again at once, even though Presents reached ours in the same half second.
    reset();
    hostHook();
    CHECK(call() == 110);
    g_slot = &d3d9;
    CHECK(call() == 100);
    watchStep(true);
    CHECK(g_slot == &host && call() == 110);

    // A new d3d9 method there that does not call ours: no Present reaches ours in the next half second, ours in front.
    reset();
    hostHook();
    CHECK(call() == 110);
    watchStep(true);
    g_slot = &d3d9Again;
    CHECK(call() == 100);
    watchStep(true); // the call above came after the last check: none reached ours
    CHECK(g_slot == &host && call() == 110);

    // A mod that replaces the slot and calls d3d9 itself: ours in front of it, it keeps running, settled.
    reset();
    hostHook();
    watchStep(true);
    g_slot = &replacer;
    g_writes++;
    CHECK(call() == 101);
    watchStep(true);
    CHECK(g_slot == &host && call() == 111);
    for (int i = 0; i < 5; i++) {
        watchStep(true);
        CHECK(call() == 111);
    }
    CHECK(g_writes == 3);

    // The game not presenting (loading, minimised) with a mod in front of ours that calls ours: ours goes on top
    // of it once, still each once, then settled.
    reset();
    hostHook();
    modHook();
    watchStep(true);
    watchStep(true);
    CHECK(g_slot == &host && call() == 111);
    for (int i = 0; i < 5; i++) {
        watchStep(true);
        CHECK(call() == 111);
    }
    CHECK(g_writes == 3);
}

int main() {
    testForeverVariant();
    testProfile();
    testManifest();
    testHotkeys();
    testSettings();
    testSharedSetup();
    testModulesConfig();
    testJsonRoundTrip();
    testIds();
    testForeverObserve();
    testForeverTracker();
    testForeverRespawns();
    testForeverTrackerEdges();
    testToasts();
    testBridgeLogic();
    testStatsLines();
    testExeIdentification();
    testKeepBindings();
    testSunriseMasterNames();
    testPickNewChallenge();
    testReplaySignatures();
    testReplaySteps();
    testGhostWatch();
    testGhostTables();
    testListTables();
    testGhostDecisions();
    testClickGate();
    testCtrlGate();
    testInputGate();
    testCursorSlotCheck();
    testKeyMsgGate();
    testCpWatch();
    testExitSafeThread();
    testThemes();
    testDeviceChain();
    testMenuLook();
    testClassicAndBackground();
    tidx_test::run();
    bsearch_test::run();
    printf("unit tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
