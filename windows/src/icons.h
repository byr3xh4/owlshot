#pragma once
#include <d2d1.h>

enum class Icon {
    Camera, Video, Pin, Eyedropper, Keyboard, Crop, Gear, Mic, Speaker,
    Clipboard, Folder, Minimize, Close, Tray, Save, Globe, Info,
    Arrow, Square, Pen, Highlighter, Pixelate, Text, Undo, Ocr, OcrEdit, Maximize, Restore, Smiley, Step, Spotlight, Magnifier, Redo, Cursor
};

// Draws a 24-unit-grid line icon scaled into `box` (square).
void DrawIcon(ID2D1RenderTarget* rt, Icon icon, const D2D1_RECT_F& box, ID2D1Brush* brush, float strokeWidth = 1.6f);
