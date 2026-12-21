// TMX Upload - a Horizon Host plugin: offers new replays to uploaders (TM Horizon, the browser extension)
// over the local bridge protocol of the 100% TMX mod: HTTP on 127.0.0.1:27311-27315, /v1/ping, /v1/pair,
// /v1/hello, /v1/next, /v1/file, /v1/result. docs/plugins/tmx-upload.md has the rules and the differences.
//
// Threads
//   game thread   OnEvent, DrawMenu, DrawOverlay, SetEnabled, Init, Shutdown, every host call.
//   bridge thread started by start(): probes the ports, binds, accepts; one short-lived thread per client.
//                 It never calls the host (log lines are queued, settings are written through
//                 run_on_game_thread) and shares state with the game thread under g_mu.
//
// OpenTMF (HZ_OPENTMF, built by sdk/opentmf/plugins/CMakeLists.txt through horizon_on_opentmf.h): the protocol, the
// queue, the rules and the page are the same code. Not built: everything that opens a socket (the bridge's listen
// socket and its client threads, the probe of ports 27311-27315, the look at TM Horizon's handover port) and the switch
// for TM Horizon (bridge_request). OpenTMF has no rule for a plugin that listens on 127.0.0.1 (its PLUGIN-API 4.4 and
// 6.9: "Loopback-Server (TMX Upload): nicht in v1", http_request is https to listed hosts only, no loopback), so the
// page says so instead of starting a server. sdk/opentmf/README.md lists the differences.
#define HORIZON_PLUGIN_BUILD
#define _CRT_RAND_S
#ifndef HZ_OPENTMF
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef HZ_OPENTMF
#include <filesystem>
#include <fstream>
#include <random>
#endif

#include "imgui.h"
#include "horizon_imgui.h"
#include "horizon_plugin.h"
#ifndef HZ_OPENTMF
#include "common/exit_safe_thread.h"
#endif
#include "../client-common/ckui.h" // the theme's colours and buttons

#ifndef HZ_OPENTMF
#pragma comment(lib, "ws2_32.lib")
#else
// No Win32 here: the three secure-CRT calls the code uses, as plain C (`_TRUNCATE` = cut at the buffer's end).
#undef _TRUNCATE
#undef _snprintf_s
#undef _vsnprintf_s
#undef strncpy_s
#define _TRUNCATE 0
#define _snprintf_s(buf, size, trunc, ...) snprintf(buf, size, __VA_ARGS__)
#define _vsnprintf_s(buf, size, trunc, fmt, ap) vsnprintf(buf, size, fmt, ap)
#define strncpy_s(dst, size, src, trunc) snprintf(dst, size, "%s", src)
using DWORD = uint32_t;
#endif

namespace {

constexpr char kVersion[] = "0.1.3";
constexpr char kId[] = "tmx-upload";
constexpr int kBasePort = 27311; // same five ports as the 100% TMX mod and the browser extension
[[maybe_unused]] std::atomic<int> g_basePort{kBasePort}; // only the test hook moves it (a game on this PC may hold 27311)
[[maybe_unused]] constexpr int kPortTries = 5;
constexpr size_t kMaxEntries = 20;
constexpr size_t kMaxResults = 10;
constexpr size_t kMaxTokens = 8;
constexpr double kPairWindow = 180.0;  // seconds an unanswered request (or an Allow nobody collected) stands
constexpr double kDenyCooldown = 60.0; // seconds after "No" before the same app can ask again
constexpr DWORD kSeenMs = 90000;       // a client counts as connected this long after its last request
[[maybe_unused]] constexpr int kMaxConns = 8;
constexpr int kHandoverBase = 27321;   // TM Horizon's GET /v1/uploader (which games it uploads), 27321-27325
constexpr int kHandoverTries = 5;

const HorizonHostApi* g_host = nullptr;
bool g_imgui = false;
bool g_enabled = false;

enum class Mode { Off, Probing, Serving, Passive, NoPort, NoServer }; // NoServer: OpenTMF, no local server for plugins
enum class Pair { Idle, Asked, Approved };
enum Client { kClientHorizon = 0, kClientExtension = 1, kClientOther = 2, kClientCount = 3 };

struct Entry {
    std::string id, path, fileName, mapName, site;
    int timeMs = 0;
    bool verified = false;
    bool queued = false;  // waiting for an uploader's /v1/result
    bool offered = false; // handed out by /v1/next at least once
    bool tmxCopy = false;
    int finishSerial = 0;
};

struct ResultRec {
    time_t at = 0;
    std::string map, detail, link;
    int timeMs = 0;
    bool ok = false;
};

// Everything below is guarded by g_mu.
std::mutex g_mu;
Mode g_mode = Mode::Off;
int g_port = 0;
int g_foreignPort = 0;
std::vector<std::string> g_tokens;
Pair g_pair = Pair::Idle;
double g_pairAt = 0;
int g_pairWho = kClientOther;
double g_denyUntil = 0;
std::deque<Entry> g_entries; // newest first
std::deque<ResultRec> g_results; // newest first
DWORD g_seen[kClientCount] = {0, 0, 0};
std::string g_mapUid, g_mapName;
bool g_haveFinish = false;
int g_finishMs = -1;
int g_finishSerial = 0;
unsigned long long g_counter = 0;
std::string g_tag;
std::string g_site = "tmnf";
std::string g_note;
std::vector<std::string> g_logq;

std::atomic<bool> g_running{false};
std::atomic<DWORD> g_recheckMs{30000};
#ifndef HZ_OPENTMF
horizon::ExitSafeThread g_thread; // TmForever ends with ExitProcess, Shutdown (join) never runs there
HANDLE g_stop = nullptr;
std::mutex g_connMu;
#endif

// TM Horizon's upload switch for this game, read from its handover endpoint every few seconds (also while this
// module is switched off). Unknown: TM Horizon does not run (or is older than 0.5.7 with every switch off).
enum HorizonSwitch { kHzUnknown = -1, kHzOff = 0, kHzOn = 1 };
std::atomic<int> g_horizon{kHzUnknown};
[[maybe_unused]] std::atomic<int> g_hzBase{kHandoverBase};
[[maybe_unused]] std::atomic<int> g_hzTries{kHandoverTries};
std::atomic<DWORD> g_hzEveryMs{5000};
#ifndef HZ_OPENTMF
std::atomic<bool> g_hzRunning{false};
horizon::ExitSafeThread g_hzThread;
HANDLE g_hzWake = nullptr;
#endif

// Switching this module off switches TM Horizon's upload for this game off too (0.1.3). The module tells TM Horizon over
// the host's paired bridge (bridge_request, POST /v1/upload/switch, the key TM Horizon handed out after Allow), only when
// TM Horizon's handover answer says it understands it ("gameSwitch", TM Horizon 0.5.8). Switching the module on again
// asks TM Horizon to undo it; TM Horizon only does that for a switch the game turned off. While the module is off the
// host drops bridge answers, so the handover answer (next look, 5 s) tells whether the switch-off arrived.
enum SyncWant { kSyncNone = 0, kSyncOff = 1, kSyncOn = 2 };
constexpr int kSyncTries = 3;          // sends per switch, kSyncEveryMs apart while TM Horizon still says otherwise
[[maybe_unused]] constexpr DWORD kSyncEveryMs = 10000;
std::atomic<bool> g_hzCanSwitch{false}; // the last handover answer had "gameSwitch"
std::atomic<int> g_syncWant{kSyncNone}; // written on the game thread, read by the handover thread
int g_syncTries = 0;                    // game thread
[[maybe_unused]] DWORD g_syncAt = 0; // only the TM Horizon switch uses these two (not built on OpenTMF)
[[maybe_unused]] int g_syncSerial = 0;
bool g_syncDone = false;                // the last switch-off reached TM Horizon (page note)

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

#ifdef HZ_OPENTMF
DWORD tickMs() { return static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
#else
DWORD tickMs() { return GetTickCount(); }
#endif

// ---------------------------------------------------------------- small helpers ---------------
void qlog(const char* fmt, ...) {
    char buf[600];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_logq.size() < 200) g_logq.push_back(buf);
}

void flushLog() { // game thread
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        lines.swap(g_logq);
    }
    if (!g_host || !g_host->log) return;
    for (const std::string& l : lines) g_host->log(g_host->plugin, HORIZON_LOG_INFO, "%s", l.c_str());
}

#ifdef HZ_OPENTMF
// UTF-8 paths through std::filesystem (same on Windows, Linux and Android)
bool fileExists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::u8path(path), ec);
}

FILE* openRead(const std::string& path) {
#ifdef _WIN32
    return _wfopen(std::filesystem::u8path(path).c_str(), L"rb");
#else
    return fopen(path.c_str(), "rb");
#endif
}
#else
std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &out[0], n);
    return out;
}

bool fileExists(const std::string& path) {
    const DWORD a = GetFileAttributesW(widen(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

FILE* openRead(const std::string& path) { return _wfopen(widen(path).c_str(), L"rb"); }
#endif

bool readFile(const std::string& path, std::string& out, size_t limit = static_cast<size_t>(64) << 20) {
    FILE* f = openRead(path);
    if (!f) return false;
    out.clear();
    char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        out.append(buf, n);
        if (out.size() > limit) break;
    }
    fclose(f);
    return true;
}

// The map's UID sits in the replay's header as plain text.
bool fileMentions(const std::string& path, const std::string& uid) {
    if (uid.empty()) return false;
    FILE* f = openRead(path);
    if (!f) return false;
    std::string head(64 * 1024, '\0');
    const size_t n = fread(&head[0], 1, head.size(), f);
    fclose(f);
    head.resize(n);
    return head.find(uid) != std::string::npos;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

bool endsWithNoCase(const std::string& s, const char* suffix) {
    const std::string a = lower(s), b = lower(suffix);
    return a.size() >= b.size() && a.compare(a.size() - b.size(), b.size(), b) == 0;
}

std::string baseName(const std::string& p) {
    const size_t at = p.find_last_of("\\/");
    return at == std::string::npos ? p : p.substr(at + 1);
}

std::string randomHex(int digits) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    for (int i = 0; i < digits; i++) {
        unsigned int v = 0;
#ifdef HZ_OPENTMF
        static std::random_device rd;
        v = rd();
#else
        if (rand_s(&v) != 0) v = static_cast<unsigned int>(tickMs()) + static_cast<unsigned int>(i);
#endif
        out.push_back(kHex[v & 0xF]);
    }
    return out;
}

std::string jsonQuote(const std::string& s) {
    std::string out = "\"";
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char b[8];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "\\u%04x", c);
            out += b;
        } else out.push_back(ch);
    }
    return out + "\"";
}

// Flat JSON reading: enough for {"id":"..","ok":true,"detail":"..","link":".."}.
bool jsonValuePos(const std::string& s, const char* key, size_t& pos) {
    const std::string pat = std::string("\"") + key + "\"";
    size_t at = 0;
    while ((at = s.find(pat, at)) != std::string::npos) {
        size_t p = at + pat.size();
        while (p < s.size() && isspace(static_cast<unsigned char>(s[p]))) p++;
        if (p < s.size() && s[p] == ':') {
            p++;
            while (p < s.size() && isspace(static_cast<unsigned char>(s[p]))) p++;
            pos = p;
            return true;
        }
        at += pat.size();
    }
    return false;
}

void appendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) out.push_back(static_cast<char>(cp));
    else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string jsonString(const std::string& s, const char* key) {
    size_t p;
    if (!jsonValuePos(s, key, p) || p >= s.size() || s[p] != '"') return "";
    std::string out;
    for (p++; p < s.size() && s[p] != '"'; p++) {
        if (s[p] != '\\' || p + 1 >= s.size()) {
            out.push_back(s[p]);
            continue;
        }
        const char e = s[++p];
        if (e == 'n') out.push_back('\n');
        else if (e == 't') out.push_back('\t');
        else if (e == 'r') out.push_back('\r');
        else if (e == 'u' && p + 4 < s.size()) {
            appendUtf8(out, static_cast<unsigned>(strtoul(s.substr(p + 1, 4).c_str(), nullptr, 16)));
            p += 4;
        } else out.push_back(e);
    }
    return out;
}

bool jsonBool(const std::string& s, const char* key) {
    size_t p;
    return jsonValuePos(s, key, p) && s.compare(p, 4, "true") == 0;
}

std::string percentDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out.push_back(static_cast<char>(strtoul(s.substr(i + 1, 2).c_str(), nullptr, 16)));
            i += 2;
        } else if (s[i] == '+') out.push_back(' ');
        else out.push_back(s[i]);
    }
    return out;
}

std::string queryValue(const std::string& query, const std::string& key) {
    size_t at = 0;
    while (at < query.size()) {
        const size_t end = query.find('&', at);
        const std::string pair = query.substr(at, end == std::string::npos ? std::string::npos : end - at);
        const size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) return percentDecode(pair.substr(eq + 1));
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return "";
}

std::string timeText(int ms) {
    if (ms <= 0) return "";
    char b[32];
    _snprintf_s(b, sizeof(b), _TRUNCATE, "%d:%02d.%02d", ms / 60000, (ms / 1000) % 60, (ms % 1000) / 10);
    return b;
}

const char* clientName(int c) {
    return c == kClientHorizon ? "TM Horizon" : c == kClientExtension ? "browser extension" : "another app";
}

// Who is asking: the browser extension sends an extension Origin, TM Horizon's HTTP client (ureq) a user agent.
int classify(const std::string& origin, const std::string& ua) {
    const std::string o = lower(origin), u = lower(ua);
    if (o.rfind("chrome-extension://", 0) == 0 || o.rfind("moz-extension://", 0) == 0 || o.rfind("safari-web-extension://", 0) == 0)
        return kClientExtension;
    if (u.find("ureq") != std::string::npos || u.find("horizon") != std::string::npos || u.find("tauri") != std::string::npos)
        return kClientHorizon;
    return kClientOther;
}

// ---------------------------------------------------------------- state (call with g_mu held) ----
void lapsePair(double now) {
    if ((g_pair == Pair::Asked || g_pair == Pair::Approved) && now - g_pairAt > kPairWindow) g_pair = Pair::Idle;
}

std::string joinTokens() {
    std::string s;
    for (const std::string& t : g_tokens) s += (s.empty() ? "" : ",") + t;
    return s;
}

bool hasToken(const std::string& key) {
    if (key.empty()) return false;
    for (const std::string& t : g_tokens)
        if (t == key) return true;
    return false;
}

std::string newId() { return std::to_string(++g_counter) + "-" + g_tag; }

void setNote(const std::string& n) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_note = n;
}

// The browser extension asked within the last 90 s: it may take replays even when TM Horizon does not.
bool seenLately(DWORD at) { return at != 0 && (tickMs() | 1) - at < kSeenMs; } // `at` has its low bit set (never 0)
bool extensionSeen() { return seenLately(g_seen[kClientExtension]); }

// TM Horizon has upload switched off for this game and no other uploader is around: nothing is queued or offered.
bool horizonBlocks() { return g_horizon.load() == kHzOff && !extensionSeen(); }

#ifndef HZ_OPENTMF
// The exchange TM Horizon names in "sites" for a site code (same table as the launcher's site_host).
const char* exchangeHost(const std::string& code) {
    return code == "tmn" ? "nations.tm-exchange.com" : code == "tms" ? "sunrise.tm-exchange.com" : code == "tmo" ? "original.tm-exchange.com"
           : code == "tmuf" ? "tmuf.exchange" : "tmnf.exchange";
}
#endif

// ---------------------------------------------------------------- settings (game thread) -----
void HORIZON_CALL saveTokensCb(void*) {
    if (!g_host) return;
    std::string joined;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        joined = joinTokens();
    }
    g_host->set_string(g_host->plugin, "Tokens", joined.c_str());
}

void loadTokens() {
    char buf[1024] = "";
    g_host->get_string(g_host->plugin, "Tokens", "", buf, sizeof(buf));
    std::lock_guard<std::mutex> lk(g_mu);
    g_tokens.clear();
    std::string cur;
    for (const char* p = buf;; p++) {
        if (*p == ',' || *p == 0) {
            if (cur.size() >= 16 && g_tokens.size() < kMaxTokens) g_tokens.push_back(cur);
            cur.clear();
            if (!*p) break;
        } else cur.push_back(*p);
    }
}

// ---------------------------------------------------------------- the HTTP bridge --------------
struct Req {
    std::string method, path, query, key, host, origin, ua, body;
};
struct Resp {
    int status = 200;
    std::string type = "application/json";
    std::string body;
};

Resp jsonResp(int status, const std::string& body) {
    Resp r;
    r.status = status;
    r.body = body;
    return r;
}

#ifndef HZ_OPENTMF
std::string httpText(const Resp& r) {
    const char* reason = r.status == 200 ? "OK" : r.status == 400 ? "Bad Request" : r.status == 401 ? "Unauthorized"
                         : r.status == 403 ? "Forbidden" : r.status == 404 ? "Not Found" : "Error";
    std::string head = "HTTP/1.1 " + std::to_string(r.status) + " " + reason + "\r\n";
    head += "Content-Type: " + r.type + "\r\n";
    head += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
    // No Access-Control-Allow-Origin, like the mod: the extension reaches us through a host permission, a
    // web page in a tab has no business reading this.
    head += "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    return head + r.body;
}
#endif

std::string describe(const Entry& e) {
    return std::string("{\"id\":") + jsonQuote(e.id) + ",\"site\":" + jsonQuote(e.site) + ",\"trackId\":0,\"mapName\":" +
           jsonQuote(e.mapName) + ",\"fileName\":" + jsonQuote(e.fileName) + ",\"timeMs\":" + std::to_string(e.timeMs > 0 ? e.timeMs : 0) +
           ",\"verified\":" + (e.verified ? "true" : "false") + "}";
}

Resp handle(const Req& rq) {
    const int who = classify(rq.origin, rq.ua);
    if (rq.method == "GET" && rq.path == "/v1/ping")
        return jsonResp(200, std::string("{\"ok\":true,\"mod\":") + jsonQuote(std::string("horizon-tmx-upload ") + kVersion) +
                                 ",\"bridge\":\"horizon-host\"}");

    if (rq.method == "POST" && rq.path == "/v1/pair") {
        std::lock_guard<std::mutex> lk(g_mu);
        const double now = nowSeconds();
        lapsePair(now);
        if (g_pair == Pair::Approved) {
            const std::string token = randomHex(32);
            g_tokens.push_back(token);
            while (g_tokens.size() > kMaxTokens) g_tokens.erase(g_tokens.begin());
            g_pair = Pair::Idle;
            g_logq.push_back(std::string("pairing: handed a key to ") + clientName(g_pairWho));
            if (g_host && g_host->run_on_game_thread) g_host->run_on_game_thread(g_host->plugin, saveTokensCb, nullptr);
            return jsonResp(200, std::string("{\"ok\":true,\"key\":") + jsonQuote(token) + "}");
        }
        if (now < g_denyUntil) return jsonResp(200, "{\"ok\":false,\"status\":\"denied\"}");
        if (g_pair != Pair::Asked) {
            g_pair = Pair::Asked;
            g_pairWho = who;
            g_logq.push_back(std::string("pairing: ") + clientName(who) + " asks to upload replays");
        }
        g_pairAt = now; // a client that keeps asking keeps the prompt alive, like the mod
        return jsonResp(200, "{\"ok\":false,\"status\":\"pending\"}");
    }

    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!hasToken(rq.key))
            return jsonResp(401, "{\"ok\":false,\"error\":\"pair this app first: allow it in the game\"}");
        g_seen[who] = tickMs() | 1; // never 0
    }

    if (rq.method == "GET" && rq.path == "/v1/hello") {
        std::string site;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            site = g_site;
        }
        // "linked" is the 100% TMX account link of the mod; there is none here, so the answer is yes.
        return jsonResp(200, std::string("{\"ok\":true,\"mod\":") + jsonQuote(std::string("horizon-tmx-upload ") + kVersion) +
                                 ",\"game\":" + jsonQuote(site) + ",\"linked\":true}");
    }

    if (rq.method == "GET" && rq.path == "/v1/next") {
        int wait = atoi(queryValue(rq.query, "wait").c_str());
        wait = std::max(0, std::min(wait, 55));
        const double deadline = nowSeconds() + wait;
        for (;;) {
            {
                std::lock_guard<std::mutex> lk(g_mu);
                // TM Horizon with this game switched off would only answer "off": it is not offered anything.
                const bool skip = who == kClientHorizon && g_horizon.load() == kHzOff;
                for (Entry& e : g_entries) { // newest first
                    if (skip) break;
                    if (!e.queued) continue;
                    e.offered = true;
                    return jsonResp(200, "{\"ok\":true,\"upload\":" + describe(e) + "}");
                }
            }
            if (!g_running || nowSeconds() >= deadline) break;
#ifdef HZ_OPENTMF
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
#else
            if (WaitForSingleObject(g_stop, 200) == WAIT_OBJECT_0) break;
#endif
        }
        return jsonResp(200, "{\"ok\":true,\"upload\":null}");
    }

    if (rq.method == "GET" && rq.path == "/v1/file") {
        const std::string id = queryValue(rq.query, "id");
        std::string file;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (const Entry& e : g_entries)
                if (e.queued && e.id == id) {
                    file = e.path;
                    break;
                }
        }
        if (file.empty()) return jsonResp(404, "{\"ok\":false,\"error\":\"no such replay\"}");
        Resp r;
        if (!readFile(file, r.body) || r.body.empty()) return jsonResp(404, "{\"ok\":false,\"error\":\"the file has gone\"}");
        r.type = "application/octet-stream";
        return r;
    }

    if (rq.method == "POST" && rq.path == "/v1/result") {
        const std::string id = jsonString(rq.body, "id");
        const bool ok = jsonBool(rq.body, "ok");
        const std::string detail = jsonString(rq.body, "detail");
        std::string link = jsonString(rq.body, "link");
        if (link.empty()) link = jsonString(rq.body, "url");
        std::lock_guard<std::mutex> lk(g_mu);
        for (Entry& e : g_entries) {
            if (!e.queued || e.id != id) continue;
            e.queued = false;
            ResultRec r;
            r.at = time(nullptr);
            r.map = e.mapName;
            r.timeMs = e.timeMs;
            r.ok = ok;
            r.detail = !detail.empty() ? detail : (ok ? "Uploaded" : "Refused");
            r.link = link;
            g_results.push_front(r);
            while (g_results.size() > kMaxResults) g_results.pop_back();
            g_logq.push_back(std::string("result: ") + (ok ? "ok" : "not ok") + " - " + r.detail + " (" + e.fileName + ")");
            return jsonResp(200, "{\"ok\":true}");
        }
        return jsonResp(404, "{\"ok\":false,\"error\":\"no such replay\"}");
    }

    return jsonResp(404, "{\"ok\":false,\"error\":\"unknown request\"}");
}

#ifndef HZ_OPENTMF // ---- sockets: the bridge's listen socket, its client threads, the port probe
struct Conn {
    SOCKET s = INVALID_SOCKET;
    std::atomic<bool> done{false};
    std::thread t;
};

void serveClient(SOCKET client) {
    DWORD timeout = 15000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

    std::string request;
    char buffer[4096];
    size_t headerEnd = std::string::npos;
    while (request.size() < 32 * 1024) {
        const int got = recv(client, buffer, sizeof(buffer), 0);
        if (got <= 0) break;
        request.append(buffer, static_cast<size_t>(got));
        headerEnd = request.find("\r\n\r\n");
        if (headerEnd != std::string::npos) break;
    }
    if (headerEnd == std::string::npos) return;

    const std::string head = request.substr(0, headerEnd);
    Req rq;
    rq.body = request.substr(headerEnd + 4);
    const size_t sp1 = head.find(' ');
    const size_t sp2 = head.find(' ', sp1 + 1);
    std::string target;
    if (sp1 != std::string::npos && sp2 != std::string::npos) {
        rq.method = head.substr(0, sp1);
        target = head.substr(sp1 + 1, sp2 - sp1 - 1);
    }
    size_t contentLength = 0;
    size_t at = head.find("\r\n");
    while (at != std::string::npos) {
        const size_t end = head.find("\r\n", at + 2);
        const std::string line = head.substr(at + 2, end == std::string::npos ? std::string::npos : end - at - 2);
        const size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string name = lower(line.substr(0, colon));
            std::string value = line.substr(colon + 1);
            while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
            if (name == "x-tmx-key") rq.key = value;
            else if (name == "host") rq.host = value;
            else if (name == "origin") rq.origin = value;
            else if (name == "user-agent") rq.ua = value;
            else if (name == "content-length") contentLength = static_cast<size_t>(atoi(value.c_str()));
        }
        at = end;
    }
    while (rq.body.size() < contentLength && rq.body.size() < 1024 * 1024) {
        const int got = recv(client, buffer, sizeof(buffer), 0);
        if (got <= 0) break;
        rq.body.append(buffer, static_cast<size_t>(got));
    }
    const size_t mark = target.find('?');
    rq.path = mark == std::string::npos ? target : target.substr(0, mark);
    rq.query = mark == std::string::npos ? "" : target.substr(mark + 1);

    // A web page can rebind its own domain to 127.0.0.1 and read our answers; such a request still carries the
    // page's domain in Host (same check as the mod).
    const std::string host = lower(rq.host);
    const bool localHost = host.rfind("127.0.0.1:", 0) == 0 || host.rfind("localhost:", 0) == 0 || host == "127.0.0.1" || host == "localhost";
    const Resp resp = localHost ? handle(rq) : jsonResp(403, "{\"ok\":false,\"error\":\"only the extension may talk to the mod\"}");
    const std::string answer = httpText(resp);
    size_t sent = 0;
    while (sent < answer.size()) {
        const int wrote = send(client, answer.data() + sent, static_cast<int>(answer.size() - sent), 0);
        if (wrote <= 0) break;
        sent += static_cast<size_t>(wrote);
    }
    shutdown(client, SD_BOTH);
}

void connMain(Conn* c) {
    serveClient(c->s);
    {
        std::lock_guard<std::mutex> lk(g_connMu);
        closesocket(c->s);
        c->s = INVALID_SOCKET;
    }
    c->done = true;
}

// GET /v1/ping on one port: does a bridge (the mod's, or anything answering like one) live there?
bool pingPort(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(static_cast<u_short>(port));
    connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    fd_set w;
    FD_ZERO(&w);
    FD_SET(s, &w);
    fd_set ex;
    FD_ZERO(&ex);
    FD_SET(s, &ex);
    timeval tv = {0, 500000};
    const int n = select(0, nullptr, &w, &ex, &tv);
    if (n <= 0 || !FD_ISSET(s, &w)) {
        closesocket(s);
        return false;
    }
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    DWORD to = 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    const std::string req = "GET /v1/ping HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\nUser-Agent: horizon-tmx-upload\r\nConnection: close\r\n\r\n";
    send(s, req.data(), static_cast<int>(req.size()), 0);
    std::string answer;
    char buf[1024];
    while (answer.size() < 4096) {
        const int got = recv(s, buf, sizeof(buf), 0);
        if (got <= 0) break;
        answer.append(buf, static_cast<size_t>(got));
    }
    closesocket(s);
    std::string compact;
    for (char c : answer)
        if (c != ' ') compact.push_back(c);
    return compact.rfind("HTTP/1.1200", 0) == 0 && compact.find("\"ok\":true") != std::string::npos && compact.find("\"mod\"") != std::string::npos;
}

int probeForeign() {
    for (int i = 0; i < kPortTries && g_running; i++)
        if (pingPort(g_basePort + i)) return g_basePort + i;
    return 0;
}

SOCKET bindFirst(int& port) {
    for (int i = 0; i < kPortTries; i++) {
        SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (l == INVALID_SOCKET) return INVALID_SOCKET;
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // loopback only: this hands out files from the player's disk
        a.sin_port = htons(static_cast<u_short>(g_basePort + i));
        if (bind(l, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && listen(l, 4) == 0) {
            port = g_basePort + i;
            return l;
        }
        closesocket(l);
    }
    return INVALID_SOCKET;
}
#endif

void setMode(Mode m, int port, int foreign) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mode = m;
    g_port = port;
    g_foreignPort = foreign;
}

#ifndef HZ_OPENTMF
void serveLoop(SOCKET l) {
    std::list<std::unique_ptr<Conn>> conns;
    auto reap = [&conns]() {
        for (auto it = conns.begin(); it != conns.end();) {
            if ((*it)->done) {
                (*it)->t.join();
                it = conns.erase(it);
            } else ++it;
        }
    };
    while (g_running) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(l, &rs);
        timeval tv = {0, 200000};
        const int n = select(0, &rs, nullptr, nullptr, &tv);
        reap();
        if (n == SOCKET_ERROR) break;
        if (n == 0) continue;
        SOCKET c = accept(l, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        if (static_cast<int>(conns.size()) >= kMaxConns) {
            closesocket(c);
            continue;
        }
        std::unique_ptr<Conn> cn(new Conn());
        cn->s = c;
        Conn* raw = cn.get();
        conns.push_back(std::move(cn));
        raw->t = std::thread(connMain, raw);
    }
    {
        std::lock_guard<std::mutex> lk(g_connMu);
        for (auto& c : conns)
            if (c->s != INVALID_SOCKET) shutdown(c->s, SD_BOTH); // wakes a blocked recv
    }
    for (auto& c : conns) c->t.join();
}

bool waitStop(DWORD ms) { return WaitForSingleObject(g_stop, ms) == WAIT_OBJECT_0; }

void supervisor() {
    WSADATA wsa = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        qlog("bridge: winsock would not start");
        setMode(Mode::NoPort, 0, 0);
        return;
    }
    int lastForeign = 0;
    bool first = true;
    while (g_running) {
        if (first) setMode(Mode::Probing, 0, 0); // later checks keep showing the old state while they run
        first = false;
        const int foreign = probeForeign();
        if (!g_running) break;
        if (foreign) {
            if (foreign != lastForeign) qlog("bridge: another mod answers on port %d, staying passive", foreign);
            lastForeign = foreign;
            setMode(Mode::Passive, 0, foreign);
            if (waitStop(g_recheckMs)) break;
            continue;
        }
        lastForeign = 0;
        int port = 0;
        SOCKET l = bindFirst(port);
        if (l == INVALID_SOCKET) {
            qlog("bridge: no free port in %d..%d", g_basePort.load(), g_basePort + kPortTries - 1);
            setMode(Mode::NoPort, 0, 0);
            if (waitStop(g_recheckMs)) break;
            continue;
        }
        qlog("bridge: listening on 127.0.0.1:%d", port);
        setMode(Mode::Serving, port, 0);
        serveLoop(l);
        closesocket(l);
        qlog("bridge: stopped");
        if (g_running && waitStop(1000)) break;
    }
    setMode(Mode::Off, 0, 0);
    WSACleanup();
}

// GET /v1/uploader of TM Horizon on one port. -1: nothing answers like TM Horizon there, else kHzOff / kHzOn for
// `host` (the exchange of this game in its "sites" list). `canSwitch`: the answer has "gameSwitch" (1 or more).
int askHorizon(int port, const std::string& host, bool* canSwitch) {
    *canSwitch = false;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return -1;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(static_cast<u_short>(port));
    connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    fd_set w;
    FD_ZERO(&w);
    FD_SET(s, &w);
    fd_set ex;
    FD_ZERO(&ex);
    FD_SET(s, &ex);
    timeval tv = {0, 300000};
    if (select(0, nullptr, &w, &ex, &tv) <= 0 || !FD_ISSET(s, &w)) {
        closesocket(s);
        return -1;
    }
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    DWORD to = 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    const std::string req = "GET /v1/uploader HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\nUser-Agent: horizon-tmx-upload\r\nConnection: close\r\n\r\n";
    send(s, req.data(), static_cast<int>(req.size()), 0);
    std::string answer;
    char buf[2048];
    while (answer.size() < 16384) {
        const int got = recv(s, buf, sizeof(buf), 0);
        if (got <= 0) break;
        answer.append(buf, static_cast<size_t>(got));
    }
    closesocket(s);
    std::string c;
    for (char ch : answer)
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') c.push_back(ch);
    if (c.rfind("HTTP/1.1200", 0) != 0 || c.find("\"app\":\"tm-horizon\"") == std::string::npos) return -1;
    const size_t gs = c.find("\"gameSwitch\":");
    *canSwitch = gs != std::string::npos && atoi(c.c_str() + gs + 13) >= 1;
    const size_t at = c.find("\"sites\":[");
    const size_t end = at == std::string::npos ? std::string::npos : c.find(']', at);
    if (end == std::string::npos) return kHzOff;
    return c.substr(at, end - at).find("\"" + host + "\"") != std::string::npos ? kHzOn : kHzOff;
}

void setHorizon(int v) {
    const int was = g_horizon.exchange(v);
    if (was == v) return;
    std::string note;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (v == kHzOff && !extensionSeen()) {
            // Replays waiting for an uploader are not offered any more: "off" means off from now on.
            int dropped = 0;
            for (Entry& e : g_entries)
                if (e.queued) {
                    e.queued = false;
                    dropped++;
                }
            if (dropped) note = "TMX upload for this game was turned off in TM Horizon.";
        }
        g_logq.push_back(std::string("TM Horizon upload for this game: ") + (v == kHzOn ? "on" : v == kHzOff ? "off" : "unknown (TM Horizon not running)"));
    }
    if (!note.empty()) setNote(note);
}

// ---------------------------------------------------------------- TM Horizon's switch from here (game thread) ----
// The host's bridge to TM Horizon is there and paired (ABI 1.3; the key stays with the host).
bool bridgeUsable() {
    return g_host && g_host->abi_minor >= 3 && g_host->size >= offsetof(HorizonHostApi, bridge_state) + sizeof(void*) &&
           g_host->bridge_request && g_host->bridge_state && g_host->bridge_state() == HORIZON_BRIDGE_CONNECTED;
}

void HORIZON_CALL syncAnswer(void* user, int32_t status, const char*, const void* body, uint32_t len) {
    if (static_cast<int>(reinterpret_cast<intptr_t>(user)) != g_syncSerial || !g_host) return; // an older request
    const int want = g_syncWant.load();
    if (want == kSyncNone) return;
    const std::string b = body && len ? std::string(static_cast<const char*>(body), len) : std::string();
    if (status == 200 && jsonBool(b, "ok")) {
        g_syncWant = kSyncNone;
        if (want == kSyncOn) {
            g_host->set_int(g_host->plugin, "LauncherOff", 0);
            qlog("TM Horizon upload for this game after the switch-on: %s", jsonBool(b, "uploading") ? "on" : "off");
        } else {
            g_syncDone = true;
            qlog("TM Horizon switched upload for this game off");
        }
        return;
    }
    // Switched off: the host drops the answer, the next handover look tells whether it arrived.
    if (status == HORIZON_BRIDGE_ERR_CANCELLED) return;
    if (status >= 400 && status < 500) {
        qlog("TM Horizon refused the upload switch (HTTP %d)", static_cast<int>(status));
        g_syncWant = kSyncNone;
        if (want == kSyncOn) g_host->set_int(g_host->plugin, "LauncherOff", 0); // not asked again at every start
    }
    // not connected, time-out, rate limit, 5xx: the next look sends it again (at most kSyncTries times)
}

// Sends the waiting switch when TM Horizon can take it; a switch-off is done once TM Horizon's handover answer no
// longer lists this game.
void syncTick() {
    const int want = g_syncWant.load();
    if (want == kSyncNone || !g_host) return;
    if (want == kSyncOff && g_syncTries > 0 && g_horizon.load() == kHzOff) {
        g_syncWant = kSyncNone;
        g_syncDone = true;
        qlog("TM Horizon upload for this game: off there too");
        return;
    }
    // Older TM Horizon, not running or not paired: nothing is sent, the page shows where to switch it.
    if (!g_hzCanSwitch || !bridgeUsable() || g_syncTries >= kSyncTries) return;
    if (g_syncTries > 0 && tickMs() - g_syncAt < kSyncEveryMs) return;
    std::string site;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        site = g_site;
    }
    const std::string body = "{\"site\":" + jsonQuote(site) + ",\"on\":" + (want == kSyncOn ? "true" : "false") + "}";
    const int serial = ++g_syncSerial;
    const HorizonResult r = g_host->bridge_request(g_host->plugin, "POST", "/v1/upload/switch", body.data(), static_cast<uint32_t>(body.size()),
                                                   syncAnswer, reinterpret_cast<void*>(static_cast<intptr_t>(serial)));
    g_syncTries++;
    g_syncAt = tickMs();
    if (r != HORIZON_OK) {
        qlog("upload switch for TM Horizon not sent (%d)", static_cast<int>(r));
        return;
    }
    if (want == kSyncOff) g_host->set_int(g_host->plugin, "LauncherOff", 1); // switch it on again with the module
    qlog("asked TM Horizon to switch upload for this game %s", want == kSyncOn ? "on" : "off");
}

void HORIZON_CALL syncTickCb(void*) {
    syncTick();
    flushLog();
}

void startSync(int want) {
    g_syncWant = want;
    g_syncTries = 0;
    g_syncAt = 0;
    g_syncDone = false;
    ++g_syncSerial; // answers to an earlier switch no longer count
    syncTick();
}

void horizonLoop() {
    WSADATA wsa = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
    std::string host;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        host = exchangeHost(g_site);
    }
    while (g_hzRunning) {
        // The first look after one interval: replays do not come right at the start, and tests set their port first.
        if (WaitForSingleObject(g_hzWake, g_hzEveryMs) == WAIT_OBJECT_0) ResetEvent(g_hzWake);
        if (!g_hzRunning) break;
        int v = kHzUnknown;
        bool can = false;
        const int base = g_hzBase, tries = g_hzTries;
        for (int i = 0; i < tries && g_hzRunning && v == kHzUnknown; i++) {
            const int r = askHorizon(base + i, host, &can);
            if (r >= 0) v = r;
        }
        if (!g_hzRunning) break;
        g_hzCanSwitch = v != kHzUnknown && can;
        setHorizon(v);
        // A switch for TM Horizon is waiting: look at it on the game thread (bridge_request is game thread only).
        if (g_syncWant.load() != kSyncNone && g_host && g_host->run_on_game_thread) g_host->run_on_game_thread(g_host->plugin, syncTickCb, nullptr);
    }
    WSACleanup();
}

void startHorizonWatch() {
    if (g_hzThread.joinable()) return;
    if (!g_hzWake) g_hzWake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ResetEvent(g_hzWake);
    g_hzRunning = true;
    g_hzThread = std::thread(horizonLoop);
}

void stopHorizonWatch() {
    if (!g_hzThread.joinable()) return;
    g_hzRunning = false;
    SetEvent(g_hzWake);
    g_hzThread.join();
}

void startBridge() {
    if (g_thread.joinable()) return;
    if (!g_stop) g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ResetEvent(g_stop);
    g_running = true;
    g_thread = std::thread(supervisor);
}

void stopBridge() {
    if (!g_thread.joinable()) return;
    g_running = false;
    SetEvent(g_stop);
    g_thread.join();
    setMode(Mode::Off, 0, 0);
}
#else
// OpenTMF: no listen socket, no look at TM Horizon, no switch for it (bridge_request is NOT_SUPPORTED there). The
// page shows Mode::NoServer; the queue, the rules and handle() stay as they are for the day OpenTMF has a server.
bool bridgeUsable() { return false; }
void startSync(int) {}
void startHorizonWatch() {}
void stopHorizonWatch() {}

void startBridge() {
    setMode(Mode::NoServer, 0, 0);
    qlog("bridge: not started, OpenTMF has no local server for plugins");
}

void stopBridge() { setMode(Mode::Off, 0, 0); }
#endif

// ---------------------------------------------------------------- replays (game thread) --------

// Rule: a replay file the host announces (REPLAY_SAVED) is queued when the local player has finished the map
// that is loaded now (FINISH with is_local_player after the last MAP_LOADED / RACE_START) and the file is a
// *.Replay.Gbx that exists. Replays seen while watching (play mode replay) are never queued.
void enqueue(const std::string& path) {
    std::string note;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (horizonBlocks()) {
            g_logq.push_back("not queued (TMX upload is off for this game in TM Horizon): " + baseName(path));
            note = "Not offered: TMX upload for this game is off in TM Horizon.";
        }
    }
    if (!note.empty()) {
        setNote(note);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const bool tmx = endsWithNoCase(path, " TMX.Replay.Gbx");
        for (auto it = g_entries.begin(); it != g_entries.end();) {
            if (it->path == path) {
                it = g_entries.erase(it); // saved again: offer it again
            } else if (tmx && it->finishSerial == g_finishSerial && !it->tmxCopy && it->queued) {
                it = g_entries.erase(it); // the local-ghost copy replaces the full multi-ghost file of that finish
            } else ++it;
        }
        if (!tmx)
            for (const Entry& e : g_entries)
                if (e.finishSerial == g_finishSerial && e.tmxCopy) return; // the TMX copy of this finish is already there
        Entry e;
        e.id = newId();
        e.path = path;
        e.fileName = baseName(path);
        e.mapName = g_mapName;
        e.site = g_site;
        e.timeMs = g_finishMs;
        e.verified = fileMentions(path, g_mapUid);
        e.queued = true;
        e.tmxCopy = tmx;
        e.finishSerial = g_finishSerial;
        g_entries.push_front(e);
        while (g_entries.size() > kMaxEntries) g_entries.pop_back();
        g_logq.push_back("queued " + e.fileName + (e.verified ? " (map uid confirmed)" : " (map uid not confirmed)"));
        note = "New replay ready: " + e.fileName;
    }
    setNote(note);
}

void uploadLast() {
    bool needSave = false, blocked = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        blocked = horizonBlocks();
        needSave = g_haveFinish && (g_entries.empty() || g_entries.front().finishSerial != g_finishSerial);
    }
    if (blocked) {
        setNote("TMX upload for this game is off in TM Horizon.");
        return;
    }
    // A finish the queue does not hold yet: ask the host to save its replay (the file then arrives as REPLAY_SAVED).
    if (needSave && g_host && g_host->abi_minor >= 1 && g_host->size >= offsetof(HorizonHostApi, save_replay) + sizeof(void*) &&
        g_host->save_replay) {
        const HorizonResult r = g_host->save_replay(g_host->plugin, "");
        if (r == HORIZON_OK) {
            setNote("Saving the replay...");
            return;
        }
        qlog("save_replay returned %d, offering the newest queued replay instead", static_cast<int>(r));
    }
    std::string note;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_entries.empty()) note = "No replay yet.";
        else {
            Entry& e = g_entries.front();
            if (!fileExists(e.path)) note = "The replay file is gone.";
            else {
                e.id = newId();
                e.queued = true;
                e.offered = false;
                note = "Offered again: " + e.fileName;
            }
        }
    }
    setNote(note);
}

// ---------------------------------------------------------------- UI ---------------------------
struct Snap {
    Mode mode = Mode::Off;
    int port = 0, foreign = 0;
    size_t tokens = 0;
    Pair pair = Pair::Idle;
    int pairWho = kClientOther;
    std::vector<Entry> entries;
    std::vector<ResultRec> results;
    bool seen[kClientCount] = {false, false, false};
    std::string note;
    int horizon = kHzUnknown;
    bool blocked = false;
};

Snap snapshot() {
    Snap s;
    std::lock_guard<std::mutex> lk(g_mu);
    lapsePair(nowSeconds());
    s.mode = g_mode;
    s.port = g_port;
    s.foreign = g_foreignPort;
    s.tokens = g_tokens.size();
    s.pair = g_pair;
    s.pairWho = g_pairWho;
    s.entries.assign(g_entries.begin(), g_entries.end());
    s.results.assign(g_results.begin(), g_results.end());
    // (same tick as the request: tickMs() | 1 is one more than the tick, a plain difference wrapped round)
    for (int i = 0; i < kClientCount; i++) s.seen[i] = seenLately(g_seen[i]);
    s.note = g_note;
    s.horizon = g_horizon.load();
    s.blocked = horizonBlocks();
    return s;
}

void answerPair(bool allow) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const double now = nowSeconds();
        if (allow) {
            if (g_pair == Pair::Asked) {
                g_pair = Pair::Approved;
                g_pairAt = now;
                g_denyUntil = 0;
            }
        } else {
            g_pair = Pair::Idle;
            g_denyUntil = now + kDenyCooldown;
        }
        g_logq.push_back(allow ? "pairing: allowed" : "pairing: refused");
    }
}

void forgetPaired() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_tokens.clear();
        g_pair = Pair::Idle;
    }
    saveTokensCb(nullptr);
}

void drawPairPrompt(const Snap& s) {
    ImGui::Text("%s wants to upload replays.", clientName(s.pairWho));
    const ck::Look L = ck::look(g_host);
    if (ck::button(L, "Allow", ImVec2(0, 0), true)) answerPair(true);
    ImGui::SameLine();
    if (ck::button(L, "No")) answerPair(false);
}

std::string connectedText(const Snap& s) {
    std::string t;
    for (int i = 0; i < kClientCount; i++)
        if (s.seen[i]) t += (t.empty() ? "" : ", ") + std::string(clientName(i));
    return t;
}

// The one status line: "Uploader: waiting (port 27311)", "Uploader: connected (TM Horizon)", "Uploader: off" ...
// 0 = muted, 1 = ok, 2 = warn.
std::string statusLine(const Snap& s, int* tone) {
    char b[160];
    *tone = 0;
    if (s.blocked) {
        *tone = 2;
        return "Uploader: off in TM Horizon";
    }
    switch (s.mode) {
    case Mode::Serving: {
        const std::string who = connectedText(s);
        if (!who.empty()) {
            *tone = 1;
            _snprintf_s(b, sizeof(b), _TRUNCATE, "Uploader: connected (%s)", who.c_str());
        } else {
            _snprintf_s(b, sizeof(b), _TRUNCATE, "Uploader: waiting (port %d)", s.port);
        }
        return b;
    }
    case Mode::Passive:
        *tone = 2;
        _snprintf_s(b, sizeof(b), _TRUNCATE, "Uploader: other mod (port %d)", s.foreign);
        return b;
    case Mode::NoPort: *tone = 2; return "Uploader: no free port";
    case Mode::NoServer: *tone = 2; return "Uploader: not available in OpenTMF yet";
    case Mode::Probing: return "Uploader: starting";
    default: return "Uploader: off";
    }
}

// The line under "Uploader: off" while the module is switched off: what TM Horizon does with this game's replays.
// 0 = muted, 2 = warn. Game thread.
std::string offLine(int horizon, int* tone) {
    *tone = 0;
    if (g_syncWant.load() == kSyncOff && g_hzCanSwitch && bridgeUsable() && g_syncTries < kSyncTries) return "Switching off in TM Horizon...";
    if (horizon == kHzOn) {
        // Older TM Horizon, not paired, or it did not take it: TM Horizon finds new replays in the replay folder by itself.
        *tone = 2;
        return "TM Horizon still uploads this game's new replays. Turn that off in TM Horizon: Settings > TMX upload.";
    }
    if (g_syncDone && horizon == kHzOff) return "Off in TM Horizon too.";
    return "";
}

} // namespace

// ================================================================= plugin exports ================
extern "C" {

static const HorizonPluginInfo kInfo = {
    HORIZON_ABI,
    kId,
    "TMX Upload",
    kVersion,
    HORIZON_GAME_ALL,
    HORIZON_CAP_MENU | HORIZON_CAP_OVERLAY | HORIZON_CAP_GAME_EVENTS,
    HORIZON_FLAG_ONLINE_OK | HORIZON_FLAG_LIVE_TOGGLE,
    "cheatoskar",
    "Lets the TMX uploader pick up your new replays.",
    HORIZON_ABI_MINOR,
};

HORIZON_EXPORT const HorizonPluginInfo* HORIZON_CALL HorizonPlugin_Info(void) { return &kInfo; }

HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_Init(const HorizonHostApi* host) {
    if (!host || host->abi != HORIZON_ABI) return 1;
    g_host = host;
    g_imgui = horizon_imgui_attach(host);
    if (!g_imgui) host->log(host->plugin, HORIZON_LOG_WARN, "ImGui attach failed, no menu page");
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_entries.clear();
        g_results.clear();
        g_pair = Pair::Idle;
        g_denyUntil = 0;
        g_haveFinish = false;
        g_finishMs = -1;
        g_finishSerial = 0;
        g_mapUid.clear();
        g_mapName.clear();
        g_note.clear();
        g_logq.clear();
        for (DWORD& d : g_seen) d = 0;
        g_tag = randomHex(6);
        const HorizonGameInfo* gi = host->game_info ? host->game_info() : nullptr;
        const uint32_t game = gi ? gi->game : HORIZON_GAME_TMNF;
        // The mod's site codes; the launcher maps them to the exchange.
        g_site = game == HORIZON_GAME_ESWC ? "tmn" : game == HORIZON_GAME_SUNRISE ? "tms" : game == HORIZON_GAME_ORIGINAL ? "tmo"
                 : game == HORIZON_GAME_TMUF ? "tmuf" : "tmnf";
        if (*ck::siteCode(host)) g_site = ck::siteCode(host); // United under TMLoader (game TMNF, variant United): tmuf
    }
    loadTokens();
    g_horizon = kHzUnknown;
    g_hzCanSwitch = false;
    g_syncWant = kSyncNone;
    g_syncDone = false;
    startHorizonWatch();
    // On (again) after this module switched TM Horizon's upload off: ask TM Horizon to undo that once it answers.
    if (host->get_int(host->plugin, "LauncherOff", 0)) startSync(kSyncOn);
    host->subscribe(host->plugin, HORIZON_EVENT_BIT(HORIZON_EVENT_MAP_LOADED) | HORIZON_EVENT_BIT(HORIZON_EVENT_RACE_START) |
                                      HORIZON_EVENT_BIT(HORIZON_EVENT_FINISH) | HORIZON_EVENT_BIT(HORIZON_EVENT_REPLAY_SAVED));
    g_enabled = true;
    startBridge();
    host->log(host->plugin, HORIZON_LOG_INFO, "---- tmx-upload %s start (site code %s%s) ----", kVersion, g_site.c_str(),
              ck::gameVariant(host) == HORIZON_VARIANT_UNITED ? ", United Forever" : ck::gameVariant(host) == HORIZON_VARIANT_NATIONS ? ", Nations Forever" : "");
    return 0;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_Shutdown(void) {
    stopBridge();
    stopHorizonWatch();
#ifndef HZ_OPENTMF
    if (g_hzWake) {
        CloseHandle(g_hzWake);
        g_hzWake = nullptr;
    }
#endif
    flushLog();
#ifndef HZ_OPENTMF
    if (g_stop) {
        CloseHandle(g_stop);
        g_stop = nullptr;
    }
#endif
    g_enabled = false;
    g_host = nullptr;
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_SetEnabled(int32_t enabled) {
    const bool was = g_enabled;
    g_enabled = enabled != 0;
    if (g_enabled) startBridge();
    else stopBridge();
    // The player switched the module: TM Horizon's upload for this game follows (off always, on only its own off).
    if (g_host && was != g_enabled) startSync(g_enabled ? kSyncOn : kSyncOff);
    if (!g_enabled) flushLog();
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_OnEvent(const HorizonEvent* e) {
    if (!e || !g_enabled || !g_host) return;
    flushLog();
    switch (e->type) {
    case HORIZON_EVENT_MAP_LOADED: {
        std::lock_guard<std::mutex> lk(g_mu);
        g_haveFinish = false;
        g_finishMs = -1;
        g_mapUid = (e->map && e->map->uid) ? e->map->uid : "";
        g_mapName = (e->map && e->map->name) ? e->map->name : "";
        break;
    }
    case HORIZON_EVENT_RACE_START: {
        std::lock_guard<std::mutex> lk(g_mu);
        g_haveFinish = false;
        g_finishMs = -1;
        break;
    }
    case HORIZON_EVENT_FINISH: {
        if (!e->is_local_player) break;
        std::lock_guard<std::mutex> lk(g_mu);
        g_haveFinish = true;
        g_finishMs = e->time_ms;
        g_finishSerial++;
        break;
    }
    case HORIZON_EVENT_REPLAY_SAVED: {
        if (e->size < offsetof(HorizonEvent, path) + sizeof(e->path) || !e->path || !*e->path) break;
        const std::string path = e->path;
        bool finished;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            finished = g_haveFinish;
        }
        if (e->play_mode == HORIZON_MODE_REPLAY || !finished) {
            g_host->log(g_host->plugin, HORIZON_LOG_DEBUG, "replay %s not queued: no local finish in this map", path.c_str());
            break;
        }
        if (!endsWithNoCase(path, ".Replay.Gbx") || !fileExists(path)) break;
        enqueue(path);
        break;
    }
    default: break;
    }
}

HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawMenu(void) {
    if (!g_imgui || !g_host) return;
    flushLog();
    const Snap s = snapshot();
    const ck::Look look = ck::look(g_host); // read every frame: the theme switches live
    const ck::Palette pal = ck::palette(look);
    const ImVec4 okc = pal.ok, warnc = pal.warn, badc = pal.bad, mutedc = pal.muted;

    int tone = 0;
    const std::string status = g_enabled ? statusLine(s, &tone) : std::string("Uploader: off");
    ImGui::TextColored(tone == 1 ? okc : tone == 2 ? warnc : mutedc, "%s", status.c_str());
    if (s.mode == Mode::Passive && ImGui::IsItemHovered()) ImGui::SetTooltip("Checked again every 30 s.");
    if (s.mode == Mode::NoPort && ImGui::IsItemHovered()) ImGui::SetTooltip("Ports 27311-27315 are taken.");
    if (s.mode == Mode::NoServer && ImGui::IsItemHovered()) ImGui::SetTooltip("OpenTMF gives plugins no local server yet, so no uploader can reach the replays.");
    if (g_enabled && s.blocked && ImGui::IsItemHovered()) ImGui::SetTooltip("Turn it on in TM Horizon: Settings > TMX upload.");
    if (!g_enabled) {
        int offTone = 0;
        const std::string line = offLine(s.horizon, &offTone);
        if (!line.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(offTone == 2 ? warnc : mutedc, "%s", line.c_str());
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::Spacing();

    if (s.pair == Pair::Asked) {
        ImGui::PushStyleColor(ImGuiCol_Text, warnc);
        drawPairPrompt(s);
        ImGui::PopStyleColor();
        ImGui::Spacing();
    }

    if (ck::button(look, "Upload last")) uploadLast();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Offer the newest replay again.");
    ImGui::SameLine();
    if (ck::button(look, "Forget apps")) forgetPaired();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Paired: %d. They ask again next time.", static_cast<int>(s.tokens));
    if (!s.note.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(mutedc, "%s", s.note.c_str());
        ImGui::PopTextWrapPos();
    }

    ImGui::Spacing();
    int waiting = 0;
    for (const Entry& e : s.entries)
        if (e.queued) waiting++;
    ImGui::Text("Queue: %d", waiting);
    ImGui::Separator();
    ImGui::TextUnformatted("Results");
    if (s.results.empty()) ImGui::TextColored(mutedc, "None");
    for (const ResultRec& r : s.results) {
        char when[16] = "";
#ifndef HZ_OPENTMF
        tm lt = {};
#endif
#ifdef HZ_OPENTMF
        if (const tm* p = localtime(&r.at)) strftime(when, sizeof(when), "%H:%M", p);
#else
        if (localtime_s(&lt, &r.at) == 0) strftime(when, sizeof(when), "%H:%M", &lt);
#endif
        ImGui::TextColored(r.ok ? okc : badc, "%s", r.ok ? "OK" : "Failed");
        ImGui::SameLine();
        ImGui::Text("%s  %s  %s", when, r.map.empty() ? "?" : r.map.c_str(), timeText(r.timeMs).c_str());
        // small windows: detail and link wrap instead of running off the right edge
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(mutedc, "%s", r.link.empty() ? r.detail.c_str() : (r.detail + "  " + r.link).c_str());
        ImGui::PopTextWrapPos();
    }
}

// The pairing question when the menu is closed. The host routes clicks to ImGui while a window is hovered.
HORIZON_EXPORT void HORIZON_CALL HorizonPlugin_DrawOverlay(void) {
    if (!g_imgui || !g_enabled || !g_host) return;
    flushLog();
    if (g_host->menu_open && g_host->menu_open()) return;
    const Snap s = snapshot();
    if (s.pair != Pair::Asked) return;
    const ImGuiIO& io = ImGui::GetIO();
    const HorizonStyle* st = g_host->style ? g_host->style() : nullptr;
    const float scale = (st && st->scale > 0.0f) ? st->scale : 1.0f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, 48.0f * scale), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##tmx-upload-pair", nullptr, flags)) drawPairPrompt(s);
    ImGui::End();
}

// Test hook for tests\fake_host.cpp (nothing in the game calls it).
//   op 1: answer the pairing prompt (arg 1 = Allow, 0 = No)    op 2: out = "<mode>:<port>:<foreign port>"
//   op 3: re-check interval in ms (arg)                         op 4: out = "<pair state>:<tokens>:<results>:<queued>"
//   op 5: forget the "No" cool-down                             op 6: Upload last
//   op 7: TM Horizon's handover port (arg; one port, state back to unknown, looks again now)
//   op 8: out = TM Horizon's switch for this game: "unknown" | "off" | "on"
//   op 9: how often TM Horizon is asked, in ms (arg)
//   op 10: first bridge port (arg, five ports from there); a running bridge starts again on it
//   op 11: out = the status line the module's page shows
//   op 12: out = the line under it while the module is off ("" when none)
//   op 13: out = the switch for TM Horizon: "<none|off|on>:<sends>:<done>:<gameSwitch 0|1>"
//   op 14: look at that switch now (what a handover look does on the game thread)
// OpenTMF: ops 7, 10 and 14 (sockets, the handover port) do not exist; HorizonPlugin_TestRequest below runs handle().
HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_TestHook(int32_t op, int32_t arg, char* out, int32_t outSize) {
    if (out && outSize > 0) out[0] = 0;
    switch (op) {
    case 1: answerPair(arg != 0); return 0;
    case 2:
    case 4: {
        const Snap s = snapshot();
        char b[96];
        if (op == 2) {
            const char* m = s.mode == Mode::Serving ? "serving" : s.mode == Mode::Passive ? "passive" : s.mode == Mode::NoPort ? "noport"
                            : s.mode == Mode::Probing ? "probing" : s.mode == Mode::NoServer ? "noserver" : "off";
            _snprintf_s(b, sizeof(b), _TRUNCATE, "%s:%d:%d", m, s.port, s.foreign);
        } else {
            int queued = 0;
            for (const Entry& e : s.entries) queued += e.queued ? 1 : 0;
            _snprintf_s(b, sizeof(b), _TRUNCATE, "%s:%d:%d:%d", s.pair == Pair::Asked ? "asked" : s.pair == Pair::Approved ? "approved" : "idle",
                        static_cast<int>(s.tokens), static_cast<int>(s.results.size()), queued);
        }
        if (out && outSize > 0) strncpy_s(out, static_cast<size_t>(outSize), b, _TRUNCATE);
        return 0;
    }
    case 3: g_recheckMs = static_cast<DWORD>(arg); return 0;
    case 5: {
        std::lock_guard<std::mutex> lk(g_mu);
        g_denyUntil = 0;
        return 0;
    }
    case 6: uploadLast(); return 0;
#ifndef HZ_OPENTMF
    case 7:
        g_hzBase = arg;
        g_hzTries = 1;
        g_horizon = kHzUnknown;
        if (g_hzWake) SetEvent(g_hzWake);
        return 0;
#endif
    case 8: {
        const int v = g_horizon.load();
        if (out && outSize > 0) strncpy_s(out, static_cast<size_t>(outSize), v == kHzOn ? "on" : v == kHzOff ? "off" : "unknown", _TRUNCATE);
        return 0;
    }
    case 9: g_hzEveryMs = static_cast<DWORD>(arg); return 0;
    case 11: {
        int tone = 0;
        const std::string line = g_enabled ? statusLine(snapshot(), &tone) : std::string("Uploader: off");
        if (out && outSize > 0) strncpy_s(out, static_cast<size_t>(outSize), line.c_str(), _TRUNCATE);
        return 0;
    }
    case 12: {
        int tone = 0;
        const std::string line = offLine(g_horizon.load(), &tone);
        if (out && outSize > 0) strncpy_s(out, static_cast<size_t>(outSize), line.c_str(), _TRUNCATE);
        return 0;
    }
    case 13: {
        const int w = g_syncWant.load();
        char b[64];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%s:%d:%d:%d", w == kSyncOff ? "off" : w == kSyncOn ? "on" : "none", g_syncTries, g_syncDone ? 1 : 0,
                    g_hzCanSwitch ? 1 : 0);
        if (out && outSize > 0) strncpy_s(out, static_cast<size_t>(outSize), b, _TRUNCATE);
        return 0;
    }
#ifndef HZ_OPENTMF
    case 14: syncTick(); return 0;
    case 10: {
        const bool was = g_thread.joinable();
        stopBridge();
        g_basePort = arg;
        if (was) startBridge();
        return 0;
    }
#endif
    default: return -1;
    }
}

#ifdef HZ_OPENTMF
// OpenTMF test only: one request through handle(), as the socket code would build it (what a server would pass on).
// Returns the HTTP status, out = the body. `target` is "/v1/next?wait=0" (path and query).
HORIZON_EXPORT int32_t HORIZON_CALL HorizonPlugin_TestRequest(const char* method, const char* target, const char* key, const char* body,
                                                              char* out, int32_t outSize) {
    Req rq;
    rq.method = method ? method : "";
    const std::string tg = target ? target : "";
    const size_t mark = tg.find('?');
    rq.path = mark == std::string::npos ? tg : tg.substr(0, mark);
    rq.query = mark == std::string::npos ? "" : tg.substr(mark + 1);
    rq.key = key ? key : "";
    rq.body = body ? body : "";
    rq.host = "127.0.0.1:27311";
    rq.ua = "ureq/3 test";
    const Resp r = handle(rq);
    if (out && outSize > 0) {
        const size_t n = std::min(r.body.size(), static_cast<size_t>(outSize - 1));
        memcpy(out, r.body.data(), n);
        out[n] = 0;
    }
    return r.status;
}
#endif

} // extern "C"
