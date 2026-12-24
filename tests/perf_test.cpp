// Tests of the Horizon Performance plugin without a game.
//
//   perf_test unit                         statistics, limiter maths, state cache, benchmark request, files,
//                                          shader cache (keys, files, the hook on stand-ins for the exe's D3DX)
//   perf_test host <dir> <out.txt> [shot.png] [stall]
//       The real host (test mode) with the performance plugin installed in <dir>, a D3D9 device made like the
//       game's (HAL, mixed vertex processing), 150 frames of a test scene with repeated states, locks and an
//       event query polled like the engine's GPU sync. Writes the scene checksum and the measured frame time
//       to <out.txt>; with "stall" the main thread also sleeps 2.5 s once (the hang log must catch it).
//       With "series" the plugin also runs a benchmark series (request in "now" mode, 4 sets, 1 s windows) and the
//       series file, the per-run files and the restored options are checked.
//   perf_test compare <a.txt> <b.txt>      same scene checksum (the state filter changes nothing on screen)
//   perf_test limit <a.txt> <fps>          measured average frame time within 4 % of 1000/fps
// Exit code 0 = passed.
#include <windows.h>

#include <algorithm>
#include <d3d9.h>
#include <wincodec.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../plugins/performance/cpuprof.h"
#include "../plugins/performance/gpusync.h"
#include "../plugins/performance/perf_core.h"
#include "../plugins/performance/series.h"
#include "../plugins/performance/shadercache.h"
#include "common/json.h"

static int g_failed = 0, g_passed = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (cond) g_passed++;                                          \
        else {                                                         \
            g_failed++;                                                \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);     \
        }                                                              \
    } while (0)
static bool approx(double a, double b, double eps) { return std::fabs(a - b) <= eps; }

// ------------------------------------------------------------------ unit
static void testStats() {
    using namespace perf;
    // 1000 frames: 990 at 10 ms, 10 at 50 ms
    std::vector<FrameSample> f(1000);
    for (size_t i = 0; i < f.size(); i++) {
        f[i].frameMs = i % 100 == 99 ? 50.0 : 10.0;
        f[i].presentMs = 2;
        f[i].cpuMs = f[i].frameMs - 2;
    }
    Summary s = summarize(f);
    CHECK(s.frames == 1000);
    CHECK(approx(s.avgMs, (990 * 10.0 + 10 * 50.0) / 1000, 1e-9));
    CHECK(approx(s.medianMs, 10, 1e-9));
    CHECK(approx(s.p99Ms, 10, 1e-9));   // rank 990 is still 10 ms
    CHECK(approx(s.p999Ms, 50, 1e-9));
    CHECK(approx(s.maxMs, 50, 1e-9));
    CHECK(approx(s.low1Fps, 20, 1e-9));  // slowest 10 frames average 50 ms
    CHECK(approx(s.low01Fps, 20, 1e-9)); // slowest 1 frame: 50 ms
    CHECK(s.stutters == 10);           // > 2 x median
    CHECK(approx(s.presentMsAvg, 2, 1e-9));
    CHECK(s.drawsPerFrame < 0);        // counting was off
    CHECK(approx(s.seconds, 10.4, 1e-9));

    // empty and single frame
    CHECK(summarize({}).frames == 0);
    std::vector<FrameSample> one(1);
    one[0].frameMs = 16;
    s = summarize(one);
    CHECK(approx(s.avgFps, 62.5, 1e-9) && s.stutters == 0 && approx(s.low01Fps, 62.5, 1e-9));

    // calls per frame
    std::vector<FrameSample> c(4);
    for (auto& x : c) {
        x.frameMs = 5;
        x.hasCalls = true;
        x.calls.draws = 100;
        x.calls.drawsUP = 20;
    }
    CHECK(approx(summarize(c).drawsPerFrame, 120, 1e-9));

    // summarizeLast reads the ring in place: the same numbers as from a copy, also after the ring wrapped
    FrameRing ring(300);
    for (size_t i = 0; i < 1000; i++) {
        FrameSample x;
        x.frameMs = 5.0 + static_cast<double>(i % 7) + (i % 90 == 0 ? 40.0 : 0.0);
        x.presentMs = 1;
        x.cpuMs = x.frameMs - 1;
        x.skip = i % 11 == 0 ? kSkipLoading : 0;
        x.hasCalls = i % 2 == 0;
        x.calls.draws = static_cast<uint32_t>(i);
        ring.push(x);
    }
    for (size_t n : {size_t(0), size_t(1), size_t(50), size_t(300), size_t(5000)}) {
        const Summary a = summarize(ring.last(n)), b = summarizeLast(ring, n);
        CHECK(a.frames == b.frames && a.skipped == b.skipped && a.stutters == b.stutters);
        CHECK(a.avgMs == b.avgMs && a.medianMs == b.medianMs && a.maxMs == b.maxMs && a.low1Fps == b.low1Fps);
        CHECK(a.cpuMsAvg == b.cpuMsAvg && a.drawsPerFrame == b.drawsPerFrame);
    }
    CHECK(summarizeLast(ring, 300).skipped > 0);

    // percentile edge cases
    std::vector<double> v = {1, 2, 3, 4};
    CHECK(percentileSorted(v, 50) == 2 && percentileSorted(v, 75) == 3 && percentileSorted(v, 100) == 4 && percentileSorted(v, 0) == 1);
}

static void testRing() {
    perf::FrameRing r(4);
    for (int i = 1; i <= 6; i++) {
        perf::FrameSample s;
        s.frameMs = i;
        r.push(s);
    }
    CHECK(r.size() == 4);
    CHECK(r.at(0).frameMs == 3 && r.newest().frameMs == 6);
    auto l = r.last(2);
    CHECK(l.size() == 2 && l[0].frameMs == 5 && l[1].frameMs == 6);
    CHECK(r.last(10).size() == 4);
}

// The limiter loop as the plugin runs it: the game works `work(i)` seconds, Present returns (with V-Sync: at the
// next vertical blank of a `vblank`-second display), the pacer says until when to wait. Returns the average fps
// and the average wait per frame.
struct PaceRun {
    double fps = 0, waitMs = 0;
};
template <class Work>
static PaceRun simulatePacer(double limitFps, int frames, Work work, double vblank = 0) {
    perf::Pacer p;
    p.setFps(limitFps);
    double t = 1.0, wait = 0, first = 0;
    for (int i = 0; i < frames; i++) {
        t += work(i);
        if (vblank > 0) t = std::ceil(t / vblank - 1e-9) * vblank + 0.00005; // Present returns just after the blank
        if (i == 10) first = t;                                                 // the first frames only settle
        const double until = p.next(t);
        if (until > t) {
            if (i >= 10) wait += until - t;
            t = until;
        }
    }
    PaceRun r;
    r.fps = (frames - 10) / (t - first);
    r.waitMs = wait * 1000.0 / (frames - 10);
    return r;
}

static void testPacer() {
    perf::Pacer p;
    CHECK(p.next(5.0) == 5.0); // off: no wait
    p.setFps(100);             // 10 ms
    CHECK(approx(p.next(0.0), 0.0, 1e-12)); // the first frame never waits: the grid starts there
    // a frame that took 4 ms waits until the next grid point
    CHECK(approx(p.next(0.004), 0.010, 1e-12));
    // 2 ms of work: waits until the next grid point
    CHECK(approx(p.next(0.012), 0.020, 1e-12));
    // late by 3 ms: no wait at all, the grid stays (deadline 0.030 in the past)
    CHECK(p.next(0.033) <= 0.033);
    // the next frame may catch up those 3 ms: its slot is 0.040
    CHECK(approx(p.next(0.035), 0.040, 1e-12));
    // a hitch of 50 ms: no wait, no burst of catch-up frames, a new grid from now
    CHECK(p.next(0.090) <= 0.090);
    CHECK(approx(p.next(0.0905), 0.100, 1e-12));
    p.reset();
    CHECK(approx(p.next(1.0), 1.0, 1e-12));
    CHECK(approx(p.next(1.001), 1.010, 1e-12));

    // The report of 2026-11-13: 144 Hz monitor, limit 144, the game at ~10 ms a frame (100 fps). The limiter
    // must not take anything away: ~100 fps, no wait. (Before the fix: a whole period every frame, ~59 fps.)
    PaceRun r = simulatePacer(144, 2000, [](int) { return 0.010; });
    CHECK(approx(r.fps, 100, 1.0) && r.waitMs < 0.01);
    // the same with the logged frame (game 8.98 ms + Present 3.42 ms): 81 fps, not 52
    r = simulatePacer(144, 2000, [](int) { return 0.01240; });
    CHECK(approx(r.fps, 80.6, 1.0) && r.waitMs < 0.01);
    // a game that is sometimes faster, sometimes slower than the limit (5 / 9 ms): never below what it does alone
    r = simulatePacer(144, 2000, [](int i) { return i % 2 ? 0.009 : 0.005; });
    CHECK(r.fps >= 1000.0 / 7.0 - 1.0 && r.fps <= 144.5);
    // faster than the limit: exactly the limit
    r = simulatePacer(144, 2000, [](int) { return 0.003; });
    CHECK(approx(r.fps, 144, 0.5) && r.waitMs > 3.5);
    // V-Sync on at 143.86 Hz (the monitor's real rate) with the limit at 144: each Present returns at a blank a hair
    // later than the limiter's grid. The limiter must never wait (a wait of a period would miss the next blank and
    // halve the rate to 72 fps).
    r = simulatePacer(144, 3000, [](int) { return 0.004; }, 1.0 / 143.86);
    CHECK(approx(r.fps, 143.86, 0.5) && r.waitMs < 0.01);
    // V-Sync at 144 Hz, the game at 10 ms: V-Sync alone makes it 72 fps (every second blank); the limiter adds nothing
    r = simulatePacer(144, 3000, [](int) { return 0.010; }, 1.0 / 144.0);
    CHECK(approx(r.fps, 72, 0.5) && r.waitMs < 0.01);
}

static void testStateCache() {
    perf::StateCache c;
    CHECK(!c.renderStateSame(7, 1)); // unknown at first: never filtered
    c.setRenderState(7, 1);
    CHECK(c.renderStateSame(7, 1));
    CHECK(!c.renderStateSame(7, 0));
    CHECK(!c.renderStateSame(300, 0)); // out of range: never filtered
    c.setRenderState(300, 0);
    c.setSamplerState(0, 5, 2);
    CHECK(c.samplerStateSame(0, 5, 2) && !c.samplerStateSame(1, 5, 2));
    c.setSamplerState(257, 5, 2); // vertex sampler 1
    CHECK(c.samplerStateSame(257, 5, 2) && !c.samplerStateSame(258, 5, 2));
    CHECK(perf::StateCache::samplerSlot(256) == 16 && perf::StateCache::samplerSlot(260) == 20 && perf::StateCache::samplerSlot(16) == -1);
    c.setSamplerState(100, 1, 1); // not a sampler: ignored
    CHECK(!c.samplerStateSame(100, 1, 1));
    int tex = 0, vs = 0;
    c.setTexture(3, &tex);
    CHECK(c.textureSame(3, &tex) && !c.textureSame(3, nullptr) && !c.textureSame(2, &tex));
    c.setTexture(3, nullptr);
    CHECK(c.textureSame(3, nullptr));
    c.setVertexShader(&vs);
    CHECK(c.vertexShaderSame(&vs) && !c.pixelShaderSame(nullptr));
    c.setStageState(1, 4, 9);
    CHECK(c.stageStateSame(1, 4, 9) && !c.stageStateSame(1, 4, 8) && !c.stageStateSame(8, 4, 9));
    c.forgetPointers();
    CHECK(!c.textureSame(3, nullptr) && !c.vertexShaderSame(&vs));
    CHECK(c.renderStateSame(7, 1)); // values survive forgetPointers
    c.invalidate();
    CHECK(!c.renderStateSame(7, 1) && !c.samplerStateSame(0, 5, 2) && !c.stageStateSame(1, 4, 9));
}

static void testRequest() {
    perf::BenchRequest r;
    std::string why;
    CHECK(perf::parseBenchRequest(
        R"({"version":1,"mode":"map","map":"C:\\maps\\A01.Challenge.Gbx","seconds":30,"warmup":5,"label":"state cache!","runs":3,"returnToMenu":false})",
        r, why));
    CHECK(r.mode == "map" && r.map == "C:\\maps\\A01.Challenge.Gbx" && r.seconds == 30 && r.warmup == 5 && r.runs == 3 && !r.returnToMenu);
    CHECK(r.label == "state_cache_");
    CHECK(perf::parseBenchRequest(R"({"version":1,"mode":"replay"})", r, why) && r.mode == "replay" && r.runs == 1);
    CHECK(!perf::parseBenchRequest(R"({"version":1,"mode":"map"})", r, why));          // no map
    CHECK(!perf::parseBenchRequest(R"({"version":2,"mode":"replay"})", r, why));        // newer format
    CHECK(!perf::parseBenchRequest(R"({"version":1,"mode":"replay","runs":50})", r, why));
    CHECK(!perf::parseBenchRequest(R"({"version":1,"mode":"replay","seconds":1})", r, why));
    CHECK(!perf::parseBenchRequest("not json", r, why) && !why.empty());
    CHECK(!perf::parseBenchRequest("[1,2]", r, why));
    CHECK(perf::safeLabel("") == "run" && perf::safeLabel("..\\x") == "x" && perf::safeLabel(std::string(80, 'a')).size() == 40);
}

static void testFiles() {
    std::vector<perf::FrameSample> f(3);
    f[0].frameMs = 10;
    f[1].frameMs = 12;
    f[1].hasCalls = true;
    f[1].calls.draws = 590;
    f[2].frameMs = 30;
    const std::string csv = perf::framesCsv(f);
    CHECK(csv.find("frame,frame_ms,present_ms") == 0);
    CHECK(csv.find("\n1,12.000,") != std::string::npos && csv.find(",590,") != std::string::npos);
    size_t lines = 0;
    for (char ch : csv) lines += ch == '\n';
    CHECK(lines == 4);
    // every line has the same number of columns
    size_t cols = 0, pos = 0;
    bool same = true;
    while (pos < csv.size()) {
        const size_t e = csv.find('\n', pos);
        size_t n = 1;
        for (size_t i = pos; i < e; i++) n += csv[i] == ',';
        if (!cols) cols = n;
        same = same && n == cols;
        pos = e + 1;
    }
    CHECK(same && cols == 34);
    perf::ResultMeta m;
    m.game = "tmnf";
    m.label = "baseline";
    m.request = "map";
    m.started = "2026-11-11T14:00:00";
    m.options = {{"limitFps", "0"}, {"filter", "1"}};
    const std::string js = perf::summaryJson(perf::summarize(f), m);
    CHECK(js.find("\"game\": \"tmnf\"") != std::string::npos);
    CHECK(js.find("\"frames\": 3") != std::string::npos);
    CHECK(js.find("\"options\": {\"limitFps\": 0, \"filter\": 1}") != std::string::npos);
    CHECK(js.find("\"drawsPerFrame\": 590.0") != std::string::npos);
}

// ---- benchmark series: state machine against a fake host
struct FakeIO : perf::SeriesIO {
    std::vector<perf::SeriesOptions> applied;
    std::vector<std::string> labels;
    std::vector<int> runNos;
    std::vector<size_t> frameCounts;
    std::string blockFilter;
    bool finishedCalled = false, completed = false;
    std::string why;
    void apply(const perf::SeriesOptions& o) override { applied.push_back(o); }
    std::string unavailable(const perf::SeriesOptions& o) override { return o.filter ? blockFilter : std::string(); }
    std::string note(const perf::SeriesOptions& o) override { return o.affinity ? "no hybrid CPU found: all cores" : ""; }
    std::string isoNow() override { return "2026-11-12T10:00:00"; }
    void runDone(perf::SeriesRun& r, const std::vector<perf::FrameSample>& frames) override {
        labels.push_back(r.label);
        runNos.push_back(r.run);
        frameCounts.push_back(frames.size());
        r.file = "f" + std::to_string(labels.size()) + ".json";
    }
    void finished(bool c, const std::string& w) override {
        finishedCalled = true;
        completed = c;
        why = w;
    }
};

// 10 ms frames until the series ends (or maxMs of fake time passed)
static double driveSeries(perf::Series& s, FakeIO& io, double t, double maxMs) {
    const double end = t + maxMs;
    while (s.active() && t < end) {
        perf::FrameSample f;
        f.frameMs = 10;
        t += 10;
        s.tick(t, &f, io);
    }
    return t;
}

static perf::SeriesSet mkSet(const char* label, int priority, int filter, int vsync) {
    perf::SeriesSet s;
    s.label = label;
    s.options.priority = priority;
    s.options.filter = filter;
    s.options.vsync = vsync;
    return s;
}

static void testSeries() {
    // rotation: every round starts one set later
    const std::vector<perf::SeriesStep> o = perf::seriesOrder(3, 1, 1);
    CHECK(o.size() == 6);
    const int want[6] = {0, 1, 2, 1, 2, 0};
    bool same = o.size() == 6;
    for (size_t i = 0; same && i < 6; i++) same = o[i].set == want[i];
    CHECK(same);
    CHECK(o[0].warmup && o[2].warmup && !o[3].warmup && o[3].run == 1 && o[5].run == 1);
    CHECK(perf::seriesOrder(0, 3, 1).empty());

    // request parsing: defaults, custom sets, errors
    perf::BenchRequest r;
    std::string why;
    CHECK(perf::parseBenchRequest(R"({"version":1,"series":{"replay":"x.Replay.Gbx","runs":3,"warmup":1}})", r, why) && r.series);
    CHECK(r.series->sets.size() == 7 && r.series->sets[0].label == "baseline" && r.series->sets[0].options.allOff());
    CHECK(r.series->sets[1].options.limitFps == 120 && r.series->sets[1].options.vsync == 1);
    CHECK(r.series->sets[2].options.priority == 2 && r.series->sets[3].options.affinity == 2 && r.series->sets[4].options.filter == 1);
    CHECK(r.series->sets[5].options.fineTimer == 1 && r.series->sets[6].options.powerThrottlingOff == 1);
    CHECK(r.series->where == "replay" && r.series->seconds == 20 && r.series->settle == 2 && r.mode == "replay" && r.runs == 3);
    CHECK(perf::parseBenchRequest(R"({"version":1,"series":{"map":"C:\\m.Challenge.Gbx","seconds":1,"settle":0.5,
        "sets":[{"label":"a"},{"label":"b","options":{"priority":2,"fineTimer":true}}]}})", r, why));
    CHECK(r.series->where == "map" && r.mode == "map" && r.series->sets.size() == 2 && r.series->sets[1].options.fineTimer == 1);
    // the smoothing switches (docs/performance-smooth.md) can be set per set
    CHECK(perf::parseBenchRequest(R"({"version":1,"series":{"mode":"now","sets":[{"label":"base"},
        {"label":"smooth","options":{"threadCores":1,"timer1ms":1,"mmcss":true}}]}})", r, why));
    CHECK(r.series->sets.size() == 2 && r.series->sets[0].options.allOff() && r.series->sets[1].options.threadCores == 1 &&
          r.series->sets[1].options.timer1ms == 1 && r.series->sets[1].options.mmcss == 1);
    CHECK(perf::seriesOptionsJson(r.series->sets[1].options).find("\"threadCores\": 1, \"timer1ms\": 1, \"mmcss\": 1") != std::string::npos);
    CHECK(!perf::parseBenchRequest(R"({"version":1,"series":{"sets":[{"label":"a","options":{"mmcss":2}}]}})", r, why));
    CHECK(!perf::parseBenchRequest(R"({"version":1,"series":{"sets":[{"label":"a","options":{"turbo":1}}]}})", r, why));
    CHECK(why.find("turbo") != std::string::npos);
    CHECK(!perf::parseBenchRequest(R"({"version":1,"series":{"sets":[{"label":"a"},{"label":"a"}]}})", r, why));
    CHECK(!perf::parseBenchRequest(R"({"version":1,"series":{"mode":"map"}})", r, why));
    CHECK(!perf::parseBenchRequest(R"({"version":1,"series":{"runs":0}})", r, why));
    CHECK(!perf::parseBenchRequest(R"({"version":1,"series":{"sets":[{"label":"a","options":{"limitFps":5}}]}})", r, why));

    // full run: 3 sets, the third needs a restart (V-Sync only); 1 warm-up + 2 runs
    {
        perf::SeriesPlan plan;
        plan.where = "now";
        plan.seconds = 1;
        plan.settle = 0.2;
        plan.runs = 2;
        plan.warmup = 1;
        plan.sets = {mkSet("baseline", 0, 0, 0), mkSet("prio", 2, 0, 0), mkSet("vs", 0, 0, 1)};
        perf::SeriesOptions user;
        user.limitFps = 60;
        user.priority = 1;
        user.vsync = 0;
        FakeIO io;
        perf::Series s;
        std::string w;
        CHECK(s.start(plan, perf::SeriesCaps{}, user, 0, io, w));
        CHECK(s.progress() == "Benchmark Warmup 1/2: baseline");
        CHECK(io.applied.size() == 1 && io.applied[0].allOff()); // the user's limit and priority are not carried into the baseline
        driveSeries(s, io, 0, 60000);
        CHECK(s.phase() == perf::Series::Phase::Done && io.finishedCalled && io.completed);
        const char* wl[6] = {"baseline", "prio", "prio", "baseline", "baseline", "prio"};
        const int wn[6] = {0, 0, 1, 1, 2, 2};
        bool ok = io.labels.size() == 6;
        for (size_t i = 0; ok && i < 6; i++) ok = io.labels[i] == wl[i] && io.runNos[i] == wn[i];
        CHECK(ok); // interleaved: baseline is first, then second, then first again
        bool frames = true;
        for (size_t n : io.frameCounts) frames = frames && n >= 90 && n <= 100;
        CHECK(frames);
        // every window switched the options (6), the last call put the user's own back
        CHECK(io.applied.size() == 7);
        CHECK(io.applied.back() == user);
        CHECK(io.applied[1].priority == 2 && io.applied[1].limitFps == 0);
        // the restart-only set is reported, not run
        bool skipped = false;
        for (const auto& x : s.runs())
            if (x.skipped && x.label == "vs" && x.skipReason == "needs restart: vsync") skipped = true;
        CHECK(skipped);
        CHECK(s.activeSets().size() == 2);
        perf::SeriesMeta m;
        m.stamp = "20261112-100000";
        m.game = "tmnf";
        m.gpu = "Test GPU";
        m.cpu = "Test CPU";
        m.resolution = "1920x1080";
        m.completed = true;
        const std::string js = perf::seriesJson(plan, s.activeSets(), s.runs(), m);
        CHECK(js.find("\"kind\": \"series\"") != std::string::npos && js.find("\"gpu\": \"Test GPU\"") != std::string::npos);
        CHECK(js.find("\"status\": \"skipped\"") != std::string::npos && js.find("needs restart: vsync") != std::string::npos);
        CHECK(js.find("\"warmup\": true") != std::string::npos && js.find("\"file\": \"f3.json\"") != std::string::npos);
        horizon::Json parsed;
        std::string err;
        CHECK(horizon::JsonParser::parse(js, parsed, err));
        const horizon::Json* runs = parsed.get("runs");
        CHECK(runs && runs->arr.size() == 6);
    }

    // a set the plugin finds unavailable after the settle time (state filter blocked) is skipped once, then silently
    {
        perf::SeriesPlan plan;
        plan.where = "now";
        plan.seconds = 1;
        plan.settle = 0.1;
        plan.runs = 2;
        plan.warmup = 0;
        plan.sets = {mkSet("baseline", 0, 0, 0), mkSet("filt", 0, 1, 0)};
        FakeIO io;
        io.blockFilter = "a wrapper d3d9.dll is in use";
        perf::Series s;
        std::string w;
        CHECK(s.start(plan, perf::SeriesCaps{}, perf::SeriesOptions{}, 0, io, w));
        CHECK(s.progress() == "Benchmark 1/4: baseline, Lauf 1/2");
        driveSeries(s, io, 0, 60000);
        CHECK(io.completed && io.labels.size() == 2 && io.labels[0] == "baseline" && io.labels[1] == "baseline");
        int skips = 0;
        for (const auto& x : s.runs())
            if (x.skipped && x.label == "filt" && x.skipReason == "a wrapper d3d9.dll is in use") skips++;
        CHECK(skips == 1);
        CHECK(io.applied.back().allOff()); // user options (all off here) restored
    }

    // only restart-only sets: nothing to run
    {
        perf::SeriesPlan plan;
        plan.where = "now";
        plan.sets = {mkSet("vs", 0, 0, 1)};
        FakeIO io;
        perf::Series s;
        std::string w;
        CHECK(!s.start(plan, perf::SeriesCaps{}, perf::SeriesOptions{}, 0, io, w) && !w.empty());
        // V-Sync already off in the running game: the same set needs no restart and runs
        perf::SeriesOptions user;
        user.vsync = 1;
        perf::SeriesCaps caps;
        caps.vsyncInEffect = 1;
        CHECK(s.start(plan, caps, user, 0, io, w));
    }

    // abort and pause: options are put back, windows restart after a pause
    {
        perf::SeriesPlan plan;
        plan.where = "replay";
        plan.seconds = 1;
        plan.settle = 0.1;
        plan.runs = 1;
        plan.warmup = 0;
        plan.sets = {mkSet("baseline", 0, 0, 0), mkSet("prio", 2, 0, 0)};
        perf::SeriesOptions user;
        user.fineTimer = 1;
        FakeIO io;
        perf::Series s;
        std::string w;
        CHECK(s.start(plan, perf::SeriesCaps{}, user, 0, io, w));
        double t = driveSeries(s, io, 0, 500); // inside the first window
        s.pause();
        CHECK(s.waiting() && s.active());
        perf::FrameSample f;
        f.frameMs = 10;
        s.tick(t + 10, &f, io); // ignored while waiting
        CHECK(io.labels.empty());
        s.resume(t + 5000);
        t = driveSeries(s, io, t + 5000, 60000);
        CHECK(io.completed && io.labels.size() == 2 && io.frameCounts[0] >= 90 && io.frameCounts[0] <= 100);

        FakeIO io2;
        perf::Series s2;
        CHECK(s2.start(plan, perf::SeriesCaps{}, user, 0, io2, w));
        driveSeries(s2, io2, 0, 300);
        s2.abort("the race ended", io2);
        CHECK(s2.phase() == perf::Series::Phase::Aborted && io2.finishedCalled && !io2.completed && io2.why == "the race ended");
        CHECK(io2.applied.back() == user);
        CHECK(!s2.active());
    }
}

// Stutters at high frame rates, frames that are not gameplay, and the start condition of a launcher request.
static void testSkipAndStart() {
    using namespace perf;
    // 400 fps menu: 5-6 ms frames are not stutters any more (2x the median alone counted them), 12 ms ones are
    std::vector<FrameSample> f(1000);
    for (auto& x : f) x.frameMs = 2.5;
    for (int i = 0; i < 100; i++) f[i * 10].frameMs = 6.0;
    for (int i = 0; i < 5; i++) f[i * 10 + 5].frameMs = 12.0;
    Summary s = summarize(f);
    CHECK(s.stutters == 5);
    CHECK(isStutter(40, 16.7) && !isStutter(30, 16.7) && !isStutter(8, 2.5) && isStutter(9, 2.5));
    // background, device lost, settle and loading frames are left out of the statistics
    f.assign(100, FrameSample{});
    for (auto& x : f) x.frameMs = 10;
    f[0].frameMs = 900;
    f[0].skip = kSkipUnfocused;
    f[1].frameMs = 400;
    f[1].skip = kSkipSettle;
    f[2].frameMs = 300;
    f[2].skip = kSkipLoading;
    f[3].frameMs = 1;
    f[3].skip = kSkipLost;
    s = summarize(f);
    CHECK(s.frames == 96 && s.skipped == 4 && s.stutters == 0 && approx(s.maxMs, 10, 1e-9));
    // a series window ignores loading (the scene check covers it), the statistics do not
    s = summarize(f, kSkipSeries);
    CHECK(s.frames == 97 && s.skipped == 3 && approx(s.maxMs, 300, 1e-9));

    // start condition
    CHECK(benchStartBy("replay", HORIZON_STATE_REPLAY, false) == StartBy::Scene);
    CHECK(benchStartBy("replay", HORIZON_STATE_LOADING, false) == StartBy::None); // ESWC before the clip viewer fix, Sunrise
    CHECK(benchStartBy("replay", HORIZON_STATE_LOADING, true) == StartBy::Key);   // ... the key starts it anyway
    CHECK(benchStartBy("replay", HORIZON_STATE_MAIN_MENU, false) == StartBy::None);
    CHECK(benchStartBy("now", HORIZON_STATE_REPLAY, false) == StartBy::None && benchStartBy("now", HORIZON_STATE_MAIN_MENU, true) == StartBy::Key);
    CHECK(benchStartBy("map", HORIZON_STATE_SOLO_RACE, false) == StartBy::Scene && benchStartBy("map", HORIZON_STATE_LOADING, false) == StartBy::None);
    CHECK(benchSceneOk("replay", StartBy::Scene, HORIZON_STATE_REPLAY) && !benchSceneOk("replay", StartBy::Scene, HORIZON_STATE_LOADING));
    CHECK(benchSceneOk("replay", StartBy::Key, HORIZON_STATE_LOADING)); // started by key: the scene is not checked
    CHECK(benchSceneOk("map", StartBy::Scene, HORIZON_STATE_END_RACE) && !benchSceneOk("map", StartBy::Scene, HORIZON_STATE_MAIN_MENU));
    CHECK(benchSceneOk("now", StartBy::Scene, HORIZON_STATE_MAIN_MENU));
    BenchRequest r;
    std::string why;
    CHECK(parseBenchRequest(R"({"version":1,"series":{"mode":"now","startAfter":1.5}})", r, why) && r.series && r.series->startAfter == 1.5);
    CHECK(parseBenchRequest(R"({"version":1,"series":{"mode":"now"}})", r, why) && r.series->startAfter < 0);

    // a window is `seconds` of scene frames: background / scene-less frames neither count nor end it
    SeriesPlan plan;
    plan.where = "replay";
    plan.seconds = 1;
    plan.settle = 0.2;
    plan.runs = 1;
    plan.warmup = 0;
    plan.sets = {mkSet("baseline", 0, 0, 0)};
    FakeIO io;
    Series ser;
    CHECK(ser.start(plan, SeriesCaps{}, SeriesOptions{}, 0, io, why));
    double t = 0;
    int ticks = 0;
    while (ser.active() && ticks < 10000) {
        FrameSample x;
        x.frameMs = 10;
        if (ticks >= 50 && ticks < 250) x.skip = (ticks < 150) ? kSkipUnfocused : kSkipScene; // 2 s away mid-window
        t += 10;
        ser.tick(t, &x, io);
        ticks++;
    }
    CHECK(io.completed && io.frameCounts.size() == 1 && io.frameCounts[0] == 100);
    CHECK(ticks == 20 + 200 + 100); // settle 0.2 s + 2 s skipped + 1 s window
}

static std::string readAll(const std::wstring& path);

// ------------------------------------------------------------------ shader cache
// Keys and files, then the real hook on stand-ins for the exe's D3DX functions: D3DXCompileShader with the
// same hot-patch prologue (8b ff 55 8b ec), D3DXCreateBuffer, D3DXGetShaderConstantTable, an include handler.
namespace sc = perf::shadercache;

static std::string scFile(const sc::Key& k, uint32_t kind, int32_t hr, const std::string& payload) {
    sc::Entry e;
    e.kind = kind;
    e.hr = hr;
    e.payload = payload;
    return sc::serialize(k, e);
}
static std::string scBytecode(uint32_t version, uint32_t salt) {
    const uint32_t words[] = {version, 0x0000fffeu, salt, 0x01000002u, 0x0000ffffu};
    return std::string(reinterpret_cast<const char*>(words), sizeof(words));
}

static void testShaderCacheFiles() {
    const char* src = "float4 main() : COLOR { return 1; }";
    const sc::Macro defs[] = {{"A", "1"}, {"DGbxVersion", "2"}, {nullptr, nullptr}};
    sc::Key k1, k2;
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, defs, "main", "ps_2_0", 0, &k1));
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, defs, "main", "ps_2_0", 0, &k2) && k1 == k2);
    CHECK(sc::keyHex(k1).size() == 64 && sc::keyHex(k1) == sc::keyHex(k2));
    // every input changes the key
    std::string other = src;
    other[20] = 'X';
    CHECK(sc::makeKey("eswc-5ce7272f", other.c_str(), 36, defs, "main", "ps_2_0", 0, &k2) && !(k1 == k2));
    CHECK(sc::makeKey("eswc-5ce7272f", src, 35, defs, "main", "ps_2_0", 0, &k2) && !(k1 == k2));
    const sc::Macro defs2[] = {{"A", "2"}, {"DGbxVersion", "2"}, {nullptr, nullptr}};
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, defs2, "main", "ps_2_0", 0, &k2) && !(k1 == k2));
    const sc::Macro defs3[] = {{"A", nullptr}, {"DGbxVersion", "2"}, {nullptr, nullptr}};
    const sc::Macro defs4[] = {{"A", ""}, {"DGbxVersion", "2"}, {nullptr, nullptr}};
    sc::Key k3, k4;
    CHECK(sc::makeKey("x", src, 36, defs3, "main", "ps_2_0", 0, &k3) && sc::makeKey("x", src, 36, defs4, "main", "ps_2_0", 0, &k4) && !(k3 == k4));
    const sc::Macro swapped[] = {{"DGbxVersion", "2"}, {"A", "1"}, {nullptr, nullptr}};
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, swapped, "main", "ps_2_0", 0, &k2) && !(k1 == k2));
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, defs, "psMain", "ps_2_0", 0, &k2) && !(k1 == k2));
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, defs, "main", "ps_2_a", 0, &k2) && !(k1 == k2));
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, defs, "main", "ps_2_0", 0x800, &k2) && !(k1 == k2));
    CHECK(sc::makeKey("sunrise-5cc8f0cf", src, 36, defs, "main", "ps_2_0", 0, &k2) && !(k1 == k2));
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, nullptr, "main", "ps_2_0", 0, &k3));
    const sc::Macro none[] = {{nullptr, nullptr}};
    CHECK(sc::makeKey("eswc-5ce7272f", src, 36, none, "main", "ps_2_0", 0, &k4) && k3 == k4); // no defines either way
    CHECK(!sc::makeKey("eswc", nullptr, 0, nullptr, "main", "ps_2_0", 0, &k2));

    // bytecode sanity
    const std::string ps = scBytecode(0xffff0200u, 7), vs = scBytecode(0xfffe0101u, 7);
    CHECK(sc::bytecodeLooksValid(ps.data(), ps.size(), "ps_2_0") && !sc::bytecodeLooksValid(ps.data(), ps.size(), "vs_1_1"));
    CHECK(sc::bytecodeLooksValid(vs.data(), vs.size(), "vs_1_1") && sc::bytecodeLooksValid(vs.data(), vs.size(), nullptr));
    CHECK(!sc::bytecodeLooksValid(ps.data(), ps.size() - 4, nullptr)); // no end token
    CHECK(!sc::bytecodeLooksValid(ps.data(), ps.size() - 1, nullptr)); // not whole tokens
    CHECK(!sc::bytecodeLooksValid("abcdefgh", 8, nullptr));

    // files: round trip, then every kind of damage is refused
    sc::Entry e;
    e.kind = sc::KindBytecode;
    e.payload = ps;
    sc::Include inc;
    inc.type = 1;
    inc.name = "Common.PHlsl.txt";
    sc::sha256("abc", 3, inc.sha);
    e.includes.push_back(inc);
    const std::string f = sc::serialize(k1, e);
    sc::Entry back;
    CHECK(sc::parse(f, k1, &back) == sc::Read::Ok && back.payload == ps && back.kind == sc::KindBytecode && back.hr == 0);
    CHECK(back.includes.size() == 1 && back.includes[0].name == "Common.PHlsl.txt" && !memcmp(back.includes[0].sha, inc.sha, 32));
    CHECK(sc::parse(f, k2, nullptr) == sc::Read::WrongKey);                       // renamed / other key
    CHECK(sc::parse(f.substr(0, f.size() - 1), k1, nullptr) == sc::Read::Truncated);
    CHECK(sc::parse(f.substr(0, 30), k1, nullptr) == sc::Read::Truncated);
    CHECK(sc::parse(f + "x", k1, nullptr) == sc::Read::BadHash);
    std::string bad = f;
    bad[bad.size() - 9] ^= 0x40; // a byte inside the bytecode
    CHECK(sc::parse(bad, k1, nullptr) == sc::Read::BadHash);
    bad = f;
    bad[0] = 'X';
    CHECK(sc::parse(bad, k1, nullptr) == sc::Read::BadMagic);
    CHECK(sc::parse("", k1, nullptr) == sc::Read::BadMagic);
    bad = f;
    bad[4] = static_cast<char>(sc::kFormat + 1); // version change: an older or newer plugin wrote it
    CHECK(sc::parse(bad, k1, nullptr) == sc::Read::OtherFormat);
    CHECK(sc::parse(scFile(k1, sc::KindBytecode, 0, "not bytecode"), k1, nullptr) == sc::Read::BadBytecode);
    CHECK(sc::parse(scFile(k1, sc::KindFailed, 0, "err"), k1, nullptr) == sc::Read::BadBytecode); // failure with S_OK
    CHECK(sc::parse(scFile(k1, sc::KindFailed, E_FAIL, std::string("error X3000\0", 12)), k1, &back) == sc::Read::Ok &&
          back.hr == E_FAIL && back.payload.size() == 12);

    // the three exes, nothing else (TMNF/TMUF timestamps included)
    const sc::Spec* s = sc::specFor(0x5ce7272f);
    CHECK(s && !strcmp(s->game, "eswc") && s->compile == 0x0087aa6b && s->createBuffer == 0x008a110e && s->constantTable == 0x0087b669);
    s = sc::specFor(0x5cc8f0cf);
    CHECK(s && !strcmp(s->game, "sunrise") && s->compile == 0x008e3292);
    s = sc::specFor(0x5d337477);
    CHECK(s && !strcmp(s->game, "original") && s->compile == 0x008dfd8f);
    CHECK(!sc::specFor(0x4d431494) && !sc::specFor(0x4b9e8add) && !sc::specFor(0));
}

// ---- stand-ins for the exe's D3DX
struct FakeObj {
    void** vtbl;
    LONG refs;
    std::vector<uint8_t> data;
};
static LONG g_fakeAlive = 0;
static int g_fakeCompiles = 0, g_fakeTables = 0;
static HRESULT WINAPI foQI(void*, const IID&, void** pp) {
    *pp = nullptr;
    return E_NOINTERFACE;
}
static ULONG WINAPI foAddRef(void* s) { return static_cast<ULONG>(++static_cast<FakeObj*>(s)->refs); }
static ULONG WINAPI foRelease(void* s) {
    FakeObj* o = static_cast<FakeObj*>(s);
    const LONG r = --o->refs;
    if (r == 0) {
        delete o;
        g_fakeAlive--;
    }
    return static_cast<ULONG>(r);
}
static void* WINAPI foPtr(void* s) { return static_cast<FakeObj*>(s)->data.data(); }
static DWORD WINAPI foSize(void* s) { return static_cast<DWORD>(static_cast<FakeObj*>(s)->data.size()); }
static void* g_foVtbl[5] = {reinterpret_cast<void*>(&foQI), reinterpret_cast<void*>(&foAddRef), reinterpret_cast<void*>(&foRelease),
                            reinterpret_cast<void*>(&foPtr), reinterpret_cast<void*>(&foSize)};
static FakeObj* newObj(size_t n) {
    g_fakeAlive++;
    return new FakeObj{g_foVtbl, 1, std::vector<uint8_t>(n)};
}
static HRESULT WINAPI fakeCreateBuffer(DWORD n, void** pp) {
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = newObj(n);
    return S_OK;
}
static HRESULT WINAPI fakeGetTable(const DWORD* code, void** pp) {
    if (!code || !pp) return D3DERR_INVALIDCALL;
    FakeObj* t = newObj(8);
    memcpy(t->data.data(), code, 8);
    g_fakeTables++;
    *pp = t;
    return S_OK;
}
struct FakeInc {
    void** vtbl;
    std::string sys, local;
    int opens;
};
static HRESULT WINAPI fiOpen(void* self, UINT type, const char*, const void*, const void** ppData, UINT* pBytes) {
    FakeInc* i = static_cast<FakeInc*>(self);
    i->opens++;
    const std::string& t = type == 1 ? i->sys : i->local;
    *ppData = t.data();
    *pBytes = static_cast<UINT>(t.size());
    return S_OK;
}
static HRESULT WINAPI fiClose(void*, const void*) { return S_OK; }
static void* g_fiVtbl[2] = {reinterpret_cast<void*>(&fiOpen), reinterpret_cast<void*>(&fiClose)};

using FakeCompileFn = HRESULT(WINAPI*)(const char*, UINT, const sc::Macro*, void*, const char*, const char*, DWORD, void**, void**, void**);
using IncOpen = HRESULT(WINAPI*)(void*, UINT, const char*, const void*, const void**, UINT*);

// "Compiles": the bytecode depends on the source, the defines and the system include's text; "ERROR" in the source fails.
static HRESULT WINAPI fakeCompileImpl(const char* src, UINT len, const sc::Macro* defs, void* include, const char*, const char* profile, DWORD,
                                      void** ppShader, void** ppErr, void** ppTable) {
    g_fakeCompiles++;
    if (ppShader) *ppShader = nullptr;
    if (ppTable) *ppTable = nullptr;
    if (ppErr) *ppErr = nullptr;
    uint32_t salt = 2166136261u;
    for (UINT i = 0; i < len; i++) salt = (salt ^ static_cast<uint8_t>(src[i])) * 16777619u;
    for (int i = 0; defs && defs[i].name; i++)
        for (const char* c = defs[i].definition; c && *c; c++) salt = (salt ^ static_cast<uint8_t>(*c)) * 16777619u;
    const std::string s(src, len);
    if (include && s.find("#include <") != std::string::npos) {
        const void* d = nullptr;
        UINT n = 0;
        reinterpret_cast<IncOpen>((*static_cast<void***>(include))[0])(include, 1, "Common.PHlsl.txt", nullptr, &d, &n);
        for (UINT i = 0; i < n; i++) salt = (salt ^ static_cast<const uint8_t*>(d)[i]) * 16777619u;
    }
    if (include && s.find("#include \"") != std::string::npos) {
        const void* d = nullptr;
        UINT n = 0;
        reinterpret_cast<IncOpen>((*static_cast<void***>(include))[0])(include, 0, "local.txt", nullptr, &d, &n);
    }
    if (s.find("ERROR") != std::string::npos) {
        static const char msg[] = "error X3000: syntax error";
        FakeObj* e = newObj(sizeof(msg));
        memcpy(e->data.data(), msg, sizeof(msg));
        if (ppErr) *ppErr = e;
        else foRelease(e);
        return E_FAIL;
    }
    const std::string code = scBytecode(profile && profile[0] == 'v' ? 0xfffe0101u : 0xffff0200u, salt);
    FakeObj* b = newObj(code.size());
    memcpy(b->data.data(), code.data(), code.size());
    if (ppTable) fakeGetTable(reinterpret_cast<const DWORD*>(b->data.data()), ppTable);
    if (ppShader) *ppShader = b;
    else foRelease(b);
    return S_OK;
}
// the D3DX hot-patch prologue, then on into the C++ body (the stack is as at the entry again)
__declspec(naked) static void fakeCompileEntry() {
    __asm {
        _emit 0x8b
        _emit 0xff
        _emit 0x55
        _emit 0x8b
        _emit 0xec
        pop ebp
        jmp fakeCompileImpl
    }
}
static uint8_t* followJump(void* f) { // incremental linking puts a jmp stub in front of functions
    uint8_t* p = static_cast<uint8_t*>(f);
    while (p[0] == 0xe9) p = p + 5 + *reinterpret_cast<int32_t*>(p + 1);
    return p;
}
static std::string hexOf(const uint8_t* p, size_t n) {
    std::string s;
    char b[3];
    for (size_t i = 0; i < n; i++) {
        snprintf(b, sizeof(b), "%02x", p[i]);
        s += b;
    }
    return s;
}
static std::vector<std::string> g_scLog;
static void scTestLog(int, const char* fmt, ...) {
    char b[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    g_scLog.push_back(b);
}
static bool scLogHas(const char* what) {
    for (const std::string& l : g_scLog)
        if (l.find(what) != std::string::npos) return true;
    return false;
}
struct ScOut {
    HRESULT hr = 0;
    void *shader = nullptr, *err = nullptr, *table = nullptr;
    std::string bytes() const { return shader ? std::string(static_cast<const char*>(foPtr(shader)), foSize(shader)) : std::string(); }
    std::string errText() const { return err ? std::string(static_cast<const char*>(foPtr(err))) : std::string(); }
    void release() {
        if (shader) foRelease(shader);
        if (err) foRelease(err);
        if (table) foRelease(table);
        shader = err = table = nullptr;
    }
};
static ScOut scCall(FakeCompileFn f, const char* src, const sc::Macro* defs, void* inc, const char* profile = "ps_2_0") {
    ScOut o;
    o.hr = f(src, static_cast<UINT>(strlen(src)), defs, inc, "psMain", profile, 0, &o.shader, &o.err, &o.table);
    return o;
}

static void testShaderCacheHook() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t dirName[64];
    swprintf_s(dirName, L"hzsc_test_%lu\\", GetCurrentProcessId());
    const std::wstring dir = std::wstring(tmp) + dirName + L"eswc\\";

    uint8_t* entry = followJump(reinterpret_cast<void*>(&fakeCompileEntry));
    uint8_t* createBuffer = followJump(reinterpret_cast<void*>(&fakeCreateBuffer));
    uint8_t* getTable = followJump(reinterpret_cast<void*>(&fakeGetTable));
    CHECK(!memcmp(entry, "\x8b\xff\x55\x8b\xec", 5));
    const std::string cbHex = hexOf(createBuffer, 8), tHex = hexOf(getTable, 8);
    sc::Spec spec = {"eswc", "test exe", 1, reinterpret_cast<uintptr_t>(entry), "8bff558bec5d",
                     reinterpret_cast<uintptr_t>(createBuffer), cbHex.c_str(), reinterpret_cast<uintptr_t>(getTable), tHex.c_str()};
    sc::Config cfg;
    cfg.folder = dir;
    cfg.exeId = "test";
    cfg.log = &scTestLog;

    // refused: other bytes at an address, an unmapped address; nothing is changed then
    sc::Spec wrong = spec;
    wrong.compile = reinterpret_cast<uintptr_t>(createBuffer);
    CHECK(!sc::install(wrong, cfg) && !sc::installed() && sc::refusedWhy()[0] && scLogHas("has other bytes"));
    wrong = spec;
    wrong.constantTable = 0x10;
    CHECK(!sc::install(wrong, cfg) && !sc::installed());
    CHECK(!memcmp(entry, "\x8b\xff\x55\x8b\xec", 5));

    CHECK(sc::install(spec, cfg) && sc::installed() && !sc::refusedWhy()[0] && entry[0] == 0xe9);
    sc::setActive(true);
    volatile FakeCompileFn vf = reinterpret_cast<FakeCompileFn>(reinterpret_cast<void*>(&fakeCompileEntry));
    const FakeCompileFn f = vf;
    const sc::Macro defs[] = {{"DGbxVersion", "2"}, {nullptr, nullptr}};
    const sc::Macro defs2[] = {{"DGbxVersion", "3"}, {nullptr, nullptr}};
    FakeInc inc = {g_fiVtbl, "common v1", "local", 0};
    sc::take();

    // miss, then a hit with the same bytes, a fresh constant table and no error buffer
    ScOut a = scCall(f, "shader A", defs, &inc);
    CHECK(a.hr == S_OK && g_fakeCompiles == 1 && a.table);
    sc::Stats st = sc::peek();
    CHECK(st.misses == 1 && st.stored == 1 && st.hits == 0);
    ScOut a2 = scCall(f, "shader A", defs, &inc);
    CHECK(a2.hr == S_OK && g_fakeCompiles == 1 && a2.bytes() == a.bytes() && a2.table && !a2.err);
    CHECK(sc::peek().hits == 1 && g_fakeTables == 2);
    // other define or other profile: compiled
    ScOut b = scCall(f, "shader A", defs2, &inc);
    CHECK(g_fakeCompiles == 2 && b.bytes() != a.bytes());
    ScOut v = scCall(f, "shader A", defs, &inc, "vs_1_1");
    CHECK(g_fakeCompiles == 3 && v.hr == S_OK);

    // a compile error is kept too (the engine then tries the next profile): same result, same error text
    ScOut e1 = scCall(f, "ERROR here", defs, &inc);
    ScOut e2 = scCall(f, "ERROR here", defs, &inc);
    CHECK(e1.hr == E_FAIL && e2.hr == E_FAIL && g_fakeCompiles == 4 && !e2.shader && !e2.table && e2.errText() == e1.errText() &&
          e2.errText() == "error X3000: syntax error");

    // a system include: checked again on every hit; when its text changes the shader is compiled again
    ScOut i1 = scCall(f, "#include <Common.PHlsl.txt>\nshader I", defs, &inc);
    const int opensAfterMiss = inc.opens;
    ScOut i2 = scCall(f, "#include <Common.PHlsl.txt>\nshader I", defs, &inc);
    CHECK(g_fakeCompiles == 5 && i2.bytes() == i1.bytes() && inc.opens == opensAfterMiss + 1);
    inc.sys = "common v2";
    ScOut i3 = scCall(f, "#include <Common.PHlsl.txt>\nshader I", defs, &inc);
    CHECK(g_fakeCompiles == 6 && i3.bytes() != i1.bytes() && sc::peek().fallbacks == 1 && scLogHas("an include changed"));
    ScOut i4 = scCall(f, "#include <Common.PHlsl.txt>\nshader I", defs, &inc);
    CHECK(g_fakeCompiles == 6 && i4.bytes() == i3.bytes());
    // without the include handler at a hit: not used
    ScOut i5 = scCall(f, "#include <Common.PHlsl.txt>\nshader I", defs, nullptr);
    CHECK(g_fakeCompiles == 7);

    // a local include (the engine notes the file as a dependency): never cached
    ScOut l1 = scCall(f, "#include \"local.txt\"\nshader L", defs, &inc);
    ScOut l2 = scCall(f, "#include \"local.txt\"\nshader L", defs, &inc);
    CHECK(g_fakeCompiles == 9 && l2.bytes() == l1.bytes() && sc::peek().notCached >= 2);

    // damaged file and a file of another format version: compiled again and rewritten, then a hit again
    sc::Key key;
    CHECK(sc::makeKey("test", "shader A", 8, defs, "psMain", "ps_2_0", 0, &key));
    const std::string hex = sc::keyHex(key);
    const std::wstring path = dir + std::wstring(hex.begin(), hex.end()) + L".bin";
    std::string file = readAll(path);
    CHECK(!file.empty());
    {
        FILE* w = _wfopen(path.c_str(), L"wb");
        if (w) {
            fwrite("garbage", 1, 7, w);
            fclose(w);
        }
    }
    ScOut c1 = scCall(f, "shader A", defs, &inc);
    CHECK(g_fakeCompiles == 10 && c1.bytes() == a.bytes() && scLogHas("not a cache file"));
    ScOut c2 = scCall(f, "shader A", defs, &inc);
    CHECK(g_fakeCompiles == 10 && c2.bytes() == a.bytes());
    file = readAll(path);
    file[4] = static_cast<char>(sc::kFormat + 1);
    {
        FILE* w = _wfopen(path.c_str(), L"wb");
        if (w) {
            fwrite(file.data(), 1, file.size(), w);
            fclose(w);
        }
    }
    ScOut c3 = scCall(f, "shader A", defs, &inc);
    CHECK(g_fakeCompiles == 11 && c3.bytes() == a.bytes() && scLogHas("other format version"));

    st = sc::take();
    CHECK(st.hits == 5 && st.misses == 11 && sc::peek().hits == 0);
    CHECK(sc::statsLine(st).find("5 hits, 11 misses") == 0);

    // switched off: a plain pass-through, nothing counted
    sc::setActive(false);
    ScOut p1 = scCall(f, "shader A", defs, &inc);
    CHECK(g_fakeCompiles == 12 && sc::peek().misses == 0 && sc::peek().hits == 0);
    // shutdown: the original bytes are back and the function still works
    sc::uninstall();
    CHECK(!sc::installed() && !memcmp(entry, "\x8b\xff\x55\x8b\xec", 5));
    ScOut p2 = scCall(f, "shader A", defs, &inc);
    CHECK(g_fakeCompiles == 13 && p2.bytes() == a.bytes());

    for (ScOut* o : {&a, &a2, &b, &v, &e1, &e2, &i1, &i2, &i3, &i4, &i5, &l1, &l2, &c1, &c2, &c3, &p1, &p2}) o->release();
    CHECK(g_fakeAlive == 0); // every buffer and table the hook made was handed out exactly once

    // clean up the test folder
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do
            DeleteFileW((dir + fd.cFileName).c_str());
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
    RemoveDirectoryW((std::wstring(tmp) + dirName).c_str());
}

// Smooth / Low latency / Custom (the choice at the top of the page)
static void testPresets() {
    perf::SeriesOptions mine;
    mine.count = 1;
    mine.priority = 2; // High: only ever from Custom
    mine.limitFps = 90;
    mine.affinity = 1;
    const perf::SeriesOptions smooth = perf::presetOptions(perf::PresetSmooth, 144, mine);
    CHECK(smooth.filter == 0 && smooth.powerThrottlingOff == 1 && smooth.priority == 1 && smooth.limitFps == 144 && smooth.vsync == 0);
    CHECK(smooth.affinity == 0 && smooth.fineTimer == 0 && smooth.count == 1);
    const perf::SeriesOptions low = perf::presetOptions(perf::PresetLowLatency, 240, mine);
    CHECK(low.vsync == 1 && low.limitFps == 240 && low.priority == 1);
    CHECK(low.filter == 0); // a preset never needs the Direct3D hooks (the state filter is Custom only)
    CHECK(perf::presetOptions(perf::PresetSmooth, 0, mine).limitFps == 0); // refresh rate unknown: no limit
    CHECK(perf::presetOptions(perf::PresetSmooth, 1, mine).limitFps == 0);
    CHECK(perf::presetOptions(perf::PresetCustom, 144, mine) == mine);
    CHECK(perf::presetOptions(7, 144, mine) == mine);
    // the smoothing switches are not part of a preset: they stay the player's in every choice
    mine.threadCores = 1;
    mine.timer1ms = 1;
    mine.mmcss = 1;
    for (int p : {perf::PresetSmooth, perf::PresetLowLatency, perf::PresetCustom}) {
        const perf::SeriesOptions o = perf::presetOptions(p, 60, mine);
        CHECK(o.threadCores == 1 && o.timer1ms == 1 && o.mmcss == 1);
    }
    perf::SeriesOptions none;
    CHECK(perf::presetOptions(perf::PresetSmooth, 60, none).threadCores == 0 && perf::presetOptions(perf::PresetSmooth, 60, none).mmcss == 0);
}
// Cpu/Gpu synchro: names, ring <-> value, and the edit of the 2006 games' text Default.SystemConfig.Gbx.
// CPU profile: the pure analysis on made-up samples, then the live sampler on a busy thread of this program.
static volatile LONG g_spinStop = 0;
static DWORD WINAPI spinThread(void*) {
    volatile unsigned x = 0;
    while (!g_spinStop) x = x * 1664525u + 1013904223u;
    return 0;
}

static void testCpuProfile() {
    using namespace perf::cpuprof;
    std::vector<ModuleInfo> mods(3);
    mods[0].base = 0x400000; mods[0].size = 0x100000; mods[0].name = "TmForever.exe"; mods[0].exe = true;
    mods[1].base = 0x10000000; mods[1].size = 0x10000; mods[1].name = "KimMod.dll";
    mods[2].base = 0x77000000; mods[2].size = 0x100000; mods[2].name = "ntdll.dll";
    CHECK(moduleIndex(mods, 0x400010) == 0 && moduleIndex(mods, 0x1000ffff) == 1 && moduleIndex(mods, 0x1001000) == -1);
    // frames: ten of 10 ms, then one of 120 ms (a spike), then one of 10 ms
    std::vector<double> ends;
    double t = 0;
    ends.push_back(t);
    for (int i = 0; i < 10; i++) ends.push_back(t += 0.010);
    ends.push_back(t += 0.120);
    ends.push_back(t += 0.010);
    std::vector<Sample> samples;
    auto add = [&](double at, uint32_t pc, uint32_t caller) {
        Sample sm;
        sm.t = at;
        sm.pc = pc;
        sm.callers[0] = caller;
        samples.push_back(sm);
    };
    for (int i = 0; i < 100; i++) add(0.0005 + i * 0.001, 0x401234, 0);                 // normal frames: the exe
    for (int i = 0; i < 100; i++) add(0.1005 + i * 0.001, i < 90 ? 0x10000420 : 0x401234, 0x401500); // the spike: KimMod, called by the exe
    for (int i = 0; i < 10; i++) add(0.2205 + i * 0.001, 0x77001000, 0x10000100);        // the last frame: ntdll called from KimMod
    std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) { return a.t < b.t; });
    const Analysis a = analyze(samples, ends, mods, 50.0);
    CHECK(a.samples == 210 && a.frames == 12);
    CHECK(!a.modules.empty() && a.modules[0].module == 0 && a.modules[0].self == 110);  // the exe: 100 + 10 in the spike
    CHECK(a.modules.size() == 3 && a.modules[1].module == 1 && a.modules[1].self == 90);
    // inclusive: the exe is on the stack of every spike sample too, KimMod also under the ntdll samples
    bool exeIncl = false, kimIncl = false;
    for (const ModuleShare& m : a.modules) {
        if (m.module == 0) exeIncl = m.inclusive == 200;
        if (m.module == 1) kimIncl = m.inclusive == 100;
    }
    CHECK(exeIncl && kimIncl);
    CHECK(!a.top.empty() && a.top[0].start == 0x401200 && a.top[0].samples == 110);    // 256-byte buckets
    CHECK(a.spikes.size() == 1);
    if (!a.spikes.empty()) {
        CHECK(approx(a.spikes[0].ms, 120.0, 0.01) && a.spikes[0].samples == 100);
        CHECK(a.spikes[0].modules[0].module == 1 && a.spikes[0].modules[0].self == 90);  // the spike was KimMod
    }
    const auto name = [&mods](uint32_t addr) { return mods[0].base <= addr && addr < mods[0].base + mods[0].size ? std::string("VA x") : std::string(); };
    const std::string csv = reportCsv(a, mods, name);
    CHECK(csv.find("kind,frame_ms,module,offset,name,samples,percent") == 0);
    CHECK(csv.find("module_self,,TmForever.exe,,,110,52.4") != std::string::npos);
    CHECK(csv.find("spike_module,120.0,KimMod.dll,,,90,90.0") != std::string::npos);
    CHECK(csv.find("code,,TmForever.exe,+00001200,VA x,110,52.4") != std::string::npos);
    const std::string json = reportJson(a, mods, name);
    CHECK(json.find("\"spikes\":[{") != std::string::npos && json.find("\"module\":\"KimMod.dll\"") != std::string::npos);
    CHECK(summaryLine(a, mods) == "TmForever.exe 52.4%, KimMod.dll 42.9%, ntdll.dll 4.8%");
    const std::string raw = samplesCsv(samples, ends, mods);
    CHECK(raw.find("t_s,frame_ms,module,offset,c1_module,c1_offset,") == 0);
    CHECK(raw.find("0.1000,120.0,KimMod.dll,00000420,TmForever.exe,00001500,,") != std::string::npos); // a spike sample, its caller
    CHECK(raw.find("ntdll.dll,00001000,KimMod.dll,00000100") != std::string::npos);

    // live: sample a spinning thread of this program for a second; its time is in perf_test.exe
    g_spinStop = 0;
    DWORD tid = 0;
    HANDLE th = CreateThread(nullptr, 0, spinThread, nullptr, 0, &tid);
    CHECK(th != nullptr && start(tid, 1.0));
    for (int i = 0; i < 40 && running(); i++) {
        frame();
        Sleep(50);
    }
    for (int i = 0; i < 60 && running(); i++) Sleep(50);
    std::vector<Sample> ls;
    std::vector<double> lf;
    std::vector<ModuleInfo> lm;
    CHECK(!running() && take(&ls, &lf, &lm));
    g_spinStop = 1;
    if (th) {
        WaitForSingleObject(th, 2000);
        CloseHandle(th);
    }
    const Analysis la = analyze(ls, lf, lm, 50.0);
    printf("  cpu profile live: %d samples in %.2f s, %d frame ends, top %s\n", la.samples, la.seconds, static_cast<int>(lf.size()),
           summaryLine(la, lm).c_str());
    CHECK(la.samples > 200);                                                 // ~1000 a second (at least a few hundred)
    CHECK(!la.modules.empty() && la.modules[0].module >= 0 && lm[static_cast<size_t>(la.modules[0].module)].exe); // the spin loop: this exe
    CHECK(!take(&ls, &lf, &lm));                                             // taken once
    // the plugin's path: the game thread starts the profile of itself (menu button, Init) - 2026-11-27 "Could not start"
    {
        CHECK(start(GetCurrentThreadId(), 0.5));
        CHECK(lastError()[0] == 0);
        const ULONGLONG until = GetTickCount64() + 2000;
        volatile unsigned spin = 0;
        while (running() && GetTickCount64() < until) {
            for (int k = 0; k < 100000; k++) spin = spin * 3u + 1u;
            frame();
        }
        CHECK(!running() && take(&ls, &lf, &lm) && ls.size() > 100);
        CHECK(!start(0, 1.0) && strstr(lastError(), "not known") != nullptr);
    }
    // the Reset profile samples through a Reset (busy); the others pause then
    g_spinStop = 0;
    th = CreateThread(nullptr, 0, spinThread, nullptr, 0, &tid);
    setBusy(true);
    CHECK(th != nullptr && start(tid, 0.5, "resetprofile", true));
    CHECK(strcmp(kind(), "resetprofile") == 0);
    for (int i = 0; i < 60 && running(); i++) Sleep(50);
    setBusy(false);
    CHECK(!running() && take(&ls, &lf, &lm) && ls.size() > 100);
    setBusy(true);
    CHECK(start(tid, 0.3, "cpuprofile", false));
    for (int i = 0; i < 60 && running(); i++) Sleep(50);
    setBusy(false);
    CHECK(!running() && take(&ls, &lf, &lm) && ls.empty());                   // busy: nothing sampled
    g_spinStop = 1;
    if (th) {
        WaitForSingleObject(th, 2000);
        CloseHandle(th);
    }
}

static void testGpuSync() {
    namespace gs = perf::gpusync;
    // every value survives value -> SyncGpuInit arguments -> ring the engine builds -> value
    for (int v = 0; v <= 7; v++) {
        uint32_t count = 0, half = 0;
        gs::initArgs(v, &count, &half);
        const uint32_t entries = count >= 256 ? 0 : count + 1;
        CHECK(gs::fromRing(entries, half != 0) == v);
    }
    CHECK(!strcmp(gs::name(gs::kImmediate), "Immediate") && !strcmp(gs::name(gs::kHalfFrame), "Half a frame") &&
          !strcmp(gs::name(gs::kOneFrame), "1 Frame") && !strcmp(gs::name(9), "?"));
    CHECK(gs::fromRing(9, false) == -1 && gs::fromRing(0, true) == -1);

    // a text config as ESWC/Sunrise/Original write it (values made up, layout as in the games' files)
    const std::string head = std::string("GBX\x06\0TUUE", 9) + "b005000\r\n0\r\n1\r\n0\r\nb005008\r\n1397442896\r\n4\r\nen\r\n";
    const std::string tail = "b013004\r\n1397442896\r\n3\r\n0\r\nfacade01\r\n";
    auto file = [&](const char* gpu, const char* bytes) {
        return head + "b013001\r\n1397442896\r\n6\r\n1\r\n7\r\n" + "b013003\r\n1397442896\r\n" + bytes + "\r\nFalse\r\n" + gpu +
               "\r\nFalse\r\n0\r\nFalse\r\nTrue\r\n" + tail;
    };
    const std::string in = file("7", "33");
    std::string out;
    int old = -2;
    // 7 -> 5: only that character changes, the byte count stays right
    CHECK(gs::setInConfig(in, gs::kOneFrame, &out, &old) == gs::Edit::Ok && old == 7);
    CHECK(out.size() == in.size() && out == file("5", "33"));
    size_t diffs = 0;
    for (size_t i = 0; i < in.size(); i++) diffs += in[i] != out[i];
    CHECK(diffs == 1);
    CHECK(gs::readFromConfig(out) == gs::kOneFrame);
    // round trip back to Immediate gives the original bytes
    std::string back;
    CHECK(gs::setInConfig(out, gs::kImmediate, &back, &old) == gs::Edit::Ok && old == 5 && back == in);
    // Half a frame, and the same value again: nothing to do
    CHECK(gs::setInConfig(in, gs::kHalfFrame, &out, &old) == gs::Edit::Ok && gs::readFromConfig(out) == gs::kHalfFrame);
    CHECK(gs::setInConfig(in, gs::kImmediate, &out, &old) == gs::Edit::Unchanged && out == in);
    // refused, file untouched (out not written)
    std::string untouched = "x";
    CHECK(gs::setInConfig(in, 8, &untouched, &old) == gs::Edit::BadValue && untouched == "x");
    CHECK(gs::setInConfig(std::string("GBX\x06\0BUCR", 9) + "binary", 5, &untouched, &old) == gs::Edit::NotText && untouched == "x");
    CHECK(gs::setInConfig(head + tail, 5, &untouched, &old) == gs::Edit::NoChunk && untouched == "x");
    CHECK(gs::setInConfig(file("7", "34"), 5, &untouched, &old) == gs::Edit::BadLayout && untouched == "x"); // byte count off
    CHECK(gs::setInConfig(file("17", "34"), 5, &untouched, &old) == gs::Edit::BadLayout && untouched == "x"); // not one digit
    CHECK(gs::setInConfig(file("8", "33"), 5, &untouched, &old) == gs::Edit::BadLayout && untouched == "x");  // not a GpuSync value
    std::string twice = in;
    twice.insert(twice.find("b013004"), "b013003\r\n1397442896\r\n33\r\nFalse\r\n7\r\nFalse\r\n0\r\nFalse\r\nTrue\r\n");
    CHECK(gs::setInConfig(twice, 5, &untouched, &old) == gs::Edit::BadLayout && untouched == "x"); // two display chunks
    std::string noSkip = in;
    noSkip.replace(noSkip.find("b013003\r\n1397442896") + 9, 10, "1397442897");
    CHECK(gs::setInConfig(noSkip, 5, &untouched, &old) == gs::Edit::BadLayout && untouched == "x");
    std::string lf = in;
    for (size_t p = lf.find("\r\n"); p != std::string::npos; p = lf.find("\r\n", p)) lf.erase(p, 1); // LF only
    CHECK(gs::setInConfig(lf, 5, &untouched, &old) == gs::Edit::NoChunk && untouched == "x");
    CHECK(gs::readFromConfig(head + tail) == -1);
}

static int unit() {
    testGpuSync();
    testCpuProfile();
    testStats();
    testSkipAndStart();
    testRing();
    testPacer();
    testStateCache();
    testRequest();
    testFiles();
    testSeries();
    testPresets();
    testShaderCacheFiles();
    testShaderCacheHook();
    printf("perf unit tests: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}

// ------------------------------------------------------------------ host
struct Vtx {
    float x, y, z, rhw;
    DWORD color;
};

// the test scene into an offscreen target, returns a checksum of its pixels
static uint32_t drawScene(IDirect3DDevice9* dev, IDirect3DSurface9* target, IDirect3DSurface9* sysmem, IDirect3DTexture9* tex,
                          IDirect3DVertexBuffer9* dynVb, IDirect3DQuery9* query, bool readBack) {
    IDirect3DSurface9* back = nullptr;
    dev->GetRenderTarget(0, &back);
    dev->SetRenderTarget(0, target);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(10, 20, 30), 1.0f, 0);
    dev->BeginScene();
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    for (int i = 0; i < 200; i++) {
        // the engine sets the same states again and again; the filter may skip the repeats
        dev->SetRenderState(D3DRS_ZENABLE, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, (i % 3) == 0);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetTexture(0, (i % 2) ? tex : nullptr);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, (i % 2) ? D3DTOP_MODULATE : D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        const float x = static_cast<float>((i * 37) % 600), y = static_cast<float>((i * 53) % 400);
        const DWORD c = D3DCOLOR_ARGB(128, (i * 40) & 255, (i * 90) & 255, (i * 15) & 255);
        Vtx v[3] = {{x, y, 0.5f, 1, c}, {x + 60, y, 0.5f, 1, c}, {x, y + 60, 0.5f, 1, c}};
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, v, sizeof(Vtx));
    }
    // a dynamic buffer like the engine's particles: one DISCARD lock, one plain lock
    void* p = nullptr;
    if (SUCCEEDED(dynVb->Lock(0, 0, &p, D3DLOCK_DISCARD))) dynVb->Unlock();
    if (SUCCEEDED(dynVb->Lock(0, 64, &p, 0))) dynVb->Unlock();
    dev->EndScene();
    // GPU sync like CVisionViewportDx9::SyncGpuWaitQuery: issue, poll with FLUSH, Sleep(0)
    query->Issue(D3DISSUE_END);
    BOOL done = FALSE;
    while (query->GetData(&done, sizeof(done), D3DGETDATA_FLUSH) == S_FALSE) Sleep(0);
    uint32_t sum = 0;
    if (readBack && SUCCEEDED(dev->GetRenderTargetData(target, sysmem))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sysmem->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            for (int yy = 0; yy < 480; yy++) {
                const uint32_t* row = reinterpret_cast<const uint32_t*>(static_cast<const char*>(lr.pBits) + yy * lr.Pitch);
                for (int xx = 0; xx < 680; xx++) sum = sum * 16777619u ^ (row[xx] & 0xffffffu);
            }
            sysmem->UnlockRect();
        }
    }
    dev->SetRenderTarget(0, back);
    // show it on the back buffer, so the screenshot has the scene behind the menu
    RECT dst = {0, 0, 680, 480};
    dev->StretchRect(target, nullptr, back, &dst, D3DTEXF_NONE);
    back->Release();
    return sum;
}

static bool savePng(IDirect3DDevice9* dev, const wchar_t* path) {
    IDirect3DSurface9* back = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return false;
    D3DSURFACE_DESC desc;
    back->GetDesc(&desc);
    IDirect3DSurface9* sys = nullptr;
    bool ok = false;
    if (SUCCEEDED(dev->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(dev->GetRenderTargetData(back, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            std::vector<BYTE> rgb(desc.Width * desc.Height * 3);
            for (UINT y = 0; y < desc.Height; y++)
                for (UINT x = 0; x < desc.Width; x++) {
                    const BYTE* s = static_cast<const BYTE*>(lr.pBits) + y * lr.Pitch + x * 4;
                    memcpy(&rgb[(y * desc.Width + x) * 3], s, 3);
                }
            sys->UnlockRect();
            IWICImagingFactory* f = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) {
                IWICStream* st = nullptr;
                IWICBitmapEncoder* enc = nullptr;
                IWICBitmapFrameEncode* fr = nullptr;
                if (SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path, GENERIC_WRITE)) &&
                    SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) &&
                    SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr)) &&
                    SUCCEEDED(fr->SetSize(desc.Width, desc.Height))) {
                    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
                    fr->SetPixelFormat(&fmt);
                    ok = SUCCEEDED(fr->WritePixels(desc.Height, desc.Width * 3, static_cast<UINT>(rgb.size()), rgb.data())) &&
                         SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
                }
                if (fr) fr->Release();
                if (enc) enc->Release();
                if (st) st->Release();
                f->Release();
            }
        }
    }
    if (sys) sys->Release();
    back->Release();
    return ok;
}

static std::string readAll(const std::wstring& path) {
    std::string out;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return out;
    char buf[65536];
    DWORD n = 0;
    while (ReadFile(f, buf, sizeof(buf), &n, nullptr) && n) out.append(buf, n);
    CloseHandle(f);
    return out;
}
static std::string newestLog(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\horizon\\logs\\*.log").c_str(), &fd);
    std::wstring best;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (best.empty() || wcscmp(fd.cFileName, best.c_str()) > 0) best = fd.cFileName;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return best.empty() ? std::string() : readAll(dir + L"\\horizon\\logs\\" + best);
}
static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

__declspec(noinline) static void stallInsideTestFunction() { Sleep(2500); }

static bool seriesFileIn(const std::wstring& dir, std::wstring* name) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*_series.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    if (name) *name = dir + fd.cFileName;
    return true;
}
static size_t countOf(const std::string& s, const char* what) {
    size_t n = 0, pos = 0;
    while ((pos = s.find(what, pos)) != std::string::npos) {
        n++;
        pos += strlen(what);
    }
    return n;
}

static int host(const std::wstring& dir, const std::wstring& outTxt, const std::wstring& shot, bool stall, bool series) {
    struct Info {
        unsigned api, size, flags;
        const wchar_t* path;
    };
    const DWORD startPriority = GetPriorityClass(GetCurrentProcess()); // the test may itself run below normal
    SetEnvironmentVariableW(L"HORIZON_TEST_MENU", shot.empty() ? L"0" : L"1");
    SetEnvironmentVariableW(L"HORIZON_TEST_PAGE", L"plugin:performance");
    // the test window is rarely the foreground window (run from a console or in the background): count it as in front
    SetEnvironmentVariableW(L"HORIZON_TEST_FOREGROUND", L"1");
    HMODULE hostDll = LoadLibraryW((dir + L"\\horizon\\host.dll").c_str());
    CHECK(hostDll != nullptr);
    if (!hostDll) return 1;
    using InitFn = int(__cdecl*)(const Info*);
    auto init = reinterpret_cast<InitFn>(GetProcAddress(hostDll, "HorizonHostInit"));
    Info info = {1, sizeof(Info), 2u, L""};
    CHECK(init && init(&info) == 1);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"HorizonPerfTest";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"perf test", WS_OVERLAPPEDWINDOW, 0, 0, 1600, 900, nullptr, nullptr, wc.hInstance, nullptr);
    HMODULE d3d9 = LoadLibraryW(L"d3d9.dll");
    using Create9 = IDirect3D9*(WINAPI*)(UINT);
    auto create = reinterpret_cast<Create9>(GetProcAddress(d3d9, "Direct3DCreate9"));
    IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    CHECK(d3d != nullptr);
    if (!d3d) return 1;
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = 1600;
    pp.BackBufferHeight = 900;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = nullptr;
    // like the game: mixed vertex processing (flags 0x80), not pure
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_MIXED_VERTEXPROCESSING, &pp, &dev);
    CHECK(SUCCEEDED(hr) && dev);
    if (!dev) return 1;
    IDirect3DSurface9 *target = nullptr, *sysmem = nullptr;
    IDirect3DTexture9* tex = nullptr;
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DQuery9* query = nullptr;
    dev->CreateRenderTarget(680, 480, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, nullptr);
    dev->CreateOffscreenPlainSurface(680, 480, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sysmem, nullptr);
    dev->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
    dev->CreateVertexBuffer(4096, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vb, nullptr);
    dev->CreateQuery(D3DQUERYTYPE_EVENT, &query);
    CHECK(target && sysmem && tex && vb && query);
    if (!(target && sysmem && tex && vb && query)) return 1;

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    uint32_t checksum = 0;
    double measuredMs = 0;
    int measured = 0;
    for (int i = 0; i < 150; i++) {
        const uint32_t c = drawScene(dev, target, sysmem, tex, vb, query, i == 149);
        if (i == 149) checksum = c;
        QueryPerformanceCounter(&t0);
        dev->Present(nullptr, nullptr, nullptr, nullptr);
        if (i >= 50 && i <= 148) { // Present to Present over ~100 frames (not the last: it reads the image back)
            static LARGE_INTEGER prev = {};
            if (prev.QuadPart) {
                measuredMs += (t0.QuadPart - prev.QuadPart) * 1000.0 / freq.QuadPart;
                measured++;
            }
            prev = t0;
        }
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (stall && i == 100) stallInsideTestFunction();
    }
    (void)t1;
    const std::wstring benchDir = dir + L"\\horizon\\data\\performance\\bench\\";
    if (series) { // keep rendering until the plugin has written its series file (it runs in "now" mode: no game state needed)
        const DWORD start = GetTickCount();
        while (GetTickCount() - start < 90000 && !seriesFileIn(benchDir, nullptr)) {
            drawScene(dev, target, sysmem, tex, vb, query, false);
            dev->Present(nullptr, nullptr, nullptr, nullptr);
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        }
    }
    if (stall) { // the measured average is not meaningful with a 2.5 s pause in it
        measured = 0;
        Sleep(400); // let the watcher write the "stall end" line
    }
    if (!shot.empty()) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        CHECK(savePng(dev, shot.c_str()));
    }
    char out[200];
    snprintf(out, sizeof(out), "checksum %08x\nframe_ms %.4f\n", checksum, measured ? measuredMs / measured : 0.0);
    FILE* f = _wfopen(outTxt.c_str(), L"wb");
    if (f) {
        fputs(out, f);
        fclose(f);
    }
    printf("%s", out);

    const std::string log = newestLog(dir);
    CHECK(has(log, "[performance] started"));
    CHECK(has(log, "post_present yes"));
    CHECK(!has(log, "crashed"));
    const std::string settings = readAll(dir + L"\\horizon\\settings\\performance.json");
    // smoothing switches (docs/performance-smooth.md): one log line each, applied on the thread that presents
    if (has(settings, "\"timer_1ms\": 1")) CHECK(has(log, "smoothing: timer 1 ms on, power throttling off"));
    if (has(settings, "\"mmcss\": 1")) CHECK(has(log, "smoothing: MMCSS on for the game thread, task Games"));
    if (has(settings, "\"thread_cores\": 1")) CHECK(has(log, "on performance cores: "));
    if (!has(settings, "\"timer_1ms\": 1") && !has(settings, "\"mmcss\": 1")) CHECK(!has(log, "smoothing:"));
    if (has(settings, "\"count\": 1")) {
        CHECK(has(log, "slots hooked in the device method table"));
        CHECK(has(log, "slots hooked in the query method table"));
        CHECK(has(log, "device flags 0x00000080 (mixed VP"));
        CHECK(has(log, "stats: "));
        CHECK(has(log, "draws (0 software VP)")); // the scene draws with hardware vertex processing
        CHECK(!has(log, "another mod's hook sat in a slot")); // only the host's own Present/Reset hooks are there
        if (has(settings, "\"filter\": 1")) CHECK(!has(log, "filtered 0\r\n") && !has(log, "filtered 0\n"));
        else CHECK(has(log, "filtered 0"));
    }
    if (series) {
        std::wstring file;
        CHECK(seriesFileIn(benchDir, &file));
        const std::string js = readAll(file);
        CHECK(has(js, "\"kind\": \"series\"") && has(js, "\"completed\": true"));
        CHECK(has(js, "\"gpu\": \"") && !has(js, "\"gpu\": \"\"") && has(js, "\"cpu\": \"") && !has(js, "\"cpu\": \"\""));
        CHECK(has(js, "\"resolution\": \"") && !has(js, "\"resolution\": \"\""));
        CHECK(has(js, "\"tmvs\": false") && has(js, "\"mode\": \"now\""));
        // 3 sets that run (baseline, prio, filt) x (1 warm-up + 2 runs); "vs" needs a restart
        CHECK(countOf(js, "\"warmup\": true") == 3 && countOf(js, "\"warmup\": false") == 6);
        CHECK(has(js, "\"label\": \"vs\"") && has(js, "\"status\": \"skipped\"") && has(js, "needs restart: vsync"));
        // per-run files with the options that were on in that window
        const std::string filt = readAll(benchDir + file.substr(benchDir.size(), 15) + L"_series_filt_r1.json");
        CHECK(has(filt, "\"filter\": 1") && has(filt, "\"request\": \"series\"") && has(filt, "\"priority\": 0"));
        const std::string prio = readAll(benchDir + file.substr(benchDir.size(), 15) + L"_series_prio_r2.json");
        CHECK(has(prio, "\"priority\": 2") && has(prio, "\"filter\": 0"));
        const std::string base = readAll(benchDir + file.substr(benchDir.size(), 15) + L"_series_baseline_w1.json");
        CHECK(has(base, "\"priority\": 0") && has(base, "\"avgFps\""));
        CHECK(has(log, "benchmark series started") && has(log, "benchmark series done"));
        // the user's own settings (Custom, priority as the game set it) are back: the priority class from the start
        CHECK(GetPriorityClass(GetCurrentProcess()) == startPriority);
    }
    if (stall) {
        const std::string hangs = readAll(dir + L"\\horizon\\data\\performance\\hangs.log");
        CHECK(has(hangs, "stall: no frame for"));
        CHECK(has(hangs, "stall end:"));
        CHECK(has(hangs, "sample 1 at"));
        CHECK(has(hangs, "Sleep")); // the sampled stack shows the wait (KERNELBASE!SleepEx or ntdll)
        printf("--- hangs.log ---\n%s-----------------\n", hangs.c_str());
    }
    query->Release();
    vb->Release();
    tex->Release();
    sysmem->Release();
    target->Release();
    dev->Release();
    d3d->Release();
    DestroyWindow(hwnd);
    printf("perf host test: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}

static bool readOut(const wchar_t* path, unsigned* checksum, double* ms) {
    const std::string s = readAll(path);
    return sscanf_s(s.c_str(), "checksum %x\nframe_ms %lf", checksum, ms) == 2;
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc >= 2 && !wcscmp(argv[1], L"unit")) return unit();
    if (argc >= 4 && !wcscmp(argv[1], L"host")) {
        std::wstring shot;
        bool stall = false, series = false;
        for (int i = 4; i < argc; i++) {
            if (!wcscmp(argv[i], L"stall")) stall = true;
            else if (!wcscmp(argv[i], L"series")) series = true;
            else shot = argv[i];
        }
        const int r = host(argv[2], argv[3], shot, stall, series);
        TerminateProcess(GetCurrentProcess(), static_cast<UINT>(r)); // the host's threads stay until the process ends
        return r;
    }
    if (argc >= 4 && !wcscmp(argv[1], L"compare")) {
        unsigned a = 0, b = 0;
        double ma = 0, mb = 0;
        const bool ok = readOut(argv[2], &a, &ma) && readOut(argv[3], &b, &mb) && a == b && a != 0;
        printf("%s scene checksum %08x vs %08x; frame %.3f ms vs %.3f ms\n", ok ? "PASS" : "FAIL", a, b, ma, mb);
        return ok ? 0 : 1;
    }
    if (argc >= 4 && !wcscmp(argv[1], L"limit")) {
        unsigned a = 0;
        double ms = 0;
        const double fps = _wtof(argv[3]);
        const bool ok = readOut(argv[2], &a, &ms) && fps > 0 && std::fabs(ms - 1000.0 / fps) <= 0.04 * 1000.0 / fps;
        printf("%s limiter: %.3f ms per frame, target %.3f ms\n", ok ? "PASS" : "FAIL", ms, fps > 0 ? 1000.0 / fps : 0.0);
        return ok ? 0 : 1;
    }
    printf("usage: perf_test unit | host <dir> <out.txt> [shot.png] [stall] [series] | compare <a> <b> | limit <a> <fps>\n");
    return 2;
}
