// tmx_direct.h: WR Hunter's TMX questions on OpenTMF, without TM Horizon. The host keeps the budget (one TMX API
// request at a time, at least 1 s apart, shared with OpenTMF's own TMX code) and the allow list (plugin.json
// network.hosts: tmnf.exchange, tmuf.exchange).
#include "tmx_direct.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#include "common/json.h"
#include "horizon_on_opentmf.h"

namespace wrh {

std::string tmxHost(const std::string& code) {
    if (code == "tmnf" || code == "tmnf.exchange") return "tmnf.exchange";
    if (code == "tmuf" || code == "tmuf.exchange") return "tmuf.exchange";
    return std::string();
}

namespace {

const horizon::Json* firstResult(const horizon::Json& j) {
    const horizon::Json* r = j.get("Results");
    return r && r->type == horizon::Json::Array && !r->arr.empty() ? &r->arr[0] : nullptr;
}

const horizon::Json* path2(const horizon::Json* j, const char* a, const char* b) {
    const horizon::Json* x = j ? j->get(a) : nullptr;
    return x ? x->get(b) : nullptr;
}

std::string quoted(const std::string& s) {
    std::string o;
    horizon::jsonQuote(o, s);
    return o;
}

} // namespace

std::string recordAnswer(const std::string& tracksJson, const std::string& host) {
    horizon::Json j;
    std::string err;
    const horizon::Json* t = horizon::JsonParser::parse(tracksJson, j, err) ? firstResult(j) : nullptr;
    const horizon::Json* rid = path2(t, "WRReplay", "ReplayId");
    if (!t || !rid || !rid->isNumber()) return "{\"ok\":true,\"found\":false}";
    const horizon::Json* tid = t->get("TrackId");
    const horizon::Json* time = path2(t, "WRReplay", "ReplayTime");
    const horizon::Json* user = path2(t, "WRReplay", "User");
    const horizon::Json* name = user ? user->get("Name") : nullptr;
    return "{\"ok\":true,\"found\":true,\"site\":" + quoted(host) + ",\"trackId\":" + std::to_string(tid ? tid->asInt(0) : 0) +
           ",\"replayId\":" + std::to_string(rid->asInt(0)) + ",\"time\":" + std::to_string(time ? time->asInt(-1) : -1) +
           ",\"player\":" + quoted(name ? name->asString() : std::string()) + "}";
}

long long trackIdOf(const std::string& tracksJson) {
    horizon::Json j;
    std::string err;
    const horizon::Json* t = horizon::JsonParser::parse(tracksJson, j, err) ? firstResult(j) : nullptr;
    const horizon::Json* tid = t ? t->get("TrackId") : nullptr;
    return tid && tid->isNumber() ? tid->asInt(0) : 0;
}

// The fastest replays, one per driver (their fastest), as the launcher's records_from.
std::string recordsAnswer(const std::string& replaysJson, const std::string& host, long long trackId, int count) {
    struct Row {
        long long time, id;
        std::string name, who;
    };
    std::vector<Row> rows;
    horizon::Json j;
    std::string err;
    bool tmxMore = false;
    if (horizon::JsonParser::parse(replaysJson, j, err)) {
        if (const horizon::Json* m = j.get("More")) tmxMore = m->type == horizon::Json::Bool && m->b;
        const horizon::Json* res = j.get("Results");
        if (res && res->type == horizon::Json::Array)
            for (const horizon::Json& r : res->arr) {
                const horizon::Json* id = r.get("ReplayId");
                const horizon::Json* time = r.get("ReplayTime");
                if (!id || !time || !id->isNumber() || !time->isNumber()) continue;
                const horizon::Json* nm = path2(&r, "User", "Name");
                const horizon::Json* uid = path2(&r, "User", "UserId");
                Row row{time->asInt(0), id->asInt(0), nm ? nm->asString() : std::string(), std::string()};
                row.who = uid && uid->isNumber() ? std::to_string(uid->asInt(0)) : row.name;
                rows.push_back(row);
            }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.time < b.time; });
    std::vector<std::string> seen;
    std::string list;
    int n = 0;
    for (const Row& r : rows) {
        if (std::find(seen.begin(), seen.end(), r.who) != seen.end()) continue;
        seen.push_back(r.who);
        n++;
        list += std::string(n > 1 ? "," : "") + "{\"rank\":" + std::to_string(n) + ",\"time\":" + std::to_string(r.time) + ",\"player\":" + quoted(r.name) +
                ",\"replayId\":" + std::to_string(r.id) + "}";
        if (n == count) break;
    }
    const bool more = tmxMore || n == count;
    return std::string("{\"ok\":true,\"found\":") + (n ? "true" : "false") + ",\"site\":" + quoted(host) + ",\"trackId\":" + std::to_string(trackId) +
           ",\"more\":" + (more ? "true" : "false") + ",\"records\":[" + list + "]}";
}

namespace {

enum Kind { kRecord, kTrackOfRecords, kRecords, kReplay };

struct Call {
    uint64_t key = 0; // what OpenTMF gets as the user pointer: an answer of a call that is gone finds nothing
    Kind kind;
    HorizonBridgeCallback cb;
    void* user;
    std::string host, uid;
    int count = 5;
    long long trackId = 0;
    uint64_t id = 0;
    bool waiting = false; // a records call waiting for the record call of the same map (its TrackId)
};
std::vector<Call*> g_calls;
uint64_t g_nextKey = 1;

// TrackId per site and map UID, from the record question: the top list (/v1/tmx/records) then skips its own
// tracks?uid request (one API second per site saved; the host spaces TMX requests 1 s apart).
std::map<std::string, long long> g_trackIds;
std::string mapKey(const std::string& host, const std::string& uid) { return host + "|" + uid; }

std::string replaysUrl(const Call* c) {
    return "https://" + c->host + "/api/replays?trackId=" + std::to_string(c->trackId) + "&count=" + std::to_string(std::min(c->count * 6, 40)) +
           "&fields=ReplayId,ReplayTime,User.Name,User.UserId";
}

std::string queryValue(const std::string& path, const char* key) {
    const size_t q = path.find('?');
    if (q == std::string::npos) return std::string();
    const std::string k = std::string(key) + "=";
    size_t at = q + 1;
    while (at < path.size()) {
        const size_t end = std::min(path.find('&', at), path.size());
        if (path.compare(at, k.size(), k) == 0) return path.substr(at + k.size(), end - at - k.size());
        at = end + 1;
    }
    return std::string();
}

bool validUid(const std::string& uid) {
    if (uid.empty() || uid.size() > 40) return false;
    for (char c : uid)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

void answer(Call* c, int32_t status, const std::string& body, const char* type) {
    if (c->cb) c->cb(c->user, status, type, body.empty() ? nullptr : body.data(), static_cast<uint32_t>(body.size()));
}

void finish(Call* c) {
    g_calls.erase(std::remove(g_calls.begin(), g_calls.end(), c), g_calls.end());
    delete c;
}

bool send(Call* c, const std::string& url, uint32_t maxBody);

// The records calls that waited for this map's record call go on: with the TrackId straight to the replay list,
// without one (record call failed) with their own tracks?uid request.
void wakeWaiting(const std::string& host, const std::string& uid) {
    const auto known = g_trackIds.find(mapKey(host, uid));
    const std::vector<Call*> calls = g_calls;
    for (Call* w : calls) {
        if (!w->waiting || w->host != host || w->uid != uid) continue;
        w->waiting = false;
        bool sent;
        if (known != g_trackIds.end()) {
            w->trackId = known->second;
            w->kind = kRecords;
            sent = send(w, replaysUrl(w), 0);
        } else {
            sent = send(w, "https://" + host + "/api/tracks?uid=" + uid + "&fields=TrackId", 0);
        }
        if (!sent) {
            answer(w, 502, std::string(), "");
            finish(w);
        }
    }
}

void onHttp(void* user, const OtmfHttpResponse* r) {
    Call* c = nullptr;
    for (Call* o : g_calls)
        if (o->key == static_cast<uint64_t>(reinterpret_cast<uintptr_t>(user))) c = o;
    if (!c) return; // cancelled in the meantime
    const int32_t st = r ? r->status : OTMF_HTTP_ERR_NETWORK;
    const std::string body = r && r->body && r->body_len ? std::string(static_cast<const char*>(r->body), r->body_len) : std::string();
    switch (c->kind) {
    case kRecord: {
        if (st != 200) answer(c, 502, std::string(), "");
        else {
            const long long tid = trackIdOf(body);
            if (tid > 0) g_trackIds[mapKey(c->host, c->uid)] = tid;
            answer(c, 200, recordAnswer(body, c->host), "application/json");
        }
        const std::string host = c->host, uid = c->uid;
        finish(c);
        wakeWaiting(host, uid);
        return;
    }
    case kTrackOfRecords: {
        if (st != 200) {
            answer(c, 502, std::string(), "");
            break;
        }
        c->trackId = trackIdOf(body);
        if (c->trackId <= 0) {
            answer(c, 200, "{\"ok\":true,\"found\":false,\"records\":[]}", "application/json");
            break;
        }
        g_trackIds[mapKey(c->host, c->uid)] = c->trackId;
        c->kind = kRecords;
        if (send(c, replaysUrl(c), 0)) return; // the same call goes on
        answer(c, 502, std::string(), "");
        break;
    }
    case kRecords:
        if (st != 200) answer(c, 502, std::string(), "");
        else answer(c, 200, recordsAnswer(body, c->host, c->trackId, c->count), "application/json");
        break;
    case kReplay:
        if (st == 404) answer(c, 404, std::string(), "");
        else if (st != 200 || body.size() < 3 || body.compare(0, 3, "GBX") != 0) answer(c, 502, std::string(), "");
        else answer(c, 200, body, "application/octet-stream");
        break;
    }
    finish(c);
}

bool send(Call* c, const std::string& url, uint32_t maxBody) {
    const OtmfHostApi* h = hzot::host();
    if (!h || !h->http_request) return false;
    OtmfHttpHeader accept = {"Accept", c->kind == kReplay ? "*/*" : "application/json"};
    OtmfHttpRequest req = {};
    req.size = sizeof(req);
    req.method = "GET";
    req.url = url.c_str();
    req.headers = &accept;
    req.header_count = 1;
    req.flags = OTMF_HTTP_FOLLOW_REDIRECTS;
    req.max_body = maxBody;
    return h->http_request(hzot::plugin(), &req, &onHttp, reinterpret_cast<void*>(static_cast<uintptr_t>(c->key)), &c->id) == OTMF_OK;
}

} // namespace

HorizonResult tmxDirectRequest(const char* method, const char* path, HorizonBridgeCallback cb, void* user) {
    if (!method || !path || strcmp(method, "GET") != 0) return HORIZON_ERR_INVALID_ARG;
    const std::string p = path;
    const std::string route = p.substr(0, p.find('?'));
    std::unique_ptr<Call> c(new Call());
    c->cb = cb;
    c->user = user;
    const std::string game = queryValue(p, "game");
    std::string url;
    uint32_t maxBody = 0;
    if (route == "/v1/tmx/record" || route == "/v1/tmx/records") {
        c->host = tmxHost(game);
        c->uid = queryValue(p, "uid");
        if (c->host.empty() || !validUid(c->uid)) return HORIZON_ERR_INVALID_ARG;
        if (route == "/v1/tmx/record") {
            c->kind = kRecord;
            url = "https://" + c->host + "/api/tracks?uid=" + c->uid + "&fields=TrackId,TrackName,WRReplay.ReplayId,WRReplay.ReplayTime,WRReplay.User.Name";
        } else {
            c->kind = kTrackOfRecords;
            c->count = std::max(1, std::min(10, atoi(queryValue(p, "count").c_str())));
            url = "https://" + c->host + "/api/tracks?uid=" + c->uid + "&fields=TrackId";
        }
    } else if (route == "/v1/tmx/replay") {
        const std::string site = queryValue(p, "site");
        c->host = tmxHost(site.empty() ? game : site);
        const long long id = atoll(queryValue(p, "id").c_str());
        if (c->host.empty() || id <= 0) return HORIZON_ERR_INVALID_ARG;
        c->kind = kReplay;
        url = "https://" + c->host + "/recordgbx/" + std::to_string(id);
        maxBody = 8u << 20; // a replay is a few hundred KB
    } else {
        return HORIZON_ERR_NOT_SUPPORTED;
    }
    if (c->kind == kTrackOfRecords) {
        const auto known = g_trackIds.find(mapKey(c->host, c->uid));
        if (known != g_trackIds.end()) {
            c->trackId = known->second;
            c->kind = kRecords;
            url = replaysUrl(c.get());
        } else {
            for (const Call* o : g_calls)
                if (o->kind == kRecord && o->host == c->host && o->uid == c->uid) c->waiting = true;
        }
    }
    Call* raw = c.release();
    raw->key = g_nextKey++;
    g_calls.push_back(raw);
    if (raw->waiting) return HORIZON_OK; // sent when the record call of this map is answered (wakeWaiting)
    if (!send(raw, url, maxBody)) {
        finish(raw);
        return HORIZON_ERR_NOT_SUPPORTED;
    }
    return HORIZON_OK;
}

// Takes every call off the list and cancels its request.
static std::vector<Call*> takeAll() {
    std::vector<Call*> calls;
    calls.swap(g_calls);
    const OtmfHostApi* h = hzot::host();
    for (Call* c : calls)
        if (!c->waiting && h && h->http_cancel) h->http_cancel(hzot::plugin(), c->id);
    return calls;
}

void tmxDirectCancel() {
    for (Call* c : takeAll()) delete c;
}

int tmxDirectPause() {
    const std::vector<Call*> calls = takeAll();
    for (Call* c : calls) {
        answer(c, HORIZON_BRIDGE_ERR_CANCELLED, std::string(), "");
        delete c;
    }
    return static_cast<int>(calls.size());
}

} // namespace wrh
