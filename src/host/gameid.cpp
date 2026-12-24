// Which game runs: the exe is pinned by SHA-256 (and PE timestamp, and file size where given; table and rule in
// exe_known.h). Unknown exe -> host stays off.
#include "host/host.h"

#include "common/util.h"
#include "common/forever_variant.h"
#include "host/exe_known.h"

namespace horizon {

namespace {
std::wstring withSlash(std::wstring f) {
    if (!f.empty() && f.back() != L'\\' && f.back() != L'/') f += L'\\';
    return f;
}

// Forever: which game (Nations or United) and its install folder. The exe's folder, the working folder (TMLoader
// starts its exe there) and TMLoader's settings.yaml install path are tried in this order.
void findVariant(GameIdentity& g) {
    if (!(g.game & HORIZON_GAME_FOREVER)) return;
    std::wstring cands[3];
    cands[0] = withSlash(g.exeFolder);
    wchar_t cwd[MAX_PATH] = L"";
    if (GetCurrentDirectoryW(MAX_PATH, cwd)) cands[1] = withSlash(cwd);
    std::string yaml;
    if (readFile(withSlash(g.exeFolder) + L"..\\settings.yaml", yaml)) {
        std::wstring p = wide(yamlInstallPath(yaml));
        for (wchar_t& c : p)
            if (c == L'/') c = L'\\';
        cands[2] = withSlash(p);
    }
    const char* from[3] = {"exe folder", "working folder", "TMLoader install"};
    for (int i = 0; i < 3; i++) {
        if (cands[i].empty() || !foreverInstall(cands[i])) continue;
        g.installFolder = cands[i];
        const bool united = unitedPacks(cands[i]);
        g.variant = g.game == HORIZON_GAME_TMUF || united ? HORIZON_VARIANT_UNITED : HORIZON_VARIANT_NATIONS;
        g.variantWhy = std::string(from[i]) + " " + utf8(cands[i]) + (united ? ": other environments' packs" : ": Stadium only");
        return;
    }
    g.variant = g.game == HORIZON_GAME_TMUF ? HORIZON_VARIANT_UNITED : HORIZON_VARIANT_NATIONS;
    g.variantWhy = "no install folder found, from the exe";
}
} // namespace

GameIdentity identifyGame(bool testMode) {
    GameIdentity g;
    HMODULE exe = GetModuleHandleW(nullptr);
    g.base = reinterpret_cast<uintptr_t>(exe);
    g.exePath = modulePath(nullptr);
    g.exeFolder = folderOf(g.exePath);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(g.base + dos->e_lfanew);
    g.timestamp = nt->FileHeader.TimeDateStamp;
    if (!sha256File(g.exePath, g.sha256)) {
        g.why = "could not read the exe to check its version";
        return g;
    }
    g.sha256 = untouchedExeHash(g.sha256, &g.largeAddress);
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    const uint64_t size = GetFileAttributesExW(g.exePath.c_str(), GetFileExInfoStandard, &fa)
                              ? (static_cast<uint64_t>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow
                              : 0;
    const std::string name = utf8(g.exePath.substr(g.exeFolder.size()));
    const ExeMatch m = matchExe(g.sha256, g.timestamp, size, name.c_str());
    if (m.exe) {
        g.supported = true;
        g.game = m.exe->game;
        g.name = m.exe->name;
        g.version = m.exe->version;
        findVariant(g);
        return g;
    }
    if (testMode) {
        g.supported = true;
        g.game = 0;
        g.name = "Test program";
        g.version = "test";
        return g;
    }
    g.why = m.why;
    return g;
}

const char* gameStateText(int s) {
    switch (s) {
    case HORIZON_STATE_MAIN_MENU: return "Main menu";
    case HORIZON_STATE_SOLO_RACE: return "Solo race";
    case HORIZON_STATE_END_RACE: return "End of race";
    case HORIZON_STATE_NET_RACE: return "Online race";
    case HORIZON_STATE_EDITOR: return "Editor";
    case HORIZON_STATE_REPLAY: return "Replay";
    case HORIZON_STATE_LOADING: return "Loading";
    default: return "Unknown";
    }
}

} // namespace horizon
