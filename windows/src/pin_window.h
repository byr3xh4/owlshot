#pragma once
#include <windows.h>
#include "image_utils.h"

// Topmost always-on-top snapshot at screen position (x, y) in physical pixels.
// Drag to move, wheel to resize (Ctrl+wheel: opacity), right-click menu (Copy, Save, Opacity, Close),
// double-click / Esc to close and free it, Ctrl+C copy, Ctrl+S save, Ctrl+0 original size.
bool Pin_Create(Image img, int x, int y);
void Pin_CloseAll();
