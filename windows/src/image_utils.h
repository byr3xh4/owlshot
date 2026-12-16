#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

// Opaque 32-bit BGRA image, top-down rows, tightly packed.
struct Image {
    int w = 0;
    int h = 0;
    std::vector<uint32_t> px;
    bool Empty() const { return w <= 0 || h <= 0 || px.empty(); }
};

// Copies a rectangle out of a top-down BGRA buffer and forces alpha to 255.
Image Image_Crop(const uint32_t* src, int srcW, int srcH, RECT r);

bool Clipboard_SetImage(HWND owner, const Image& img);
bool Clipboard_SetText(HWND owner, const std::wstring& text);

// Saves PNG; returns false on failure.
bool Image_SavePng(const Image& img, const std::wstring& path);

// "<folder>\Owlshot_2026-12-13_21-47-05<ext>" (folder is created if missing).
std::wstring Image_NewCapturePath(const std::wstring& folder, const wchar_t* ext = L".png");
