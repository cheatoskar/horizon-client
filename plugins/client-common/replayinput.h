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
//   0x0049da2c, TMUF the same offset). Its ClipPlayer (reflection) is a CGameCtnMediaClipPlayer.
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
// -value/65536 (again negated with _FakeDontInverseAxis); analog gas counts as full gas from 0.3, full brake
// from -0.3.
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
};
ReplayLayout replayLayout(OffsetFn offsetOf, std::string* log);

enum class InputKind : uint8_t {
    Other, Accelerate, Brake, AccelerateReal, BrakeReal, Gas, Steer, SteerLeft, SteerRight, RaceRunning, FinishLine, DontInverseAxis
};
InputKind inputKind(const std::string& name);

struct InputEvent {
    int timeMs = 0;              // race time (ms)
    InputKind kind = InputKind::Other;
    int32_t value = 0;           // the 24-bit value, sign extended
};

struct InputTimeline {
    std::vector<InputEvent> events; // oldest first
    bool invertAxis = false;        // _FakeDontInverseAxis present
    bool analogSteer = false, analogGas = false;
    int finishMs = -1;
    bool empty() const { return events.empty(); }
};

// Raw events (time as stored, value 24 bits, name) to a timeline: race times from the start marker.
struct RawInput {
    uint32_t time;
    uint32_t value;              // low 24 bits
    std::string name;
};
InputTimeline makeTimeline(const std::vector<RawInput>& raw);

// The controls at a race time (game rule above). False before the start (t < 0) or without events.
bool inputsAt(const InputTimeline& t, int timeMs, float* steer, float* gas, float* brake);

// The inputs of a ghost in memory (its CInputEventsStore). False: no store, no events, or it does not look like one.
bool readGhostInputs(Mem& m, const IdTable& ids, uintptr_t store, InputTimeline* out);

// Each frame: is a replay played (viewer or replay editor), which ghost, its time, its inputs then.
class ReplayWatcher {
public:
    explicit ReplayWatcher(const ReplayLayout& L) : L_(L) {}
    // app: HORIZON_ENGINE_APP. ids: the engine's id table (names of the input actions).
    void poll(Mem& m, const IdTable& ids, uintptr_t app);
    bool watching() const { return watching_; }   // a replay plays and its ghost has inputs
    bool playing() const { return clip_ != 0; }   // a replay plays (with or without inputs)
    bool editor() const { return editor_; }       // in the replay editor
    int timeMs() const { return timeMs_; }        // the ghost's race time shown
    const Car& car() const { return car_; }
    const InputTimeline& timeline() const { return timeline_; }
    uintptr_t ghost() const { return ghost_; }

private:
    uintptr_t pickGhost(Mem& m, uintptr_t clip);
    bool ghostWithInputs(Mem& m, uintptr_t ghost);
    ReplayLayout L_;
    bool watching_ = false, editor_ = false;
    uintptr_t clip_ = 0, ghost_ = 0;
    int timeMs_ = -1;
    Car car_;
    InputTimeline timeline_;
    // the timeline read for: ghost, its items buffer and count (read again when one changes)
    uintptr_t cachedGhost_ = 0, cachedItems_ = 0;
    uint32_t cachedCount_ = 0;
    bool cachedOk_ = false;
};

} // namespace ck
