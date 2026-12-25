// Input Display on Horizon Client (source.h): the local player's car by reflection member names (client-common/gameread)
// and, while a replay plays, its ghost's recorded input events (client-common/replayinput, legacyreplay.h). Moved here
// unchanged from input_display.cpp, so the old games behave exactly as before.
#include "source.h"

#include <windows.h>

#include <string>

#include "ckui.h"
#include "gameread.h"
#include "legacyreplay.h"
#include "mapident.h"
#include "replayinput.h"

namespace inp {
namespace {

const HorizonHostApi* g_host = nullptr;
bool g_forever = false;
ck::LiveMem g_mem;
std::unique_ptr<ck::Reader> g_reader;
std::unique_ptr<ck::ReplayWatcher> g_replay; // a watched replay's inputs (all games with reflection)
ck::IdTable g_ids;                            // the engine's id names (the replay's input action names)
bool g_idsTried = false;
// the replay search as last logged (one line per change: a replay found, its ghost found or lost, its end)
ck::ReplayWatcher::Stage g_loggedStage = ck::ReplayWatcher::Stage::None;
uintptr_t g_loggedGhost = 0;
bool g_loggedInputs = false;
ck::ReplayWatcher::NoInputs g_loggedWhy = ck::ReplayWatcher::NoInputs::Shown;

// Which path the shown replay's inputs came from, or why there are none (the next test's log tells).
void logReplayInputs(const char* from, double sec) {
    using Why = ck::ReplayWatcher::NoInputs;
    const ck::ReplayWatcher::Source& src = g_replay->source();
    // the store: on the ghost (Forever) or on the replay record (ESWC/Sunrise/Original: the ghosts' tick never reads inputs)
    const char* where = g_replay->legacy() ? "the replay record's input store" : "the ghost's input store";
    const unsigned owner = static_cast<unsigned>(src.owner);
    if (g_replay->watching()) {
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: plays (%s), ghost found at %.2f s: its inputs shown (%u events, from %s %08x +0x%x)", from,
                    sec, static_cast<unsigned>(g_replay->timeline().count), where, owner, src.offset);
        return;
    }
    switch (g_replay->noInputs()) {
    case Why::NoEvents:
        if (g_replay->legacy())
            g_host->log(g_host->plugin, HORIZON_LOG_INFO,
                        "replay: plays (%s), ghost found at %.2f s: no inputs, the replay has none (record %08x: EventsDuration %u, 1 ghost). "
                        "The game's own Autosaves never keep inputs; My Replays files (Save replay, Autosave & Login-Fix) do",
                        from, sec, owner, static_cast<unsigned>(src.duration));
        else
            g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: plays (%s), ghost found at %.2f s: no inputs, %s %08x +0x%x is empty", from, sec, where,
                        owner, src.offset);
        break;
    case Why::ManyGhosts:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO,
                    "replay: plays (%s), ghost found at %.2f s: no inputs, the replay has %d ghosts (EventsDuration %u; the game keeps inputs only "
                    "for one)",
                    from, sec, src.ghosts, static_cast<unsigned>(src.duration));
        break;
    case Why::NoNames:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: plays (%s), ghost found at %.2f s: no inputs yet, the action names are not known", from, sec);
        break;
    default:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO,
                    "replay: plays (%s), ghost found at %.2f s: no inputs, %s %08x +0x%x does not read (count %u, items %08x, capacity %u, "
                    "head %u, %u actions, %u known; EventsDuration %u)",
                    from, sec, where, owner, src.offset, static_cast<unsigned>(src.count), static_cast<unsigned>(src.items),
                    static_cast<unsigned>(src.capacity), static_cast<unsigned>(src.head), static_cast<unsigned>(src.actions),
                    static_cast<unsigned>(src.known), static_cast<unsigned>(src.duration));
        break;
    }
}

void logReplayStage() {
    using Stage = ck::ReplayWatcher::Stage;
    const Stage st = g_replay->stage();
    const uintptr_t ghost = g_replay->seenGhost();
    const bool inputs = g_replay->watching();
    const ck::ReplayWatcher::NoInputs why = g_replay->noInputs();
    if (st == g_loggedStage && ghost == g_loggedGhost && inputs == g_loggedInputs && why == g_loggedWhy) return;
    g_loggedStage = st;
    g_loggedGhost = ghost;
    g_loggedInputs = inputs;
    g_loggedWhy = why;
    const char* from = g_replay->editor() ? "replay editor" : g_replay->legacy() ? "replay" : "clip viewer";
    const double sec = g_replay->seenTime() / 1000.0;
    switch (st) {
    case Stage::None:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: none plays");
        break;
    case Stage::ViewerDone:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: the clip viewer is done (ViewerStatus %d): nothing shown", g_replay->viewerStatus());
        break;
    case Stage::NoGhost:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, g_replay->legacy() ? "replay: no ghost of the replay plays: nothing shown"
                                                                         : "replay: a clip plays without a ghost (intro, MediaTracker): nothing shown");
        break;
    case Stage::Waiting:
        g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay: ghost found (%s, at %.2f s), its time does not move: nothing shown until it does", from, sec);
        break;
    case Stage::Playing:
        logReplayInputs(from, sec);
        break;
    }
}

// The setup that HorizonPlugin_Init did.
void setup(const HorizonHostApi* host) {
    g_host = host;
    g_forever = ck::isForever(host);
    const bool reflect = ck::liveReflectInit(host);
    std::string missing;
    const ck::Layout L = ck::resolveLayout(g_forever ? ck::Engine::Forever : ck::Engine::Legacy, &ck::liveOffset, &missing);
    g_reader.reset(new ck::Reader(L));
    host->log(host->plugin, HORIZON_LOG_INFO, "car read %s (reflection %s); %s", L.vNamed ? "by member names" : "at default offsets, checked",
              reflect ? "ready" : "not available", missing.c_str());
    g_ids = ck::IdTable();
    g_idsTried = false;
    g_replay.reset();
    g_loggedStage = ck::ReplayWatcher::Stage::None;
    g_loggedGhost = 0;
    g_loggedInputs = false;
    if (g_forever && reflect) {
        std::string rmissing;
        g_replay.reset(new ck::ReplayWatcher(ck::replayLayout(&ck::liveOffset, &rmissing)));
        host->log(host->plugin, HORIZON_LOG_INFO, "replay inputs: %s", rmissing.c_str());
    } else if (reflect) {
        // ESWC, Sunrise, Original: the replay's clock from the exe's code (client-common/legacyreplay.h)
        const HorizonGameInfo* gi = host->game_info ? host->game_info() : nullptr;
        std::string rlog;
        const ck::LegacyReplayLayout LL = gi ? ck::legacyReplayLayout(g_mem, &ck::liveOffset, gi->exe_timestamp, gi->exe_base, &rlog)
                                             : ck::LegacyReplayLayout();
        if (LL.ok) g_replay.reset(new ck::ReplayWatcher(LL));
        host->log(host->plugin, HORIZON_LOG_INFO, "replay inputs: %s", gi ? rlog.c_str() : "no game info");
    } else {
        // without the class names every readable object would pass as a clip viewer or ghost: no replay inputs
        host->log(host->plugin, HORIZON_LOG_INFO, "replay inputs: off (no engine reflection)");
    }
}

class HorizonSource : public Source {
public:
    void read(Reading* out) override {
        void* race = g_host->engine_pointer(HORIZON_ENGINE_RACE);
        g_reader->poll(g_mem, reinterpret_cast<uintptr_t>(race));
        out->inRace = g_reader->run().race;
        out->car = g_reader->car();
        // These games keep a solo race with a car under the track editor all the time: there only a test drive counts.
        // ESWC and Sunrise call that race running (state 1) while I build. The race has a field that is 1 until the
        // car is handed to the player and 0 while it drives (race +0x14; both values seen in ESWC, in Sunrise only the 1, 2026-12-25).
        const bool editor = g_host->get_game_state && g_host->get_game_state() == HORIZON_STATE_EDITOR;
        static const HorizonGameInfo* info = g_host->game_info ? g_host->game_info() : nullptr;
        const bool old = info && (info->game == HORIZON_GAME_ESWC || info->game == HORIZON_GAME_SUNRISE || info->game == HORIZON_GAME_ORIGINAL);
        uint32_t waits = 0;
        if (editor && race) g_mem.get(reinterpret_cast<uintptr_t>(race) + 0x14, &waits);
        const int state = g_reader->run().state;
        const bool building = editor && (state != 1 || (old && waits == 1));
        if (building) out->car = ck::Car();
        static int logged = -1;
        const int now = building ? 1 : editor ? 2 : 0;
        if (logged != now) {
            g_host->log(g_host->plugin, HORIZON_LOG_INFO, "%s (race state %d, field %u)",
                        building ? "track editor, no test drive: hidden" : editor ? "track editor, test drive: shown" : "shown while a car drives", state, waits);
            logged = now;
        }
        // A replay that plays (watched, end of race, replay editor; ESWC/Sunrise/Original: legacyreplay.h). Its ghost's inputs are shown unless a run
        // of my own is going (my car read, race not finished): the end-of-race replay plays over the finished race.
        out->fromReplay = false;
        if (g_replay) {
            const uintptr_t app = reinterpret_cast<uintptr_t>(g_host->engine_pointer(HORIZON_ENGINE_APP));
            g_replay->poll(g_mem, g_ids, app);
            // the id table (the action names) is searched in the exe once, when a replay first plays; read next frame
            if (g_replay->playing() && !g_idsTried) {
                g_idsTried = true;
                const HorizonGameInfo* gi = g_host->game_info ? g_host->game_info() : nullptr;
                const size_t size = gi ? ck::imageSize(g_mem, gi->exe_base) : 0;
                const bool found = size && ck::findIdTable(g_mem, gi->exe_base, size, &g_ids);
                g_host->log(g_host->plugin, HORIZON_LOG_INFO, "replay inputs: id table %s", found ? "found" : "not found (replays show no inputs)");
                if (found) g_replay->poll(g_mem, g_ids, app); // the names known now: this frame's inputs
            }
            logReplayStage();
            const bool myRun = out->car.ok && g_reader->run().state != 2;
            if (g_replay->playing() && !myRun) {
                out->fromReplay = true;
                out->car = g_replay->car();
            }
        }
    }
    const char* whyEmpty(bool inRace) const override {
        if (g_replay && g_replay->playing()) {
            // ESWC/Sunrise/Original: a replay saved without inputs (the game's Autosaves), or one with several ghosts
            if (g_replay->legacy() && g_replay->noInputs() == ck::ReplayWatcher::NoInputs::NoEvents) return "Replay saved without inputs";
            if (g_replay->noInputs() == ck::ReplayWatcher::NoInputs::ManyGhosts) return "No inputs: several ghosts";
            return "No inputs in replay";
        }
        return inRace ? "No data" : "Waiting for race";
    }
    int replayTimeMs() const override { return g_replay ? g_replay->timeMs() : -1; }
    bool replayEditor() const override { return g_replay && g_replay->editor(); }
    ~HorizonSource() override {
        g_reader.reset();
        g_replay.reset();
    }
};

} // namespace

std::unique_ptr<Source> makeSource(const HorizonHostApi* host) {
    setup(host);
    return std::unique_ptr<Source>(new HorizonSource());
}

} // namespace inp
