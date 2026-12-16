#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

// Lightweight, click-through, self-closing Direct2D toast in the bottom-right corner of the
// monitor under the cursor: "[swatch] Copied #FF7A59". All resources are freed when it fades out.
void Toast_ShowColor(const std::wstring& hex, uint32_t rgb);
// Same toast with a plain message and an accent swatch (e.g. "Copied 42 characters").
void Toast_ShowText(const std::wstring& text, uint32_t rgb);
void Toast_Close();
bool Toast_IsOpen();
