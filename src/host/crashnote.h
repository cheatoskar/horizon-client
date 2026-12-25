// What went wrong when a guarded call into a plugin failed: exception, place in the code, free memory.
// The games are 32-bit, and the 2006 ones get only 2 GB: "out of memory" has to be readable in a report.
#pragma once
#include <windows.h>

namespace horizon {

// For __except(noteCrash(GetExceptionInformation())): keeps the facts, always returns EXCEPTION_EXECUTE_HANDLER.
int noteCrash(EXCEPTION_POINTERS* ep);
// Writes the kept facts and the memory state as text, then forgets them. "" when nothing was kept.
void takeCrashNote(char* out, size_t outSize);
// "1890 of 2048 MB used, largest free block 1.1 MB". Walks the address space: not for every frame.
void describeMemory(char* out, size_t outSize);
// Cheap. True once per session, when less than 200 MB of address space are left.
bool memoryRunsLow();

} // namespace horizon
