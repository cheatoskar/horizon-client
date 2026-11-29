// Nations or United Forever: TMLoader runs TMNF's TmForever build (2.12.0) for both, so the exe does not tell them
// apart. The install does: United has the other environments' packs (Packs\Island.pak, Bay, Coast, ...), Nations
// only Stadium. Under TMLoader the exe sits in TMLoader's database; the game folder is the working folder, and
// products\TmForever\settings.yaml (next to the exe's version folder) says "install: '<game folder>'".
// Pure helpers, used by the host (gameid.cpp) and unit-tested in tests/unit_tests.cpp.
#pragma once

#include <windows.h>

#include <string>

namespace horizon {

// True when <folder>\Packs\ has a pack of an environment other than Stadium.
inline bool unitedPacks(std::wstring folder) {
    if (folder.empty()) return false;
    if (folder.back() != L'\\' && folder.back() != L'/') folder += L'\\';
    for (const wchar_t* pak : {L"Island.pak", L"Bay.pak", L"Coast.pak", L"Alpine.pak", L"Rally.pak", L"Speed.pak"}) {
        const DWORD a = GetFileAttributesW((folder + L"Packs\\" + pak).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) return true;
    }
    return false;
}

// True when <folder>\Packs\Game.pak exists (a TrackMania Forever install).
inline bool foreverInstall(std::wstring folder) {
    if (folder.empty()) return false;
    if (folder.back() != L'\\' && folder.back() != L'/') folder += L'\\';
    const DWORD a = GetFileAttributesW((folder + L"Packs\\Game.pak").c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// The value of "install: '...'" in TMLoader's settings.yaml ("" when there is none).
inline std::string yamlInstallPath(const std::string& yaml) {
    auto trim = [](const std::string& s) {
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
        return s.substr(a, b - a);
    };
    size_t at = 0;
    while (at < yaml.size()) {
        size_t end = yaml.find('\n', at);
        if (end == std::string::npos) end = yaml.size();
        const std::string line = trim(yaml.substr(at, end - at));
        at = end + 1;
        if (line.compare(0, 8, "install:") != 0) continue;
        std::string v = trim(line.substr(8));
        if (v.size() >= 2 && (v[0] == '\'' || v[0] == '"') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
        return v;
    }
    return "";
}

} // namespace horizon
