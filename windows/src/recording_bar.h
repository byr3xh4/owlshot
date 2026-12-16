#pragma once
#include <windows.h>

// Tiny draggable topmost pill shown while recording: pulsing dot, MM:SS timer, pause/resume,
// mic mute toggle and Stop & finish.
// Placed outside `region` when possible and excluded from every screen capture (WDA_EXCLUDEFROMCAPTURE).
void RecBar_Show(RECT region);
void RecBar_Hide();
bool RecBar_IsOpen();
void RecBar_Refresh();  // language changed
