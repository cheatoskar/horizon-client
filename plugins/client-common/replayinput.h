// Inputs of a watched replay (TMNF/TMUF): steer, gas and brake of the ghost a replay shows, at the moment shown.
//
// A watched replay runs no race and no car physics: the game moves a ghost from its recorded samples. The
// replay's ghost (CGameCtnGhost) still holds its recorded inputs, the same events the file's chunk 0x03092019
// has (what TMInterface's replay inputs come from), and the clip that plays it writes the ghost's current time
// every frame. Both are read here, read only, nothing called, nothing written (static RE of TMNF's exe with its
// map symbols, the same code bytes in TMUF's exe; notes in docs/plugins/input-display.md):
//
// - CTrackMania +0x1c8: the clip viewer of a replay watched from the Replays menu, the end-of-race replay, a
//   video being shot (CGameCtnMediaClipViewer; CTrackMania::UpdateGame and SwitchToEndRaceReplay store it, TMNF
//   0x0049da2c, TMUF the same offset). Its ClipPlayer (reflection) is a CGameCtnMediaClipPlayer. ViewerStatus
//   (+0x28) is 0 while the replay plays: UpdateGame stays in its state while it is 0 (0x0049a0cc, 0x0049a1ad ->
//   state 0xb5f) and releases the viewer once it is not 0 (0x0049a0f2, 0x0049a248, 0x0049c185; CmdBenchReplay
//   0x004fec41); the viewer's SetViewerStatus (0x00673750) stops the clip first when it writes a value that is
//   not 0. (0.3.0 read it the other way round and never showed a watched replay.) It is only used here while
//   ViewerStatus is 0 and the ghost's time moves (see ReplayWatcher), so a viewer left set shows nothing.
// - CTrackMania.Editor when it is the replay editor (CGameCtnMediaTracker): its MediaClipPlayer.
// - The clip player's ghost blocks: CFastBuffer {count, items} at +0x98 and +0xa4 (TracksUpdate, TMNF 0x00693e20);
//   each CGameCtnMediaBlockGhost has its ghost at +0x30 (reflection Ghost). The block's Update (TMNF 0x00734fa0)
//   sets ghost +0x14 = clip time - (block start - StartOffset), in ms: the ghost's race time shown now.
// - The followed car: clip player +0x18 its context, +0x28 the camera set, +0x14 the id of the mobil the game
//   cameras follow; a ghost's CGameMobil at +0x90, its GameMobilId at +0x18 (as TMVS finds the replay car).
// - CGameCtnGhost +0x110 (EventsDuration + 4): CInputEventsStore (CInputEventsStore::Archive, TMNF 0x008f6b10):
//   a ring buffer {count, items, capacity, head} of 8-byte events {time, value (24 bits) | action << 24}, the
//   newest at items[head] (Push inserts before the head), and the action names as CMwIds at +0x2c {count, items}.
//   Times are race time + 100000 (the _FakeIsRaceRunning press marks the start; TMInterface's scripted runs are
//   0xffff later, the marker tells).
//
// The car's controls from the events follow the game's own rule (CTrackManiaControlPlayerInput::
// UpdateVehicleStateFromInputs, TMNF 0x004fe500): the newer of digital and analog wins; analog steer is
// -value/65536; analog gas counts as full gas from 0.3, full brake from -0.3. Only the action names the exe knows
// count (TMNF/TMUF: _FakeIsRaceRunning, _FakeFinishLine, Horn, Gas, Accelerate, Brake, Steer, SteerRight,
// SteerLeft). Names of later games in a replay (_FakeDontInverseAxis, AccelerateReal, BrakeReal) are in neither
// exe; the game ignores them, and so does this.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "gameread.h"
#include "mapident.h"

namespace ck {

struct ReplayLayout {
    int appViewer = 0x1c8;       // CTrackMania: the clip viewer (no member)
    int appEditor = 0x414;       // CTrackMania.Editor
    int viewerStatus = 0x28;     // CGameCtnMediaClipViewer.ViewerStatus (0: plays; not 0: done, the app releases the viewer)
    int viewerPlayer = 0x30;     // CGameCtnMediaClipViewer.ClipPlayer
    int trackerPlayer = 0xb4;    // CGameCtnMediaTracker.MediaClipPlayer
    int playerContext = 0x18;    // CGameCtnMediaClipPlayer: its context (no member)
    int contextCameras = 0x28;   // context: the camera set
    int camerasFollowed = 0x14;  // camera set: id of the followed mobil
    int playerLocalGhost = 0x60; // CGameCtnMediaClipPlayer.LocalPlayerGhost
    int playerBlocks1 = 0x98, playerBlocks2 = 0xa4; // ghost blocks (no member)
    int blockGhost = 0x30;       // CGameCtnMediaBlockGhost.Ghost
    int ghostTime = 0x14;        // CGameGhost: time set by the clip (ms; no member)
    int ghostMobil = 0x90;       // CGameCtnGhost: its CGameMobil while replayed (no member)
    int mobilId = 0x18;          // CGameMobil.GameMobilId
    int ghostInputs = 0x110;     // CGameCtnGhost: CInputEventsStore (CGameCtnGhost.EventsDuration + 4)
    int ghostCps = 0x94;         // CGameCtnGhost: {count, {time, score}*} checkpoint times (no member; TMVS RE)
    int ghostRaceTime = 0xe8;    // CGameCtnGhost.RaceTime
};
ReplayLayout replayLayout(OffsetFn offsetOf, std::string* log);

// ESWC, Sunrise, Original (legacyreplay.h): the replay's clock from the exe's own code (checked byte for byte), the
// rest by reflection name. ok false: an exe I have not read, code that differs, or a member not found: no replays.
struct LegacyReplayLayout {
    bool ok = false;
    uintptr_t replayTick = 0;    // CGameGhost's replay tick (in memory)
    uintptr_t core = 0;          // the core global (in memory)
    int timer = 0;               // the core's game timer
    int ghostStart = 0x60;       // CGameGhost: the start of its clock
    int ghostMobil = 0x64;       // CGameGhost.ReplayMobil
    int ghostRaceTime = -1;      // CConstructionGhost.RaceTime
    int gameRecord = -1;         // CConstructionGame.ReplayRecord (the app)
    int recordGhosts = -1;       // CConstructionReplayRecord.Ghosts
    int recordEvents = -1;       // CConstructionReplayRecord.EventsDuration (its input store 4 after it)
    int appEditor = -1;          // CTrackMania.Editor
    int editorGhostRef = -1;     // CConstructionEditorReplay.GhostRefIndex
};
// exeTimestamp, exeBase: HorizonGameInfo. *log: what was found or why not. Never throws.
LegacyReplayLayout legacyReplayLayout(Mem& m, OffsetFn offsetOf, uint32_t exeTimestamp, uintptr_t exeBase, std::string* log);

enum class InputKind : uint8_t { Other, Accelerate, Brake, Gas, Steer, SteerLeft, SteerRight, RaceRunning, FinishLine, Respawn, Count };
InputKind inputKind(const std::string& name);

// One event as the game stores it: time (race time + 100000), the value's 24 bits and the action's index in the top byte.
struct RawEvent {
    uint32_t time;
    uint32_t word;
};

struct KindEvent {
    int timeMs;                  // race time (ms)
    int32_t value;               // the 24-bit value, sign extended
};

struct InputTimeline {
    // per kind, oldest first (Other is not kept)
    std::vector<KindEvent> kinds[static_cast<int>(InputKind::Count)];
    size_t count = 0;            // events kept
    bool analogSteer = false, analogGas = false;
    int finishMs = -1;
    bool respawnKnown = false;   // the replay's action list has "Respawn" (its presses are the respawns; without it: unknown)
    bool empty() const { return count == 0; }
    const std::vector<KindEvent>& of(InputKind k) const { return kinds[static_cast<int>(k)]; }
};

// Raw events, oldest first, and the kind of each action index to a timeline: race times from the start marker (its
// first press), else from 100000. Events are sorted by time; events with the same time keep their order, so the
// newest of them is the one in force. False when memory ran out (the timeline is then empty). Never throws.
bool makeTimeline(const std::vector<RawEvent>& raw, const std::vector<InputKind>& actionKinds, InputTimeline* out);

// The controls at a race time (game rule above). False before the start (t < 0) or without events.
// A binary search in each kind's list, not a walk over all events.
bool inputsAt(const InputTimeline& t, int timeMs, float* steer, float* gas, float* brake);

// The respawns at a race time: presses of "Respawn" (value not 0) at or before timeMs, their times into *times (oldest
// first, may be NULL). -1 when the replay's actions have no "Respawn" (not known), else the count. The game records the key
// like any input (TMInterface's "press enter" in a replay's inputs comes from it).
int respawnsAt(const InputTimeline& t, int timeMs, std::vector<int>* times);

// The inputs of a ghost in memory (its CInputEventsStore). False: no store, no events, it does not look like one,
// or memory ran out. Never throws.
bool readGhostInputs(Mem& m, const IdTable& ids, uintptr_t store, InputTimeline* out);

// Each frame: is a replay played (viewer or replay editor), which ghost, its time, its inputs then.
// Only with the engine reflection: without it every readable object passes isKind.
class ReplayWatcher {
public:
    explicit ReplayWatcher(const ReplayLayout& L) : L_(L) {}
    explicit ReplayWatcher(const LegacyReplayLayout& L) : legacy_(true), LL_(L) {}
    // app: HORIZON_ENGINE_APP. ids: the engine's id table (names of the input actions; not ok(): no inputs yet).
    // Never throws.
    void poll(Mem& m, const IdTable& ids, uintptr_t app);
    bool watching() const { return watching_; }   // a replay plays and its ghost has inputs
    bool playing() const { return playing_; }     // a replay with a ghost plays (with or without inputs)
    bool editor() const { return editor_; }       // in the replay editor
    int timeMs() const { return timeMs_; }        // the ghost's race time shown
    const Car& car() const { return car_; }
    const InputTimeline& timeline() const { return timeline_; }
    uintptr_t ghost() const { return ghost_; }
    // The shown ghost's checkpoint times (the finish last when it finished) and its race time (-1: not finished).
    // False: no ghost, or a list that does not look like one. Never throws.
    bool ghostRun(Mem& m, std::vector<int>* cps, int* raceTime) const;
    bool legacy() const { return legacy_; }
    // Where the search stopped this poll (for the plugin's log, one line per change): no clip, the viewer is done,
    // a clip without a ghost, a ghost whose time has not moved (or stood still), a replay that plays.
    enum class Stage { None, ViewerDone, NoGhost, Waiting, Playing };
    Stage stage() const { return stage_; }
    int viewerStatus() const { return status_; } // the viewer's ViewerStatus at the last poll (-1: no viewer)
    uintptr_t seenGhost() const { return seenGhost_; } // Waiting/Playing: the ghost found and its time
    int seenTime() const { return seenTime_; }
    // Why a replay that plays shows no inputs (read with playing(); Shown: they are shown): the action names cannot be
    // resolved yet, the replay holds no events (ESWC/Sunrise/Original: EventsDuration 0, what the games' own
    // Autosaves always have), more than one ghost (those games keep inputs only for one), or a store that does not read.
    enum class NoInputs { Shown, NoNames, NoEvents, ManyGhosts, Unreadable };
    NoInputs noInputs() const { return noInputs_; }
    // Where the inputs come from (or were looked for) at the last poll, for the plugin's log.
    struct Source {
        uintptr_t owner = 0;     // the ghost (Forever) or the replay record (ESWC/Sunrise/Original)
        int offset = -1;         // the input store's offset in owner
        int ghosts = 0;          // ESWC/Sunrise/Original: the record's ghosts
        uint32_t duration = 0;   // ESWC/Sunrise/Original: the record's EventsDuration
        uint32_t count = 0, items = 0, capacity = 0, head = 0, actions = 0; // the store's header
        uint32_t known = 0;      // action names that resolve to a known input (counted only when the store did not read)
    };
    const Source& source() const { return source_; }

    // The viewer counts as playing once its ghost's time moved, and no longer after it stood still this many polls
    // in a row (a viewer the game did not release, a paused game). The replay editor may stand still.
    static constexpr int kStillPolls = 180;
    // After a failed read of the inputs, read again after this many polls.
    static constexpr int kRetryPolls = 60;

private:
    void pollImpl(Mem& m, const IdTable& ids, uintptr_t app);
    void pollLegacy(Mem& m, const IdTable& ids, uintptr_t app);
    bool readInputs(Mem& m, const IdTable& ids, uintptr_t owner, uintptr_t store);
    uintptr_t pickGhost(Mem& m, uintptr_t clip);
    bool ghostWithInputs(Mem& m, uintptr_t ghost);
    void describeStore(Mem& m, const IdTable& ids, uintptr_t owner, int offset, bool names);
    ReplayLayout L_;
    NoInputs noInputs_ = NoInputs::Shown;
    Source source_;
    bool legacy_ = false;
    LegacyReplayLayout LL_;
    Stage stage_ = Stage::None;
    int status_ = -1;
    uintptr_t seenGhost_ = 0;
    int seenTime_ = -1;
    bool watching_ = false, playing_ = false, editor_ = false;
    uintptr_t ghost_ = 0;
    int timeMs_ = -1;
    Car car_;
    InputTimeline timeline_;
    // liveness of the viewer: the clip and its ghost's time at the last poll, moved since first seen, polls without a move
    uintptr_t liveClip_ = 0;
    int liveTime_ = 0;
    bool moved_ = false;
    int stillPolls_ = 0;
    // the timeline read for: ghost, its store's items, count and head (read again when one changes)
    uintptr_t cachedGhost_ = 0, cachedItems_ = 0;
    uint32_t cachedCount_ = 0, cachedHead_ = 0;
    bool cachedOk_ = false;
    int retryIn_ = 0;
};

} // namespace ck
