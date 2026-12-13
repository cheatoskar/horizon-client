#include "replayinput.h"
#include "legacyreplay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>

namespace ck {

namespace {
void take(int* slot, OffsetFn fn, const char* cls, const char* member, int add, std::string* missing) {
    const int v = fn ? fn(cls, member) : -1;
    if (v >= 0) *slot = v + add;
    else if (missing) *missing += std::string(cls) + "." + member + " ";
}

constexpr uint32_t kMaxEvents = 500000;  // a 24 h run of analog steering is far below
constexpr uint32_t kMaxActions = 64;
constexpr uint32_t kRaceStart = 100000;  // stored time of race time 0 (the _FakeIsRaceRunning press)

// The last event of a kind at or before t (nullptr: none).
const KindEvent* lastAt(const std::vector<KindEvent>& v, int t) {
    auto it = std::upper_bound(v.begin(), v.end(), t, [](int x, const KindEvent& e) { return x < e.timeMs; });
    return it == v.begin() ? nullptr : &*(it - 1);
}
} // namespace

ReplayLayout replayLayout(OffsetFn fn, std::string* log) {
    ReplayLayout L;
    std::string missing;
    take(&L.appEditor, fn, "CTrackMania", "Editor", 0, &missing);
    take(&L.viewerStatus, fn, "CGameCtnMediaClipViewer", "ViewerStatus", 0, &missing);
    take(&L.viewerPlayer, fn, "CGameCtnMediaClipViewer", "ClipPlayer", 0, &missing);
    take(&L.trackerPlayer, fn, "CGameCtnMediaTracker", "MediaClipPlayer", 0, &missing);
    take(&L.playerLocalGhost, fn, "CGameCtnMediaClipPlayer", "LocalPlayerGhost", 0, &missing);
    take(&L.blockGhost, fn, "CGameCtnMediaBlockGhost", "Ghost", 0, &missing);
    take(&L.mobilId, fn, "CGameMobil", "GameMobilId", 0, &missing);
    take(&L.ghostInputs, fn, "CGameCtnGhost", "EventsDuration", 4, &missing); // the input store follows the duration
    take(&L.ghostRaceTime, fn, "CGameCtnGhost", "RaceTime", 0, &missing);
    if (log) *log = missing.empty() ? std::string("all members found by name") : "not found by name: " + missing;
    return L;
}

LegacyReplayLayout legacyReplayLayout(Mem& m, OffsetFn fn, uint32_t exeTimestamp, uintptr_t exeBase, std::string* log) {
    LegacyReplayLayout L;
    char line[200];
    const LegacyReplayExe* exe = legacyReplayExe(exeTimestamp);
    if (!exe) {
        snprintf(line, sizeof(line), "an exe I have not read (timestamp %08x): no replays", exeTimestamp);
        if (log) *log = line;
        return L;
    }
    // the code bytes in memory: absolute addresses in them are already moved with the image (TMLoader), the call is relative
    const uintptr_t tick = exeBase - 0x400000u + exe->replayTick;
    uint8_t code[0x24] = {}, now[4] = {};
    LegacyReplayCode c;
    if (!m.read(tick, code, sizeof(code)) || !m.read(legacyReplayNowVa(code, static_cast<uint32_t>(tick)), now, sizeof(now)) ||
        !parseLegacyReplayTick(code, now, &c)) {
        snprintf(line, sizeof(line), "%s: the replay tick's code at %08x is not the one I read: no replays", exe->name, static_cast<unsigned>(tick));
        if (log) *log = line;
        return L;
    }
    L.replayTick = tick;
    L.core = c.core;
    L.timer = c.timer;
    L.ghostStart = c.start;
    std::string missing;
    take(&L.ghostMobil, fn, "CGameGhost", "ReplayMobil", 0, &missing);
    take(&L.ghostRaceTime, fn, "CConstructionGhost", "RaceTime", 0, &missing);
    take(&L.gameRecord, fn, "CConstructionGame", "ReplayRecord", 0, &missing);
    take(&L.recordGhosts, fn, "CConstructionReplayRecord", "Ghosts", 0, &missing);
    take(&L.recordEvents, fn, "CConstructionReplayRecord", "EventsDuration", 0, &missing);
    take(&L.appEditor, fn, "CTrackMania", "Editor", 0, &missing);
    take(&L.editorGhostRef, fn, "CConstructionEditorReplay", "GhostRefIndex", 0, &missing);
    L.ok = L.ghostRaceTime >= 0 && L.gameRecord >= 0 && L.recordGhosts >= 0 && L.recordEvents >= 0;
    snprintf(line, sizeof(line), "%s: replay clock core %08x timer +0x%x, ghost start +0x%x; %s%s", exe->name, static_cast<unsigned>(L.core), L.timer,
             L.ghostStart, missing.empty() ? "all members found by name" : "not found by name: ", missing.c_str());
    if (log) *log = std::string(line) + (L.ok ? "" : " (no replays)");
    return L;
}

InputKind inputKind(const std::string& n) {
    if (n == "Accelerate") return InputKind::Accelerate;
    if (n == "Brake") return InputKind::Brake;
    if (n == "Gas") return InputKind::Gas;
    if (n == "Steer") return InputKind::Steer;
    if (n == "SteerLeft") return InputKind::SteerLeft;
    if (n == "SteerRight") return InputKind::SteerRight;
    if (n == "_FakeIsRaceRunning") return InputKind::RaceRunning;
    if (n == "_FakeFinishLine") return InputKind::FinishLine;
    if (n == "Respawn") return InputKind::Respawn;
    return InputKind::Other;
}

bool makeTimeline(const std::vector<RawEvent>& raw, const std::vector<InputKind>& actionKinds, InputTimeline* out) {
    *out = InputTimeline();
    auto kindOf = [&](uint32_t word) {
        const uint32_t a = word >> 24;
        return a < actionKinds.size() ? actionKinds[a] : InputKind::Other;
    };
    // the start: the first press of the start marker (TMInterface's scripted runs: 0xffff later than 100000)
    uint32_t base = kRaceStart, baseTime = 0xffffffffu;
    for (const RawEvent& r : raw)
        if (kindOf(r.word) == InputKind::RaceRunning && (r.word & 0xffffffu) != 0 && r.time < baseTime) baseTime = r.time;
    if (baseTime != 0xffffffffu) base = baseTime;
    for (InputKind k : actionKinds)
        if (k == InputKind::Respawn) out->respawnKnown = true;
    try {
        size_t n[static_cast<int>(InputKind::Count)] = {};
        for (const RawEvent& r : raw) n[static_cast<int>(kindOf(r.word))]++;
        for (int k = 1; k < static_cast<int>(InputKind::Count); k++) out->kinds[k].reserve(n[k]);
        for (const RawEvent& r : raw) {
            const InputKind k = kindOf(r.word);
            if (k == InputKind::Other) continue;
            KindEvent e;
            const int64_t ms = static_cast<int64_t>(r.time) - static_cast<int64_t>(base);
            e.timeMs = static_cast<int>(std::max<int64_t>(-86400000, std::min<int64_t>(86400000, ms)));
            e.value = static_cast<int32_t>((r.word & 0xffffffu) << 8) >> 8;
            if (k == InputKind::Steer) out->analogSteer = true;
            if (k == InputKind::Gas) out->analogGas = true;
            out->kinds[static_cast<int>(k)].push_back(e);
            out->count++;
        }
    } catch (...) { // std::bad_alloc in a 32-bit game: no inputs rather than an exception across the plugin ABI
        *out = InputTimeline();
        return false;
    }
    for (std::vector<KindEvent>& v : out->kinds)
        std::stable_sort(v.begin(), v.end(), [](const KindEvent& a, const KindEvent& b) { return a.timeMs < b.timeMs; });
    for (const KindEvent& e : out->of(InputKind::FinishLine))
        if (e.value != 0) {
            out->finishMs = e.timeMs;
            break;
        }
    return true;
}

int respawnsAt(const InputTimeline& t, int timeMs, std::vector<int>* times) {
    if (times) times->clear();
    if (!t.respawnKnown) return -1;
    int n = 0;
    for (const KindEvent& e : t.of(InputKind::Respawn)) {
        if (e.timeMs > timeMs) break; // sorted by time
        if (e.value == 0 || e.timeMs < 0) continue;
        n++;
        if (times) times->push_back(e.timeMs);
    }
    return n;
}

bool inputsAt(const InputTimeline& t, int timeMs, float* steer, float* gas, float* brake) {
    *steer = *gas = *brake = 0.0f;
    if (t.empty()) return false;
    if (timeMs < 0) return true; // before the start: nothing pressed
    bool accel = false, brk = false, left = false, right = false;
    int accelT = -1, brakeT = -1, gasT = -1, leftT = -1, rightT = -1, steerT = -1;
    float gasA = 0.0f, steerA = 0.0f; // the engine's analog values (before its own negation of the steering)
    if (const KindEvent* e = lastAt(t.of(InputKind::Accelerate), timeMs)) {
        accel = e->value != 0;
        accelT = e->timeMs;
    }
    if (const KindEvent* e = lastAt(t.of(InputKind::Brake), timeMs)) {
        brk = e->value != 0;
        brakeT = e->timeMs;
    }
    if (const KindEvent* e = lastAt(t.of(InputKind::Gas), timeMs)) {
        gasA = static_cast<float>(e->value) / 65536.0f;
        gasT = e->timeMs;
    }
    if (const KindEvent* e = lastAt(t.of(InputKind::Steer), timeMs)) {
        steerA = static_cast<float>(e->value) / 65536.0f;
        steerT = e->timeMs;
    }
    if (const KindEvent* e = lastAt(t.of(InputKind::SteerLeft), timeMs)) {
        left = e->value != 0;
        leftT = e->timeMs;
    }
    if (const KindEvent* e = lastAt(t.of(InputKind::SteerRight), timeMs)) {
        right = e->value != 0;
        rightT = e->timeMs;
    }
    // gas and brake: the newer of the keys and the analog axis wins (a tie goes to a moved axis with no key down)
    int latest = std::max(accelT, brakeT), ev = gasT;
    if (ev == latest && !accel && !brk && std::fabs(gasA) > 0.01f) ev = latest + 1;
    if (ev <= latest) {
        *gas = accel ? 1.0f : 0.0f;
        *brake = brk ? 1.0f : 0.0f;
    } else if (gasA >= 0.3f) {
        *gas = 1.0f;
    } else if (gasA <= -0.3f) {
        *brake = 1.0f;
    }
    latest = std::max(leftT, rightT);
    ev = steerT;
    if (ev == latest && !left && !right && std::fabs(steerA) > 0.01f) ev = latest + 1;
    if (ev <= latest) {
        *steer = left ? -1.0f : (right ? 1.0f : 0.0f);
    } else {
        const float s = -steerA;
        *steer = s < -1.0f ? -1.0f : (s > 1.0f ? 1.0f : s);
    }
    return true;
}

bool readGhostInputs(Mem& m, const IdTable& ids, uintptr_t store, InputTimeline* out) {
    *out = InputTimeline();
    uint32_t count = 0, items = 0, cap = 0, head = 0, nIds = 0, idItems = 0;
    if (!m.get(store, &count) || !m.get(store + 4, &items) || !m.get(store + 8, &cap) || !m.get(store + 0xc, &head)) return false;
    if (count == 0 || count > kMaxEvents || cap < count || cap > 4 * kMaxEvents || head >= cap || items <= 0x10000u) return false;
    if (!m.get(store + 0x2c, &nIds) || nIds == 0 || nIds > kMaxActions || !m.get(store + 0x30, &idItems) || idItems <= 0x10000u) return false;
    try {
        uint32_t idv[kMaxActions] = {};
        if (!m.read(idItems, idv, nIds * 4u)) return false;
        std::vector<InputKind> kinds(nIds);
        bool known = false;
        for (uint32_t i = 0; i < nIds; i++) {
            kinds[i] = inputKind(idName(m, ids, idv[i]));
            known = known || kinds[i] != InputKind::Other;
        }
        if (!known) return false;
        // the ring: logical element k at items[(head + k) % cap], k = 0 the newest
        std::vector<RawEvent> buf(count);
        const uint32_t first = std::min(count, cap - head);
        if (!m.read(items + head * 8u, buf.data(), first * 8u)) return false;
        if (first < count && !m.read(items, buf.data() + first, (count - first) * 8u)) return false;
        // oldest first for makeTimeline: events with the same time keep their order there, and the newest one wins
        std::reverse(buf.begin(), buf.end());
        if (!makeTimeline(buf, kinds, out)) return false;
    } catch (...) {
        *out = InputTimeline();
        return false;
    }
    return !out->empty();
}

bool ReplayWatcher::ghostWithInputs(Mem& m, uintptr_t ghost) {
    uint32_t count = 0, nIds = 0;
    const uintptr_t store = ghost + static_cast<uintptr_t>(L_.ghostInputs);
    return m.get(store, &count) && count > 0 && count <= kMaxEvents && m.get(store + 0x2c, &nIds) && nIds > 0 && nIds <= kMaxActions;
}

uintptr_t ReplayWatcher::pickGhost(Mem& m, uintptr_t clip) {
    // only ghosts that are blocks of the clip: their time (+0x14) is the one the clip writes
    uintptr_t followed = 0;
    {
        uintptr_t ctx = 0, cams = 0;
        uint32_t id = 0;
        if (m.ptr(clip, L_.playerContext, &ctx) && m.ptr(ctx, L_.contextCameras, &cams) &&
            m.get(cams + static_cast<uintptr_t>(L_.camerasFollowed), &id) && id != 0xffffffffu)
            followed = id;
    }
    uintptr_t local = 0;
    if (!m.ptr(clip, L_.playerLocalGhost, &local)) local = 0;
    uintptr_t firstInputs = 0, firstAny = 0, localBlock = 0;
    for (int list : {L_.playerBlocks1, L_.playerBlocks2}) {
        uint32_t n = 0;
        uintptr_t items = 0;
        if (!m.get(clip + static_cast<uintptr_t>(list), &n) || n == 0 || n > 64 || !m.ptr(clip, list + 4, &items)) continue;
        for (uint32_t i = 0; i < n; i++) {
            uintptr_t block = 0, ghost = 0, mobil = 0;
            uint32_t id = 0;
            if (!m.ptr(items, static_cast<int>(i * 4), &block) || !m.isKind(block, "CGameCtnMediaBlockGhost") ||
                !m.ptr(block, L_.blockGhost, &ghost) || !m.isKind(ghost, "CGameCtnGhost"))
                continue;
            const bool inputs = ghostWithInputs(m, ghost);
            if (followed && inputs && m.ptr(ghost, L_.ghostMobil, &mobil) && m.get(mobil + static_cast<uintptr_t>(L_.mobilId), &id) &&
                id == followed)
                return ghost;
            if (!firstAny) firstAny = ghost;
            if (inputs && !firstInputs) firstInputs = ghost;
            if (inputs && ghost == local) localBlock = ghost;
        }
    }
    if (localBlock) return localBlock; // the replay's own driver, when it is one of the clip's ghosts
    return firstInputs ? firstInputs : firstAny;
}

void ReplayWatcher::poll(Mem& m, const IdTable& ids, uintptr_t app) {
    try {
        pollImpl(m, ids, app);
    } catch (...) {
        watching_ = playing_ = editor_ = false;
        ghost_ = 0;
        timeMs_ = -1;
        car_ = Car();
        timeline_ = InputTimeline();
        cachedOk_ = false;
        cachedGhost_ = 0;
    }
}

// The store's header and (names) how many of its action names are known inputs, into source_ (for the log). Never throws.
void ReplayWatcher::describeStore(Mem& m, const IdTable& ids, uintptr_t owner, int offset, bool names) {
    source_.owner = owner;
    source_.offset = offset;
    const uintptr_t store = owner + static_cast<uintptr_t>(offset);
    Source& s = source_;
    s.count = s.items = s.capacity = s.head = s.actions = s.known = 0;
    m.get(store, &s.count);
    m.get(store + 4, &s.items);
    m.get(store + 8, &s.capacity);
    m.get(store + 0xc, &s.head);
    uint32_t idItems = 0;
    if (!m.get(store + 0x2c, &s.actions) || !m.get(store + 0x30, &idItems) || s.actions > kMaxActions || idItems <= 0x10000u || !names || !ids.ok()) return;
    for (uint32_t i = 0; i < s.actions; i++) {
        uint32_t id = 0;
        if (m.get(idItems + i * 4u, &id) && inputKind(idName(m, ids, id)) != InputKind::Other) s.known++;
    }
}

// The inputs of owner (a ghost, or on the 2006 engine the replay record) from its store, read again when the store changes.
bool ReplayWatcher::readInputs(Mem& m, const IdTable& ids, uintptr_t owner, uintptr_t store) {
    uint32_t count = 0, items = 0, head = 0;
    m.get(store, &count);
    m.get(store + 4, &items);
    m.get(store + 0xc, &head);
    const bool changed = owner != cachedGhost_ || items != cachedItems_ || count != cachedCount_ || head != cachedHead_;
    if (changed || (!cachedOk_ && --retryIn_ <= 0)) {
        cachedGhost_ = owner;
        cachedItems_ = items;
        cachedCount_ = count;
        cachedHead_ = head;
        cachedOk_ = readGhostInputs(m, ids, store, &timeline_);
        if (!cachedOk_) {
            timeline_ = InputTimeline();
            retryIn_ = kRetryPolls;
        }
    }
    return cachedOk_;
}

// ESWC, Sunrise, Original (legacyreplay.h): the app's replay record, the ghost that replays (the replay editor's
// followed ghost first), its race time from the core's timer; the inputs only with one ghost (the game drops them
// when a replay has more).
void ReplayWatcher::pollLegacy(Mem& m, const IdTable& ids, uintptr_t app) {
    uintptr_t record = 0;
    if (!LL_.ok || !app || !m.ptr(app, LL_.gameRecord, &record) || !m.isKind(record, "CConstructionReplayRecord")) {
        liveClip_ = 0;
        return;
    }
    uint32_t n = 0;
    uintptr_t items = 0, core = 0;
    if (!m.get(record + static_cast<uintptr_t>(LL_.recordGhosts), &n) || n == 0 || n > 64 || !m.ptr(record, LL_.recordGhosts + 4, &items) ||
        !m.ptr(LL_.core, 0, &core)) {
        stage_ = Stage::NoGhost;
        liveClip_ = 0;
        return;
    }
    int ref = -1;
    uintptr_t ed = 0;
    if (LL_.appEditor >= 0 && m.ptr(app, LL_.appEditor, &ed) && m.isKind(ed, "CConstructionEditorReplay")) {
        editor_ = true;
        int32_t r = -1;
        if (LL_.editorGhostRef >= 0 && m.get(ed + static_cast<uintptr_t>(LL_.editorGhostRef), &r)) ref = r;
    }
    // the clock the ghosts' tick reads: a Time block's timer while one runs, else the game timer
    int32_t now = 0;
    uintptr_t active = 0;
    if (!m.get(core + kLegacyCoreActiveTimer, &active)) return;
    if (!(active ? m.get(active + kLegacyTimerNow, &now) : m.get(core + static_cast<uintptr_t>(LL_.timer) + kLegacyTimerNow, &now))) return;
    uintptr_t ghost = 0;
    int t = 0;
    for (int k = -1; k < static_cast<int>(n) && !ghost; k++) {
        const int i = k < 0 ? ref : k;
        if (i < 0 || i >= static_cast<int>(n) || (k >= 0 && i == ref)) continue;
        uintptr_t g = 0;
        int32_t start = -1;
        if (!m.ptr(items, i * 4, &g) || !m.isKind(g, "CConstructionGhost") || !legacyGhostReplays(m, g, LL_.replayTick, LL_.ghostMobil) ||
            !m.get(g + static_cast<uintptr_t>(LL_.ghostStart), &start) || !legacyReplayTime(now, start, &t))
            continue;
        ghost = g;
    }
    if (!ghost) {
        // ghosts that do not replay: a race of my own records into the app's replay, or none plays yet
        stage_ = Stage::NoGhost;
        editor_ = false;
        liveClip_ = 0;
        return;
    }
    // as the viewer on Forever: only once the time moved, and not after it stood still a while (paused, ended)
    if (ghost != liveClip_) {
        liveClip_ = ghost;
        moved_ = false;
        stillPolls_ = 0;
    } else if (t != liveTime_) {
        moved_ = true;
        stillPolls_ = 0;
    } else if (stillPolls_ < kStillPolls) {
        stillPolls_++;
    }
    liveTime_ = t;
    seenGhost_ = ghost;
    seenTime_ = t;
    stage_ = Stage::Waiting;
    if (!editor_ && (!moved_ || stillPolls_ >= kStillPolls)) return;
    stage_ = Stage::Playing;
    playing_ = true;
    ghost_ = ghost;
    timeMs_ = t;
    // The inputs: only on the record (the ghost tick never reads them, it moves the car from the ghost's samples: ESWC
    // 0x009e3190, Sunrise 0x005212c0, Original 0x00520d60 -> ReplayMobil vtable +0x124, legacyreplay.h). A replay file
    // without them (the games' own Autosaves: EventsDuration 0) has none to show.
    const int storeOff = LL_.recordEvents + 4;
    uint32_t duration = 0;
    m.get(record + static_cast<uintptr_t>(LL_.recordEvents), &duration);
    source_.ghosts = static_cast<int>(n);
    source_.duration = duration;
    describeStore(m, ids, record, storeOff, false);
    if (n != 1) {
        noInputs_ = NoInputs::ManyGhosts;
        return;
    }
    if (duration == 0) {
        noInputs_ = NoInputs::NoEvents;
        return;
    }
    if (!ids.ok()) {
        noInputs_ = NoInputs::NoNames;
        cachedGhost_ = 0;
        return;
    }
    float s = 0, g = 0, b = 0;
    if (!readInputs(m, ids, record, record + static_cast<uintptr_t>(storeOff)) || !inputsAt(timeline_, t, &s, &g, &b)) {
        noInputs_ = source_.count == 0 ? NoInputs::NoEvents : NoInputs::Unreadable;
        if (noInputs_ == NoInputs::Unreadable) describeStore(m, ids, record, storeOff, true);
        return;
    }
    noInputs_ = NoInputs::Shown;
    car_.ok = true;
    car_.steer = s;
    car_.gas = g;
    car_.brake = b;
    watching_ = true;
}

bool ReplayWatcher::ghostRun(Mem& m, std::vector<int>* cps, int* raceTime) const {
    cps->clear();
    *raceTime = -1;
    const int cpOff = legacy_ ? kLegacyGhostCps : L_.ghostCps;
    const int rtOff = legacy_ ? LL_.ghostRaceTime : L_.ghostRaceTime;
    if (!ghost_ || cpOff < 0) return false;
    try {
        if (!Reader::readTimes(m, ghost_ + static_cast<uintptr_t>(cpOff), cps)) return false;
    } catch (...) {
        cps->clear();
        return false;
    }
    int32_t t = -1;
    if (rtOff >= 0 && m.get(ghost_ + static_cast<uintptr_t>(rtOff), &t) && t > 0 && t <= 86400000) *raceTime = t;
    return true;
}

void ReplayWatcher::pollImpl(Mem& m, const IdTable& ids, uintptr_t app) {
    watching_ = false;
    playing_ = false;
    editor_ = false;
    ghost_ = 0;
    timeMs_ = -1;
    car_ = Car();
    stage_ = Stage::None;
    status_ = -1;
    seenGhost_ = 0;
    seenTime_ = -1;
    noInputs_ = NoInputs::Shown;
    source_ = Source();
    if (legacy_) {
        pollLegacy(m, ids, app);
        return;
    }
    if (!app) {
        liveClip_ = 0;
        return;
    }
    uintptr_t viewer = 0, clip = 0, ed = 0;
    int32_t status = 0;
    bool viewerDone = false;
    if (m.ptr(app, L_.appViewer, &viewer) && m.isKind(viewer, "CGameCtnMediaClipViewer") &&
        m.get(viewer + static_cast<uintptr_t>(L_.viewerStatus), &status)) {
        status_ = status;
        if (status == 0) m.ptr(viewer, L_.viewerPlayer, &clip); // 0: it plays
        else viewerDone = true;
    }
    if (!clip && m.ptr(app, L_.appEditor, &ed) && m.isKind(ed, "CGameCtnMediaTracker") && m.ptr(ed, L_.trackerPlayer, &clip)) editor_ = true;
    if (clip && !m.isKind(clip, "CGameCtnMediaClipPlayer")) clip = 0;
    const uintptr_t ghost = clip ? pickGhost(m, clip) : 0;
    int32_t t = 0;
    if (!ghost || !m.get(ghost + static_cast<uintptr_t>(L_.ghostTime), &t) || t < -600000 || t > 86400000) {
        // no clip, or a clip without a ghost (an intro, the map editor's MediaTracker): nothing to show
        stage_ = clip ? Stage::NoGhost : (viewerDone ? Stage::ViewerDone : Stage::None);
        editor_ = false;
        liveClip_ = 0;
        return;
    }
    // the viewer: only once the time moved, and not after it stood still for a while (the clip's time, read from the
    // ghost it moves: another ghost of the same clip, the camera switched, has the same time)
    if (clip != liveClip_) {
        liveClip_ = clip;
        moved_ = false;
        stillPolls_ = 0;
    } else if (t != liveTime_) {
        moved_ = true;
        stillPolls_ = 0;
    } else if (stillPolls_ < kStillPolls) {
        stillPolls_++;
    }
    liveTime_ = t;
    seenGhost_ = ghost;
    seenTime_ = t;
    stage_ = Stage::Waiting;
    if (!editor_ && (!moved_ || stillPolls_ >= kStillPolls)) return;
    stage_ = Stage::Playing;
    playing_ = true;
    ghost_ = ghost;
    timeMs_ = t;
    describeStore(m, ids, ghost, L_.ghostInputs, false);
    if (!ids.ok()) {
        noInputs_ = NoInputs::NoNames;
        cachedGhost_ = 0; // read once the names can be resolved
        return;
    }
    float s = 0, g = 0, b = 0;
    if (!readInputs(m, ids, ghost, ghost + static_cast<uintptr_t>(L_.ghostInputs)) || !inputsAt(timeline_, t, &s, &g, &b)) {
        noInputs_ = source_.count == 0 ? NoInputs::NoEvents : NoInputs::Unreadable;
        if (noInputs_ == NoInputs::Unreadable) describeStore(m, ids, ghost, L_.ghostInputs, true);
        return;
    }
    car_.ok = true;
    car_.steer = s;
    car_.gas = g;
    car_.brake = b;
    watching_ = true;
}

} // namespace ck
