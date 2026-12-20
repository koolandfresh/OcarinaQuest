#pragma once

// A diagnostic for hangs: with TRIAEVUM_HANG_WATCHDOG_MS=<ms> set, a thread watches a progress
// count the frame loop raises, and when it has not moved for that long (after it first moved),
// prints the call stack of every thread of the process to stderr as module+RVA frames
// (symbolize with llvm-symbolizer --obj=<module> 0x<image base + RVA>). It prints at most twice.
// Without the variable nothing starts and NoteHangWatchdogProgress is one relaxed add.

#include <cstdint>

namespace Oot3dNativeGame {

void StartHangWatchdogFromEnvironment();
void NoteHangWatchdogProgress();

} // namespace Oot3dNativeGame
