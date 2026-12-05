#include "replayinput.h"

#include <algorithm>
#include <cmath>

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
} // namespace

ReplayLayout replayLayout(OffsetFn fn, std::string* log) {
    ReplayLayout L;
    std::string missing;
    take(&L.appEditor, fn, "CTrackMania", "Editor", 0, &missing);
    take(&L.viewerPlayer, fn, "CGameCtnMediaClipViewer", "ClipPlayer", 0, &missing);
    take(&L.trackerPlayer, fn, "CGameCtnMediaTracker", "MediaClipPlayer", 0, &missing);
    take(&L.playerLocalGhost, fn, "CGameCtnMediaClipPlayer", "LocalPlayerGhost", 0, &missing);
    take(&L.blockGhost, fn, "CGameCtnMediaBlockGhost", "Ghost", 0, &missing);
    take(&L.mobilId, fn, "CGameMobil", "GameMobilId", 0, &missing);
    take(&L.ghostInputs, fn, "CGameCtnGhost", "EventsDuration", 4, &missing); // the input store follows the duration
    if (log) *log = missing.empty() ? std::string("all members found by name") : "not found by name: " + missing;
    return L;
}

InputKind inputKind(const std::string& n) {
    if (n == "Accelerate") return InputKind::Accelerate;
    if (n == "Brake") return InputKind::Brake;
    if (n == "AccelerateReal") return InputKind::AccelerateReal;
    if (n == "BrakeReal") return InputKind::BrakeReal;
    if (n == "Gas") return InputKind::Gas;
    if (n == "Steer") return InputKind::Steer;
    if (n == "SteerLeft") return InputKind::SteerLeft;
    if (n == "SteerRight") return InputKind::SteerRight;
    if (n == "_FakeIsRaceRunning") return InputKind::RaceRunning;
    if (n == "_FakeFinishLine") return InputKind::FinishLine;
    if (n == "_FakeDontInverseAxis") return InputKind::DontInverseAxis;
    return InputKind::Other;
}

InputTimeline makeTimeline(const std::vector<RawInput>& raw) {
    InputTimeline t;
    uint32_t base = kRaceStart;
    for (const RawInput& r : raw) {
        if (inputKind(r.name) == InputKind::RaceRunning && (r.value & 0xffffffu) != 0) {
            base = r.time; // TMInterface's scripted runs: 0xffff later than 100000
            break;
        }
    }
    t.events.reserve(raw.size());
    for (const RawInput& r : raw) {
        InputEvent e;
        e.kind = inputKind(r.name);
        const int64_t ms = static_cast<int64_t>(r.time) - static_cast<int64_t>(base);
        e.timeMs = static_cast<int>(std::max<int64_t>(-86400000, std::min<int64_t>(86400000, ms)));
        e.value = static_cast<int32_t>((r.value & 0xffffffu) << 8) >> 8;
        if (e.kind == InputKind::DontInverseAxis) t.invertAxis = true;
        if (e.kind == InputKind::Steer) t.analogSteer = true;
        if (e.kind == InputKind::Gas) t.analogGas = true;
        if (e.kind == InputKind::FinishLine && t.finishMs < 0 && e.value != 0) t.finishMs = e.timeMs;
        if (e.kind != InputKind::Other) t.events.push_back(e);
    }
    std::stable_sort(t.events.begin(), t.events.end(), [](const InputEvent& a, const InputEvent& b) { return a.timeMs < b.timeMs; });
    return t;
}

bool inputsAt(const InputTimeline& t, int timeMs, float* steer, float* gas, float* brake) {
    *steer = *gas = *brake = 0.0f;
    if (t.events.empty()) return false;
    bool accel = false, brk = false, left = false, right = false;
    int accelT = -1, brakeT = -1, gasT = -1, leftT = -1, rightT = -1, steerT = -1;
    float gasA = 0.0f, steerA = 0.0f; // the engine's analog values (before its own negation of the steering)
    const float axis = t.invertAxis ? -1.0f : 1.0f;
    for (const InputEvent& e : t.events) {
        if (e.timeMs > timeMs) break;
        const bool on = e.value != 0;
        // the "Real" pedals: pressed while the high half of the value is 1 (TMNF-C wr_replay, gbxtools)
        const bool realOn = ((static_cast<uint32_t>(e.value) >> 16) & 0xffu) == 1u;
        switch (e.kind) {
        case InputKind::Accelerate: accel = on; accelT = e.timeMs; break;
        case InputKind::AccelerateReal: accel = realOn; accelT = e.timeMs; break;
        case InputKind::Brake: brk = on; brakeT = e.timeMs; break;
        case InputKind::BrakeReal: brk = realOn; brakeT = e.timeMs; break;
        case InputKind::Gas: gasA = axis * static_cast<float>(e.value) / 65536.0f; gasT = e.timeMs; break;
        case InputKind::Steer: steerA = axis * static_cast<float>(e.value) / 65536.0f; steerT = e.timeMs; break;
        case InputKind::SteerLeft: left = on; leftT = e.timeMs; break;
        case InputKind::SteerRight: right = on; rightT = e.timeMs; break;
        default: break;
        }
    }
    if (timeMs < 0) return true; // before the start: nothing pressed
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
    std::vector<uint32_t> idv(nIds);
    if (!m.read(idItems, idv.data(), nIds * 4u)) return false;
    std::vector<std::string> names(nIds);
    bool known = false;
    for (uint32_t i = 0; i < nIds; i++) {
        names[i] = idName(m, ids, idv[i]);
        known = known || inputKind(names[i]) != InputKind::Other;
    }
    if (!known) return false;
    // the ring: logical element k at items[(head + k) % cap], k = 0 the newest
    std::vector<uint32_t> buf(static_cast<size_t>(count) * 2);
    const uint32_t first = std::min(count, cap - head);
    if (!m.read(items + head * 8u, buf.data(), first * 8u)) return false;
    if (first < count && !m.read(items, buf.data() + first * 2u, (count - first) * 8u)) return false;
    std::vector<RawInput> raw;
    raw.reserve(count);
    for (uint32_t k = count; k-- > 0;) {
        const uint32_t time = buf[k * 2], word = buf[k * 2 + 1];
        const uint32_t action = word >> 24;
        raw.push_back({time, word & 0xffffffu, action < nIds ? names[action] : std::string()});
    }
    *out = makeTimeline(raw);
    return !out->empty();
}

bool ReplayWatcher::ghostWithInputs(Mem& m, uintptr_t ghost) {
    uint32_t count = 0, nIds = 0;
    const uintptr_t store = ghost + static_cast<uintptr_t>(L_.ghostInputs);
    return m.get(store, &count) && count > 0 && count <= kMaxEvents && m.get(store + 0x2c, &nIds) && nIds > 0 && nIds <= kMaxActions;
}

uintptr_t ReplayWatcher::pickGhost(Mem& m, uintptr_t clip) {
    // the car the game cameras follow
    uintptr_t ctx = 0, cams = 0;
    uint32_t followed = 0;
    const bool haveFollowed = m.ptr(clip, L_.playerContext, &ctx) && m.ptr(ctx, L_.contextCameras, &cams) &&
                              m.get(cams + static_cast<uintptr_t>(L_.camerasFollowed), &followed) && followed != 0xffffffffu;
    uintptr_t firstInputs = 0, firstAny = 0;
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
            if (haveFollowed && inputs && m.ptr(ghost, L_.ghostMobil, &mobil) && m.get(mobil + static_cast<uintptr_t>(L_.mobilId), &id) &&
                id == followed)
                return ghost;
            if (!firstAny) firstAny = ghost;
            if (inputs && !firstInputs) firstInputs = ghost;
        }
    }
    uintptr_t local = 0;
    if (m.ptr(clip, L_.playerLocalGhost, &local) && m.isKind(local, "CGameCtnGhost") && ghostWithInputs(m, local)) return local;
    return firstInputs ? firstInputs : firstAny;
}

void ReplayWatcher::poll(Mem& m, const IdTable& ids, uintptr_t app) {
    watching_ = false;
    editor_ = false;
    clip_ = 0;
    ghost_ = 0;
    timeMs_ = -1;
    car_ = Car();
    if (!app) return;
    uintptr_t viewer = 0, clip = 0, ed = 0;
    if (m.ptr(app, L_.appViewer, &viewer) && m.isKind(viewer, "CGameCtnMediaClipViewer")) m.ptr(viewer, L_.viewerPlayer, &clip);
    if (!clip && m.ptr(app, L_.appEditor, &ed) && m.isKind(ed, "CGameCtnMediaTracker") && m.ptr(ed, L_.trackerPlayer, &clip)) editor_ = true;
    if (clip && !m.isKind(clip, "CGameCtnMediaClipPlayer")) clip = 0;
    if (!clip) {
        editor_ = false;
        return;
    }
    clip_ = clip;
    const uintptr_t ghost = pickGhost(m, clip);
    if (!ghost) return;
    ghost_ = ghost;
    int32_t t = 0;
    if (!m.get(ghost + static_cast<uintptr_t>(L_.ghostTime), &t) || t < -600000 || t > 86400000) return;
    timeMs_ = t;
    if (!ids.ok()) {
        cachedGhost_ = 0; // read once the names can be resolved
        return;
    }
    const uintptr_t store = ghost + static_cast<uintptr_t>(L_.ghostInputs);
    uint32_t count = 0, items = 0;
    m.get(store, &count);
    m.get(store + 4, &items);
    if (ghost != cachedGhost_ || items != cachedItems_ || count != cachedCount_) {
        cachedGhost_ = ghost;
        cachedItems_ = items;
        cachedCount_ = count;
        cachedOk_ = readGhostInputs(m, ids, store, &timeline_);
        if (!cachedOk_) timeline_ = InputTimeline();
    }
    if (!cachedOk_) return;
    float s = 0, g = 0, b = 0;
    if (!inputsAt(timeline_, t, &s, &g, &b)) return;
    car_.ok = true;
    car_.steer = s;
    car_.gas = g;
    car_.brake = b;
    watching_ = true;
}

} // namespace ck
