#pragma once
#include <windows.h>
#include <string>
#include "image_utils.h"

enum class OverlayMode { Capture, Pin, ColorPicker, Video, OcrQuick, OcrEditor };

bool Overlay_Open(OverlayMode mode);
bool Overlay_IsOpen();
void Overlay_Close();
void Overlay_Refresh();

// --selftest overlay: opens every mode hidden (EN+TR) with a synthetic selection + annotations, checks the dock
// buttons, layout, text fit and color sampling, returns the annotated export, and verifies close frees everything.
bool Overlay_SelfTest(std::wstring& log, Image& composed);
