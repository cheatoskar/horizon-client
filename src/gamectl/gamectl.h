// Game control for old TrackMania games, host-agnostic (no hooks of its own, no UI): start a map file in solo,
// leave a solo race, read the game state and the current map. Used by the Horizon host (vendored, like
// reflect) and by plugins through the host API. Everything that changes game state must run on the game's
// main thread (host: RunOnGameThread) and only while the game is in the state the call asks for.
#pragma once

#include <stdint.h>

namespace gamectl {

enum class Game : uint32_t { Unknown = 0, Eswc = 1, Sunrise = 2, Original = 3, Tmnf = 4, Tmuf = 5 };

enum class State : uint32_t {
    Unknown = 0,
    Loading,     // starting up, no app/menus yet
    MainMenu,    // menu loop running, PlayMapFile allowed
    SoloRace,    // a local solo race is loaded (racing, end screen or in-race menu)
    NetRace,     // LAN/online: PlayMapFile and ReturnToMenu refuse
    Editor,
};

enum class Result : int32_t {
    Ok = 0,
    NotSupported = -1,   // unknown exe (TM Original: only the Online Patch v2 exe is known)
    WrongState = -2,     // e.g. PlayMapFile outside the main menu, or the menu is handling a button press
    FileError = -3,      // map file missing or copy into the game's Tracks folder failed
    NotFound = -4,       // after the rescan no challenge info (or more than one) has the copy's file name
    GameError = -5,      // an exception inside a game call (logged), nothing else changed if possible
    WrongMap = -6,       // addRaceGhost: the replay was driven on another map (or has no map in it)
    CompPatch = -7,      // addRaceGhost: Competition Patch is loaded (no game memory writes then)
};

struct MapInfo {
    char uid[64];
    char name[128];       // with TM format codes ($o, $fff...)
    char author[64];
    int32_t authorTime;   // ms, -1 if unknown
    int32_t goldTime, silverTime, bronzeTime;
    wchar_t path[260];    // file the game loaded, if known
};

using LogFn = void (*)(const char* line);

// Detects the game from the running exe (PE timestamp), sets up reflect. allowExperimentalOriginal runs a
// discovery log for unknown exes (nothing is controlled there). Call once on the game's main thread after the exe started (e.g. from the loader).
Game init(LogFn log, bool allowExperimentalOriginal);
Game game();
const char* gameName();

State state();
bool isOnline();

// The game's app object (CTrackMania*) read from the exe's global, nullptr while it does not exist yet or for an
// unknown exe. Read only.
void* appObject();

// Copies the map into GameData\Tracks\Challenges\Downloaded\_Horizon\ under a unique name, makes the game rescan
// its track folders once, finds the challenge info whose file is the copy (gamectl_pick.h) and does what the
// game's track browser does when a map is activated: SelectedChallengeInfo = info, ChallengeType 3 (solo), menu
// result 1 (see the comment above kSpecs in gamectl.cpp). Any menu page; not while a race, the editor or a network
// game is loaded. The race starts within the next frames; watch state() / the host's MapLoaded event.
Result playMapFile(const wchar_t* path);

// ESWC, Sunrise, Original: starts "play against" a replay (*.Replay.Gbx of that game) the way the Replays menu does it:
// the file is copied into GameData\Tracks\Replays\Downloaded\_Horizon\, the game rescans its replay list, the info
// of the copy is selected, ChallengeType is set to 7 (what the main menu's Replays button sets; the race then has the
// replay's map and ghosts) and MenuReplay_OnOk is called (menu result 4); the following frames (tick()) wait for the
// game's "view replay" dialog and press its Play button, the race starts after that; tick() then logs whether the race
// got the replay's ghosts (gamectl: replay: ...). Ok only means started. Main menu
// only (WrongState in a race, the editor or online, and while a menu button press or a dialog is pending),
// NotSupported on TMNF/TMUF (the host hands the file to the game there) and on an exe whose code does not match.
// NotFound: the game did not list the copy (not a replay of this game). The log (gamectl: replay: ...) tells where it stopped.
Result playReplayFile(const wchar_t* path);

// TMNF/TMUF: adds the best ghost of a *.Replay.Gbx to the running solo race, the way the game adds the opponents picked
// in its "choose opponents" dialog (gamectl_ghost.h). The file is copied to Tracks\Replays\Downloaded\_Horizon\ in the
// user folder, loaded with the game's loader, the ghost is copied (Duplicate) and appended to the race's ghost list; the
// game restarts it with every restart of the run. If the run is going (RaceState 0/1) the ghost starts at once with the
// run's start time, else at the next restart. Game thread, solo race only. NotSupported: not TMNF/TMUF or code differs;
// CompPatch: TMCompPatch.dll loaded; WrongState: not a solo race (online, menu, editor) or 8 ghosts added already;
// WrongMap: another map; FileError: no file / not a replay / no finished ghost in it / the game cannot see the copy.
struct GhostAdded {
    bool live;        // drives now (false: from the next restart)
    int32_t raceTime; // the ghost's time, ms
    int index;        // its place in the race's ghost list
    bool listed;      // the game's opponent list on the left was rebuilt from the ghost list (names it)
};
Result addRaceGhost(const wchar_t* path, GhostAdded* out);

// Leaves the solo race to the main menu. SoloRace only; the race ends within the next frames.
// ESWC/Sunrise/Original: what Esc > Quit does (race result Esc, then the quit dialog's own Quit handler, pressed by
// tick()); ButtonQuitOnClick would go back to the puzzle editor every solo race runs under. TMNF/TMUF: NotSupported
// (ButtonQuitOnClick opens the puzzle editor there too, and crashed the game with TMUnlimiter). A second call while
// leaving is a no-op.
Result returnToMenu();
// Once a frame on the game's main thread: finishes a returnToMenu() in progress and steps a playReplayFile().
void tick();

// Map of the current solo race (or the last one). False if none.
bool currentMap(MapInfo* out);

// Removes old copies made by playMapFile (keeps the newest `keep`), call at startup or between maps.
void cleanupCopies(int keep);

} // namespace gamectl
