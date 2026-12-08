#include "splits.h"

#include <cstdio>

#include "common/json.h"

namespace wrh {

std::vector<int> sectors(const std::vector<int>& splits) {
    std::vector<int> out;
    int prev = 0;
    for (int t : splits) {
        out.push_back(t >= 0 && prev >= 0 ? t - prev : -1);
        prev = t;
    }
    return out;
}

int sumOfBest(const MapStats& s) {
    if (s.golds.empty()) return -1;
    long long sum = 0;
    for (int g : s.golds) {
        if (g <= 0) return -1;
        sum += g;
    }
    return static_cast<int>(sum);
}

bool saneSplits(const std::vector<int>& splits) {
    if (splits.empty() || splits.size() > kMaxSplits) return false;
    int prev = 0;
    for (int t : splits) {
        if (t <= prev) return false;
        prev = t;
    }
    return true;
}

void sanitize(MapStats& s) {
    if (!s.pb.empty() && !saneSplits(s.pb)) {
        s.pb.clear();
        s.golds.clear();
    }
    if (s.golds.size() != s.pb.size()) s.golds = sectors(s.pb);
    for (RunRecord& r : s.runs)
        if (!saneSplits(r.splits)) r.splits = r.time > 0 ? std::vector<int>{r.time} : std::vector<int>();
}

void CpEvents::start(uint64_t nowMs) {
    clear();
    started_ = true;
    start_ = nowMs;
}

void CpEvents::clear() { *this = CpEvents(); }

bool CpEvents::add(int hostTime, uint64_t nowMs, int lastSplit, int* split) {
    const long long clock = started_ && nowMs >= start_ ? static_cast<long long>(nowMs - start_) : -1;
    // the host's time counts when it is known, new (not the same stale value again), later than the last split and
    // not ahead of the run's clock (it may lag behind it: a paused game)
    const bool hostOk = hostTime > 0 && hostTime < 86400000 && hostTime != lastHost_ && hostTime > lastSplit &&
                        (clock < 0 || hostTime <= clock + 1500);
    lastHost_ = hostTime;
    const bool same = any_ && nowMs - last_ < static_cast<uint64_t>(kSameCpMs);
    last_ = nowMs;
    any_ = true;
    if (same && !hostOk) return false;
    *split = hostOk ? hostTime : (clock > lastSplit ? static_cast<int>(clock) : -1);
    return true;
}

bool CpEvents::justTaken(uint64_t nowMs) const { return any_ && nowMs - last_ < static_cast<uint64_t>(kSameCpMs); }

FinishResult applyFinish(MapStats& s, const std::vector<int>& splitsIn, int respawns, long long now) {
    FinishResult r;
    if (splitsIn.empty() || splitsIn.back() <= 0) return r;
    // splits with unknown or out-of-order times: only the final time is kept
    const std::vector<int> splits = saneSplits(splitsIn) ? splitsIn : std::vector<int>{splitsIn.back()};
    s.finishes++;
    RunRecord rec;
    rec.at = now;
    rec.time = splits.back();
    rec.splits = splits;
    rec.respawns = respawns;
    s.runs.push_back(rec);
    while (s.runs.size() > kMaxRuns) s.runs.erase(s.runs.begin());
    r.gold.assign(splits.size(), false);
    if (s.pb.empty()) {
        r.firstRun = true;
        r.pb = true;
        s.pb = splits;
        s.golds = sectors(splits);
        for (size_t i = 0; i < r.gold.size(); i++) r.gold[i] = true;
        return r;
    }
    if (s.pb.size() == 1 && splits.size() > 1 && splits.back() < s.pb.back()) {
        // the PB had only its final time (checkpoint times unknown then): a faster run with splits replaces it
        s.pb = splits;
        s.golds = sectors(splits);
        r.pb = true;
        for (size_t i = 0; i < r.gold.size(); i++) r.gold[i] = true;
        return r;
    }
    if (splits.size() != s.pb.size()) return r; // another layout: history only
    const std::vector<int> sec = sectors(splits);
    if (s.golds.size() != sec.size()) s.golds = sec;
    for (size_t i = 0; i < sec.size(); i++) {
        if (sec[i] > 0 && (s.golds[i] <= 0 || sec[i] < s.golds[i])) {
            s.golds[i] = sec[i];
            r.gold[i] = true;
        }
    }
    if (splits.back() < s.pb.back()) {
        s.pb = splits;
        r.pb = true;
    }
    return r;
}

int splitCount(const std::vector<int>& live, const MapStats& s, const Comparison& target) {
    size_t n = s.pb.size();
    if (!target.splits.empty() && (n == 0 || target.splits.size() == n)) n = target.splits.size();
    if (n == 0) n = target.splits.size();
    if (live.size() > n) n = live.size();
    return static_cast<int>(n);
}

std::vector<Row> buildRows(const std::vector<int>& live, const MapStats& s, const Comparison& target, bool finished) {
    const int n = splitCount(live, s, target);
    std::vector<Row> rows;
    const bool pbFits = !s.pb.empty() && static_cast<int>(s.pb.size()) == n;
    const bool tFits = !target.splits.empty() && static_cast<int>(target.splits.size()) == n;
    // The last row is the finish only when the count is known (PB or target of this length) or the run finished:
    // without them (a new map on ESWC/Sunrise/Original) the live run's last split is just the latest checkpoint.
    const bool lastIsFinish = finished || pbFits || tFits;
    int prevPb = kNoDelta, prevT = kNoDelta;
    int prevTime = 0;
    for (int i = 0; i < n; i++) {
        Row r;
        r.index = i;
        r.finish = lastIsFinish && i == n - 1;
        r.time = i < static_cast<int>(live.size()) ? live[static_cast<size_t>(i)] : -1;
        r.pbSplit = pbFits ? s.pb[static_cast<size_t>(i)] : -1;
        r.targetSplit = tFits ? target.splits[static_cast<size_t>(i)] : -1;
        r.prevDPb = prevPb;
        r.prevDTarget = prevT;
        if (r.time >= 0 && r.pbSplit >= 0) r.dPb = r.time - r.pbSplit;
        if (r.time >= 0 && r.targetSplit >= 0) r.dTarget = r.time - r.targetSplit;
        if (pbFits && static_cast<size_t>(i) < s.golds.size()) r.gold = s.golds[static_cast<size_t>(i)];
        if (r.time >= 0 && prevTime >= 0) {
            r.sector = r.time - prevTime;
            r.isGold = r.gold > 0 && r.sector < r.gold;
        }
        prevTime = r.time;
        if (r.dPb != kNoDelta) prevPb = r.dPb;
        if (r.dTarget != kNoDelta) prevT = r.dTarget;
        rows.push_back(r);
    }
    return rows;
}

int runningDelta(const std::vector<int>& live, int nowMs, const std::vector<int>& cmp) {
    const size_t next = live.size();
    if (nowMs < 0 || next >= cmp.size()) return kNoDelta;
    const int split = cmp[next];
    return nowMs > split ? nowMs - split : kNoDelta;
}

namespace {
std::string esc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o += '\\';
            o += static_cast<char>(c);
        } else if (c < 0x20) {
            char b[8];
            snprintf(b, sizeof(b), "\\u%04x", c);
            o += b;
        } else {
            o += static_cast<char>(c);
        }
    }
    return o;
}
std::string list(const std::vector<int>& v) {
    std::string o = "[";
    for (size_t i = 0; i < v.size(); i++) o += (i ? "," : "") + std::to_string(v[i]);
    return o + "]";
}
std::vector<int> ints(const horizon::Json* j) {
    std::vector<int> v;
    if (!j || j->type != horizon::Json::Array) return v;
    for (const horizon::Json& e : j->arr) v.push_back(static_cast<int>(e.asInt(-1)));
    return v;
}
} // namespace

std::string toJson(const MapStats& s) {
    std::string o = "{\n  \"format\": 1,\n  \"key\": \"" + esc(s.key) + "\",\n  \"uid\": \"" + esc(s.uid) + "\",\n  \"name\": \"" + esc(s.name) +
                    "\",\n  \"attempts\": " + std::to_string(s.attempts) + ",\n  \"resets\": " + std::to_string(s.resets) +
                    ",\n  \"finishes\": " + std::to_string(s.finishes) + ",\n  \"pb\": " + list(s.pb) + ",\n  \"golds\": " + list(s.golds) +
                    ",\n  \"runs\": [";
    for (size_t i = 0; i < s.runs.size(); i++) {
        const RunRecord& r = s.runs[i];
        o += std::string(i ? "," : "") + "\n    {\"at\": " + std::to_string(r.at) + ", \"time\": " + std::to_string(r.time) +
             ", \"respawns\": " + std::to_string(r.respawns) + (r.lost >= 0 ? ", \"lost\": " + std::to_string(r.lost) : std::string()) +
             ", \"splits\": " + list(r.splits) + "}";
    }
    return o + "\n  ]\n}\n";
}

bool fromJson(const std::string& text, MapStats* s) {
    horizon::Json j;
    std::string err;
    if (!horizon::JsonParser::parse(text, j, err) || j.type != horizon::Json::Object) return false;
    MapStats out;
    if (const horizon::Json* v = j.get("key")) out.key = v->asString();
    if (const horizon::Json* v = j.get("uid")) out.uid = v->asString();
    if (const horizon::Json* v = j.get("name")) out.name = v->asString();
    if (const horizon::Json* v = j.get("attempts")) out.attempts = static_cast<int>(v->asInt(0));
    if (const horizon::Json* v = j.get("resets")) out.resets = static_cast<int>(v->asInt(0));
    if (const horizon::Json* v = j.get("finishes")) out.finishes = static_cast<int>(v->asInt(0));
    out.pb = ints(j.get("pb"));
    out.golds = ints(j.get("golds"));
    if (const horizon::Json* runs = j.get("runs")) {
        if (runs->type == horizon::Json::Array)
            for (const horizon::Json& r : runs->arr) {
                RunRecord rec;
                if (const horizon::Json* v = r.get("at")) rec.at = v->asInt(0);
                if (const horizon::Json* v = r.get("time")) rec.time = static_cast<int>(v->asInt(-1));
                if (const horizon::Json* v = r.get("respawns")) rec.respawns = static_cast<int>(v->asInt(-1));
                if (const horizon::Json* v = r.get("lost")) rec.lost = static_cast<int>(v->asInt(-1));
                rec.splits = ints(r.get("splits"));
                if (rec.time > 0) out.runs.push_back(rec);
            }
    }
    sanitize(out);
    *s = out;
    return true;
}

std::string fileKey(const std::string& key) {
    std::string o;
    for (char c : key) {
        if (o.size() >= 64) break;
        o += ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') ? c : '_';
    }
    return o.empty() ? std::string("map") : o;
}

static std::string safePart(const std::string& in) {
    std::string o;
    for (char c : in) {
        if (o.size() >= 40) break;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ' || c == '.';
        o += ok ? c : '_';
    }
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    while (!o.empty() && o.front() == ' ') o.erase(o.begin());
    return o;
}

std::string replayFileName(const std::string& map, const std::string& driver) {
    const std::string m = safePart(map), d = safePart(driver);
    std::string name = m.empty() ? std::string("TMX record") : m;
    name += " - ";
    name += d.empty() ? std::string("record") : d;
    return name + ".Replay.Gbx";
}

std::string localKey(const std::string& name, int authorTime) {
    uint32_t h = 2166136261u;
    const std::string k = name + "|" + std::to_string(authorTime);
    for (unsigned char c : k) {
        h ^= c;
        h *= 16777619u;
    }
    char b[24];
    snprintf(b, sizeof(b), "local-%08x", h);
    return b;
}

int lostToRespawns(const std::vector<int>& cps, const std::vector<int>& respawns) {
    int lost = 0, prev = 0;
    size_t c = 0;
    for (int t : respawns) {
        if (t < 0) continue;
        int lastCp = 0;
        while (c < cps.size() && cps[c] <= t) lastCp = cps[c++];
        if (c > 0) lastCp = cps[c - 1];
        const int from = prev > lastCp ? prev : lastCp;
        if (t > from) lost += t - from;
        prev = t;
    }
    return lost;
}

std::string lostText(int lostMs, int respawns) {
    if (respawns <= 0 || lostMs < 0) return "";
    char b[64];
    snprintf(b, sizeof(b), "-%d.%02d s from %d respawn%s", lostMs / 1000, (lostMs % 1000) / 10, respawns, respawns == 1 ? "" : "s");
    return b;
}

std::string nextSite(const std::vector<std::string>& sites, const std::string& tried) {
    for (size_t i = 0; i + 1 < sites.size(); i++)
        if (sites[i] == tried) return sites[i + 1];
    return "";
}

std::string replaySiteCode(const std::string& listSite, const std::string& asked) {
    if (listSite == "tmnf.exchange") return "tmnf";
    if (listSite == "tmuf.exchange") return "tmuf";
    return asked;
}

std::string replayPath(const std::string& game, const std::string& listSite, long long replayId) {
    return "/v1/tmx/replay?game=" + game + "&site=" + replaySiteCode(listSite, game) + "&id=" + std::to_string(replayId);
}

const char* replayFailText(int status, bool bridgeRateLimit, bool notConnected) {
    if (bridgeRateLimit || status == 429) return "Rate limited, try later.";
    if (notConnected || status == 401) return "Launcher is off.";
    if (status == 404) return "Replay not found on TMX.";
    if (status == 502) return "TMX sent no replay, try again.";
    return "Replay not available.";
}

bool parseTopList(const std::string& json, TopList* out) {
    horizon::Json j;
    std::string err;
    if (!horizon::JsonParser::parse(json, j, err)) return false;
    const horizon::Json* recs = j.get("records");
    if (!recs || recs->type != horizon::Json::Array) return false;
    TopList t;
    if (const horizon::Json* m = j.get("more")) t.more = m->type == horizon::Json::Bool && m->b;
    if (const horizon::Json* s = j.get("site")) t.site = s->asString();
    for (const horizon::Json& r : recs->arr) {
        const horizon::Json* id = r.get("replayId");
        const horizon::Json* time = r.get("time");
        if (!id || !time || !id->isNumber() || !time->isNumber() || id->asInt(0) <= 0 || time->asInt(-1) <= 0) continue;
        TopEntry e;
        e.replayId = id->asInt(0);
        e.time = static_cast<int>(time->asInt(-1));
        if (const horizon::Json* p = r.get("player")) e.player = p->asString();
        e.rank = static_cast<int>(t.entries.size()) + 1;
        t.entries.push_back(e);
        if (t.entries.size() >= 10) break;
    }
    t.found = !t.entries.empty();
    if (out) *out = t;
    return true;
}

TopRank rankAmong(const TopList& list, int time) {
    TopRank r;
    if (time <= 0) return r;
    int ahead = 0;
    for (const TopEntry& e : list.entries)
        if (e.time <= time) ahead++;
    r.rank = ahead + 1;
    r.atLeast = list.more && !list.entries.empty() && ahead == static_cast<int>(list.entries.size()) && time > list.entries.back().time;
    return r;
}

std::string rankText(const TopRank& r) {
    if (r.rank <= 0) return "-";
    return "#" + std::to_string(r.rank) + (r.atLeast ? "+" : "");
}

RaceButton raceButton(bool online, bool compPatch, int gameState, bool forever, bool canAddGhost, bool leaving) {
    RaceButton b;
    // values of HorizonGameState (horizon_plugin.h), kept here so the logic stays free of the host header
    const int kMenu = 1, kSolo = 2, kEnd = 3;
    const bool inRace = gameState == kSolo || gameState == kEnd;
    if (online) {
        b.why = "Not while online.";
        return b;
    }
    // Competition Patch: never act in a running race (the host refuses it as well), no ghost into a race
    if (compPatch && gameState != kMenu) {
        b.why = "Competition Patch: only from the main menu.";
        return b;
    }
    if (leaving) {
        b.why = "Leaving the race...";
        return b;
    }
    if (gameState == kMenu) {
        b.action = RaceAction::HandToMenu;
        return b;
    }
    if (forever) {
        if (inRace && canAddGhost) b.action = RaceAction::AddGhost;
        else b.why = inRace ? "Update the host to add ghosts in a race." : "Go to the main menu first.";
        return b;
    }
    if (inRace) b.action = RaceAction::LeaveRace;
    else b.why = "Go to the main menu first.";
    return b;
}

void ghostAdded(RaceGhost* g, const std::string& name, int time, const std::vector<int>& splits, long long replayId, bool live) {
    g->state = live ? GhostState::Racing : GhostState::Pending;
    g->name = name;
    g->time = time;
    g->splits = splits;
    g->replayId = replayId;
}

void ghostRunStarted(RaceGhost* g) {
    if (g->state == GhostState::Pending) g->state = GhostState::Racing;
}

bool ghostListSeen(RaceGhost* g, bool listRead, const std::vector<int>& raceTimes, const std::vector<std::vector<int>>& cps) {
    if (g->state == GhostState::None || !listRead) return false;
    for (size_t i = 0; i < raceTimes.size(); i++) {
        if (raceTimes[i] != g->time) continue;
        // same time: the checkpoints decide (another ghost with the same final time is not mine); none read or another
        // count (memory and file may count differently): the time alone, a mark kept too long is the lesser harm
        if (g->splits.empty() || i >= cps.size() || cps[i].size() != g->splits.size() || cps[i] == g->splits) return false;
    }
    *g = RaceGhost();
    return true;
}

int ghostTopRow(const RaceGhost& g, const TopList& list) {
    if (g.state == GhostState::None) return -1;
    for (size_t i = 0; i < list.entries.size(); i++)
        if (g.replayId != 0 && list.entries[i].replayId == g.replayId) return static_cast<int>(i);
    if (g.replayId != 0) return -1;
    for (size_t i = 0; i < list.entries.size(); i++)
        if (list.entries[i].time == g.time) return static_cast<int>(i);
    return -1;
}

std::string ghostLabel(int rank, const std::string& driver) {
    if (driver.empty()) return rank > 0 ? "TMX #" + std::to_string(rank) : std::string("TMX ghost");
    return rank > 0 ? "#" + std::to_string(rank) + " " + driver : driver;
}

ReplayRun replayRunAt(const std::vector<int>& cps, int timeMs, const std::vector<int>& respawnTimes, int respawnCount) {
    ReplayRun r;
    r.nowMs = timeMs;
    r.respawns = respawnCount < 0 ? -1 : 0; // counted below, up to the replay's time
    if (timeMs < 0 || cps.empty()) return r; // before the start (or nothing known): an empty run
    const int finish = cps.back();
    if (timeMs >= finish) {
        r.state = 2;
        r.live = cps;
        r.nowMs = finish;
    } else {
        r.state = 1;
        for (size_t i = 0; i + 1 < cps.size() && cps[i] <= timeMs; i++) r.live.push_back(cps[i]);
    }
    if (respawnCount >= 0)
        for (int t : respawnTimes)
            if (t >= 0 && t <= r.nowMs) r.respawnAt.push_back(t);
    if (respawnCount >= 0) r.respawns = static_cast<int>(r.respawnAt.size());
    return r;
}

} // namespace wrh
