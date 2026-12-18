#pragma once
// The rule the 500 ms check follows for our Present and Reset in the game device's method table
// (src/host/d3dhook.cpp). Header-only for tests/unit_tests.cpp.
//
// Until 0.4.3 the check put ours in front again whenever the slot held anything else. That is right when
// the slot holds the device's own method again (d3d9 put its table back after a failed Reset: my log
// 2026-12-17 20:01 re-hooked every 3 s; CenterSpeed rewrites the table), but not when another mod put
// its hook in front of ours and goes on to ours: TM Vibrant Shaders 2.2 does exactly that when RivaTuner
// cut its own hook out of the chain. Ours on top again would leave both running (our re-entry goes to the
// slot's first value), but the two would take turns in the slot for as long as the game runs.
//
// So: the slot's first value back (what it held before our first hook there): we were taken out, ours in
// front again. Another value: if the game's Presents still reached our detour since the last check, that
// hook calls ours, it stays; if none did, it doesn't (or the game is not presenting): ours in front of it,
// going on to it, so it keeps running. A hook new in the slot since the last check while Presents reached
// ours waits for the next check (they may have come before it was there); with none it goes around ours at
// once. A hook that calls back into ours on the same thread goes on to the slot's first value, so no call
// runs twice and no chain loops. Reset is told by the same Presents (Resets
// are too rare to count): a mod that puts itself in front of ours puts both there and calls on into both
// (TM Vibrant Shaders does); a hook on Reset alone that does not would have been put in front of again by
// 0.4.3 as well, only sooner.
//
// No fight either way: TM Vibrant Shaders leaves a hook put on top of its own in the table, and ours on top
// of a hook that calls us is harmless (it runs once, from our call).
//
// The factory's CreateDevice slot keeps the old rule (ours in front of whatever is there, every 50 ms until
// the game's device exists): there is no call to tell by before the game's CreateDevice, and Windows'
// compatibility shims write their own CreateDevice into it, which does not call ours. Two mods doing that
// (TM Vibrant Shaders does) take turns until the device exists; both detours go on to the other and both
// guard against re-entry, so the game's CreateDevice reaches each once, in either order.
namespace horizon {
namespace d3dchain {

enum class Holder {
    Ours,         // our detour
    TakenOut,     // the slot's first value again
    Fresh,        // another hook, new since the last check, and Presents reached ours: told at the next one
    CallsUs,      // another hook, and the game's Presents still reach ours
    GoesAround,   // another hook, and no Present reached ours since the last check
};

// now: the slot's value; ours: our detour; first: what the slot held before our first hook there;
// before: the slot's value at the last check; reached: our Present detour ran for the game's device since then.
inline Holder classify(const void* now, const void* ours, const void* first, const void* before, bool reached) {
    if (now == ours) return Holder::Ours;
    if (now == first) return Holder::TakenOut;
    if (!reached) return Holder::GoesAround;
    return now == before ? Holder::CallsUs : Holder::Fresh;
}

inline bool oursInFront(Holder h) {
    return h == Holder::TakenOut || h == Holder::GoesAround;
}

} // namespace d3dchain
} // namespace horizon
