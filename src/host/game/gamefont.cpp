// The game's list font as an ImGui font (gamefont_atlas.h), one texture on the game's device. Read only: the file in
// the game's install is read, nothing is written there or into the game.
#include "host/game/gamefont.h"

#include <string>

#include "common/util.h"
#include "horizon_ui/gamefont_atlas.h"
#include "host/host.h"
#include "imgui.h"

namespace horizon {
namespace {

ImFontAtlas* g_atlas = nullptr;
ImFont* g_font = nullptr;
uint64_t g_tex = 0;
void* g_texDevice = nullptr;
bool g_tried = false, g_failed = false;

bool build() {
    const std::wstring dir = state().game.installFolder;
    if (dir.empty()) {
        HLOG("browser search: Horizon's font for the search bar (the game's folder is not known)");
        return false;
    }
    const std::wstring path = dir + L"GameData\\Menu\\Media\\Font\\United_Textures\\United_00.dds";
    std::string file;
    if (!readFile(path, file)) {
        HLOG("browser search: Horizon's font for the search bar (no %s)", utf8(path).c_str());
        return false;
    }
    const char* why = "";
    g_atlas = gamefont::buildAtlas(file, &g_font, &why);
    if (!g_atlas) {
        HLOG("browser search: Horizon's font for the search bar (%s: %s)", utf8(path).c_str(), why);
        return false;
    }
    HLOG("browser search: the game's own list font for the search bar (%s)", utf8(path).c_str());
    return true;
}

} // namespace

ImFont* gameListFont() {
    if (!g_tried) {
        g_tried = true;
        g_failed = !build();
    }
    if (g_failed) return nullptr;
    void* dev = gameDevice();
    if (!dev) return nullptr;
    if (dev != g_texDevice || !g_tex) {
        // the first frame, or a new device (Sunrise makes a second one): the texture belongs to the device
        if (g_tex) releaseTexture(g_tex);
        unsigned char* px = nullptr;
        int w = 0, h = 0;
        g_atlas->GetTexDataAsRGBA32(&px, &w, &h);
        g_tex = px ? createTextureRgba(static_cast<uint32_t>(w), static_cast<uint32_t>(h), px) : 0;
        g_texDevice = dev;
        if (!g_tex) {
            HWARN("browser search: no texture for the game's font: Horizon's font for the search bar");
            g_failed = true;
            return nullptr;
        }
        g_atlas->SetTexID(static_cast<ImTextureID>(g_tex));
    }
    return g_font;
}

} // namespace horizon
