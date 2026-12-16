#pragma once
#include <windows.h>

// 2px coral border drawn strictly outside the recorded rectangle. Click-through, topmost and excluded
// from capture, so it is never part of the video. Built from four 2px strips: a full-size layered window
// would cost a redirection surface the size of the region (tens of MB on 4K), the strips cost almost nothing.
void RecFrame_Show(RECT region);
void RecFrame_Hide();
