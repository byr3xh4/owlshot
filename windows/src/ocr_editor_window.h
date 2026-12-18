#pragma once
#include <windows.h>
#include <string>

// Dark OCR editor: editable multiline text + Join Lines / Clean Spaces / UPPERCASE / lowercase
// and a mint "Copy Text" button (Ctrl+Enter) that copies, closes and releases every resource.
void OcrEditor_Show(const std::wstring& text);
void OcrEditor_Close();
bool OcrEditor_IsOpen();
void OcrEditor_Refresh();  // language switch
// Text utilities (selftest): CRLF / CR -> LF + NBSP -> space on load; Clean Spaces collapses spaces/tabs, trims
// every line and drops blank lines.
std::wstring OcrEditor_Normalize(const std::wstring& text);
std::wstring OcrEditor_CleanSpaces(const std::wstring& text);
