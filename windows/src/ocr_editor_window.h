#pragma once
#include <windows.h>
#include <string>

// Dark OCR editor: editable multiline text + Join Lines / Clean Spaces / UPPERCASE / lowercase
// and a mint "Copy Text" button (Ctrl+Enter) that copies, closes and releases every resource.
void OcrEditor_Show(const std::wstring& text);
void OcrEditor_Close();
bool OcrEditor_IsOpen();
void OcrEditor_Refresh();  // language switch
