// What the game saw of the keyboard and the mouse buttons, so the menu's hold-back never leaves a key down in
// the game: a key the game saw go down gets its key-up even while the menu is open, and when the menu closes,
// a key the game still holds but that is no longer down on the device gets a key-up added to the game's next
// buffered read. Only releases are ever let through or added (no press is made up): online-safe.
//
// Header only, no DirectInput calls: dinput.cpp feeds it the game's GetDeviceData buffers, the unit tests feed
// it fake ones. Keyboard: dwOfs = DIK code 0..255, dwData bit 7 = down. Mouse buttons: dwOfs 12..19
// (DIMOFS_BUTTON0..7), the same bit; axes are never touched.
//
// KeyMsgGate (below) does the same for the window's key messages (WM_KEYDOWN/WM_CHAR...): while Horizon has the
// keyboard (menu, layout mode, a focused text field) no press and no character reaches the game, the release of
// a key the game saw go down always does.
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstring>

namespace horizon {

// DIDEVICEOBJECTDATA as dinput.h lays it out (repeated here so the tests need no dinput.h)
struct GateEvent {
    DWORD dwOfs;
    DWORD dwData;
    DWORD dwTimeStamp;
    DWORD dwSequence;
    UINT_PTR uAppData;
};

// Keeps the left mouse button from the game while a plugin has it (HORIZON_HOST_FLAG_CLICKS); movement, wheel and the
// other buttons go on. A press that was kept stays kept until its release, also when the plugin gives the button back in
// between: the game never sees half a click. Buffered and full-state reads are followed on their own.
class ClickGate {
public:
    void set(bool on) { on_ = on; }

    void filterState(BYTE* state, DWORD size) {
        if (!state || size < 16) return;
        BYTE& button = state[12]; // DIMOFS_BUTTON0
        const bool down = (button & 0x80) != 0;
        if (!down) keptState_ = false;
        else if (on_) keptState_ = true;
        if (keptState_) button = 0;
    }

    void filter(void* data, DWORD objSize, DWORD* count) {
        if (!data || !count || objSize < sizeof(GateEvent)) return;
        BYTE* base = static_cast<BYTE*>(data);
        DWORD kept = 0;
        for (DWORD i = 0; i < *count; i++) {
            const GateEvent* e = reinterpret_cast<const GateEvent*>(base + i * objSize);
            if (e->dwOfs == 12) {
                const bool down = (e->dwData & 0x80) != 0;
                if (down && on_) { keptData_ = true; continue; }
                if (!down && keptData_) { keptData_ = false; continue; }
            }
            if (kept != i) memmove(base + kept * objSize, e, objSize);
            kept++;
        }
        *count = kept;
    }

private:
    volatile bool on_ = false;
    bool keptState_ = false, keptData_ = false;
};

// Keeps keys from the game that are a plugin's shortcut together with Ctrl, while Ctrl is down and the plugin's tools
// show (HORIZON_HOST_FLAG_INPUT): in the track editor X alone is the eraser and Delete removes the block at the cursor,
// so Ctrl+X and Ctrl+Delete would do both. Like ClickGate: a press that was kept stays kept until its release.
class CtrlGate {
public:
    void set(int dik, bool on) { if (dik >= 0 && dik < 256) mine_[dik] = on; }
    void clear() { memset(const_cast<bool*>(mine_), 0, sizeof(mine_)); }

    void filterState(BYTE* state, DWORD size, bool ctrl) {
        if (!state || size < 256) return;
        for (int k = 0; k < 256; k++) {
            const bool down = (state[k] & 0x80) != 0;
            if (!down) keptState_[k] = false;
            else if (mine_[k] && ctrl && !seen_[k]) keptState_[k] = true;
            if (keptState_[k]) state[k] = 0;
            seen_[k] = down && !keptState_[k];
        }
    }

    void filter(void* data, DWORD objSize, DWORD* count, bool ctrl) {
        if (!data || !count || objSize < sizeof(GateEvent)) return;
        BYTE* base = static_cast<BYTE*>(data);
        DWORD kept = 0;
        for (DWORD i = 0; i < *count; i++) {
            const GateEvent* e = reinterpret_cast<const GateEvent*>(base + i * objSize);
            if (e->dwOfs < 256) {
                const bool down = (e->dwData & 0x80) != 0;
                if (down && mine_[e->dwOfs] && ctrl) { keptData_[e->dwOfs] = true; continue; }
                if (!down && keptData_[e->dwOfs]) { keptData_[e->dwOfs] = false; continue; }
            }
            if (kept != i) memmove(base + kept * objSize, e, objSize);
            kept++;
        }
        *count = kept;
    }

private:
    volatile bool mine_[256] = {};
    bool keptState_[256] = {}, keptData_[256] = {}, seen_[256] = {};
};

class InputGate {
public:
    enum Kind { kKeyboard = 0, kMouse = 1 };
    static constexpr DWORD kMouseButton0 = 12, kMouseButtons = 8;

    // Which keys/buttons are down on the device now (true: down). Set by dinput.cpp (GetAsyncKeyState).
    using PhysFn = bool (*)(int kind, DWORD ofs);

    // One buffered read of the game, after the real GetDeviceData: filters *count events in place (stride
    // objSize) and may append releases (up to capacity). blocked: the menu is open.
    void filter(int kind, bool blocked, void* data, DWORD objSize, DWORD* count, DWORD capacity, PhysFn phys) {
        if (!count || kind < 0 || kind > 1) return;
        BYTE* base = static_cast<BYTE*>(data);
        // menu just closed (or a resync asked for): what the game held before this read and the device no
        // longer holds gets a release (unless this read brings an event for that key itself)
        if (!blocked && (wasBlocked_[kind] || resync_[kind])) {
            wasBlocked_[kind] = false;
            resync_[kind] = false;
            for (int s = 0; s < slots(kind); s++)
                if (seen_[kind][s] && !(phys && phys(kind, ofsOf(kind, s)))) pending_[kind][s] = true;
        }
        DWORD kept = 0;
        for (DWORD i = 0; base && objSize >= sizeof(GateEvent) && i < *count; i++) {
            GateEvent* e = reinterpret_cast<GateEvent*>(base + i * objSize);
            int slot = -1;
            const bool button = slotOf(kind, e->dwOfs, &slot);
            const bool down = (e->dwData & 0x80) != 0;
            bool keep;
            if (!blocked) keep = true;
            else keep = button && !down && seen_[kind][slot]; // only the release of a key the game holds
            if (!keep) continue;
            if (button) {
                seen_[kind][slot] = down;
                pending_[kind][slot] = false; // the game hears about this key from the device itself
            }
            if (kept != i) memmove(base + kept * objSize, e, objSize);
            kept++;
        }
        if (!base || objSize < sizeof(GateEvent)) kept = blocked ? 0 : *count;
        *count = kept;
        if (blocked) {
            wasBlocked_[kind] = true;
            return;
        }
        for (int s = 0; s < slots(kind) && base && objSize >= sizeof(GateEvent); s++) {
            if (!pending_[kind][s]) continue;
            if (!seen_[kind][s]) {
                pending_[kind][s] = false; // released by a real event meanwhile
                continue;
            }
            if (*count >= capacity) break; // no room this time: next read
            GateEvent* e = reinterpret_cast<GateEvent*>(base + *count * objSize);
            memset(e, 0, objSize);
            e->dwOfs = ofsOf(kind, s);
            e->dwData = 0;
            e->dwTimeStamp = GetTickCount();
            e->dwSequence = lastSeq(base, objSize, *count);
            (*count)++;
            seen_[kind][s] = false;
            pending_[kind][s] = false;
        }
    }

    // A full-state read (GetDeviceState), after the real call: blocked empties it (no key or button down for the
    // game, which is also the release of whatever it held), then what the game sees is what it holds.
    void filterState(int kind, bool blocked, BYTE* state, DWORD size) {
        if (kind < 0 || kind > 1 || !state) return;
        if (blocked) memset(state, 0, size);
        sawState(kind, blocked, state, size);
    }

    void sawState(int kind, bool blocked, const BYTE* state, DWORD size) {
        if (kind < 0 || kind > 1 || !state) return;
        if (kind == kKeyboard && size >= 256)
            for (int s = 0; s < 256; s++) seen_[kind][s] = !blocked && (state[s] & 0x80) != 0;
        if (kind == kMouse && size >= kMouseButton0 + 4)
            for (DWORD s = 0; s < kMouseButtons && kMouseButton0 + s < size; s++) seen_[kind][s] = !blocked && (state[kMouseButton0 + s] & 0x80) != 0;
    }

    // Check the game's held keys against the device at the next read (focus back, a key held across a reset).
    void resync() { resync_[0] = resync_[1] = true; }

    bool held(int kind, DWORD ofs) const {
        int slot = -1;
        return kind >= 0 && kind <= 1 && slotOf(kind, ofs, &slot) && seen_[kind][slot];
    }

private:
    static int slots(int kind) { return kind == kKeyboard ? 256 : static_cast<int>(kMouseButtons); }
    static DWORD ofsOf(int kind, int slot) { return kind == kKeyboard ? static_cast<DWORD>(slot) : kMouseButton0 + static_cast<DWORD>(slot); }
    static bool slotOf(int kind, DWORD ofs, int* slot) {
        if (kind == kKeyboard && ofs < 256) {
            *slot = static_cast<int>(ofs);
            return true;
        }
        if (kind == kMouse && ofs >= kMouseButton0 && ofs < kMouseButton0 + kMouseButtons) {
            *slot = static_cast<int>(ofs - kMouseButton0);
            return true;
        }
        return false;
    }
    static DWORD lastSeq(const BYTE* base, DWORD objSize, DWORD count) {
        return count ? reinterpret_cast<const GateEvent*>(base + (count - 1) * objSize)->dwSequence : 0;
    }

    bool seen_[2][256] = {};
    bool pending_[2][256] = {};
    bool wasBlocked_[2] = {};
    bool resync_[2] = {};
};

// Competition Patch watch (owner's rule, 0.3.2): once its module is in the process, Horizon does nothing with the
// game's keyboard any more, also when it was loaded after the host started. present() asks probe (a module lookup,
// cheap but not free) at most once per kIntervalMs and stays true for good once it said yes. takeFirst() is true for
// exactly one caller, the one that logs and unhooks. Any thread.
class CpWatch {
public:
    using ProbeFn = bool (*)();
    static constexpr DWORD kIntervalMs = 1000;

    bool present(DWORD now, ProbeFn probe) {
        if (seen_) return true;
        if (checked_ && static_cast<LONG>(now - next_) < 0) return false;
        checked_ = true;
        next_ = now + kIntervalMs;
        if (!probe || !probe()) return false;
        InterlockedExchange(&seen_, 1);
        return true;
    }
    void markPresent() { InterlockedExchange(&seen_, 1); } // found another way (the module scan at device creation)
    bool seen() const { return seen_ != 0; }
    bool takeFirst() { return seen_ && InterlockedExchange(&announced_, 1) == 0; }

private:
    volatile LONG seen_ = 0;
    volatile LONG announced_ = 0;
    volatile DWORD next_ = 0;
    volatile bool checked_ = false;
};

// The window's key messages while Horizon has the keyboard (captured): presses (WM_KEYDOWN, WM_SYSKEYDOWN) and
// characters (WM_CHAR, WM_SYSCHAR, WM_DEADCHAR, WM_SYSDEADCHAR) stay away from the game; a key-up passes when the
// game saw that key go down (else it would stay down in the game), and every key-up passes while not captured.
// pass() answers whether the game's window procedure gets the message. Game thread (window procedure) only.
class KeyMsgGate {
public:
    static bool isKeyMsg(UINT m) {
        return m == WM_KEYDOWN || m == WM_KEYUP || m == WM_SYSKEYDOWN || m == WM_SYSKEYUP || m == WM_CHAR || m == WM_SYSCHAR ||
               m == WM_DEADCHAR || m == WM_SYSDEADCHAR;
    }

    bool pass(UINT msg, WPARAM vk, bool captured) {
        const unsigned k = static_cast<unsigned>(vk & 0xff);
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
            if (captured) return false;
            down_[k] = true;
            return true;
        }
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP) {
            const bool held = down_[k];
            down_[k] = false;
            return !captured || held;
        }
        if (isKeyMsg(msg)) return !captured; // characters
        return true;
    }

    bool held(WPARAM vk) const { return down_[vk & 0xff]; }

private:
    bool down_[256] = {};
};

// The pointer gate (overlay.cpp) sits in user32's import of win32u!NtUserSetCursorPos only when that is safe: the
// detour has SetCursorPos's two arguments, so user32!SetCursorPos must be nothing but "jmp dword ptr [slot]" (FF 25
// <slot>), the slot must hold win32u!NtUserSetCursorPos, and that must be a system call stub of two dwords ending in
// "ret 8". On another Windows build any of this may differ (another argument list would shift the stack and crash):
// then the exe's own import of user32!SetCursorPos is gated instead.
// The slot address of "jmp dword ptr [slot]" at entry[0..n), 0 when the code is anything else.
inline uintptr_t cursorJumpSlot(const uint8_t* entry, size_t n) {
    if (!entry || n < 6 || entry[0] != 0xFF || entry[1] != 0x25) return 0;
    uint32_t slot = 0;
    memcpy(&slot, entry + 2, 4);
    return static_cast<uintptr_t>(slot);
}
// True when stub[0..n) is one of the 32-bit system call stubs Windows uses, ending in "ret 8" (two dword arguments):
//   mov eax, id; mov edx, imm; call edx | call [edx]; ret 8        (WoW64 on Windows 10/11, 32-bit Windows)
//   mov eax, id; call dword ptr fs:[0C0h]; ret 8                   (WoW64 on Windows 8)
//   mov eax, id; call rel32; ret 8                                 (32-bit Windows 8/10)
// Anything else (another mod's jump at its start, another argument count) is false.
inline bool cursorStubTwoArgs(const uint8_t* s, size_t n) {
    if (!s || n < 10 || s[0] != 0xB8) return false; // mov eax, id
    size_t i = 5;
    if (s[i] == 0xBA) { // mov edx, imm32; call edx / call [edx]
        if (n < i + 7 || s[i + 5] != 0xFF || (s[i + 6] != 0xD2 && s[i + 6] != 0x12)) return false;
        i += 7;
    } else if (s[i] == 0x64 && n >= i + 7 && s[i + 1] == 0xFF && s[i + 2] == 0x15) { // call fs:[imm32]
        i += 7;
    } else if (s[i] == 0xE8) { // call rel32
        i += 5;
    } else {
        return false;
    }
    return n >= i + 3 && s[i] == 0xC2 && s[i + 1] == 0x08 && s[i + 2] == 0x00;
}

} // namespace horizon
