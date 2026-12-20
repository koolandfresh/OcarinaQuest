#pragma once

#include "fast/WindowIcon.h"

// OcarinaQuest icon for the window (tools/triaevum_release/branding):
// 64x64 pixels compiled in, so no file lookup can fail.
const Fast::WindowIconImage& TriAevumWindowIcon();

const Fast::WindowIconImage& ResolveWindowIcon(const Fast::WindowIconImage* titleIcon);
