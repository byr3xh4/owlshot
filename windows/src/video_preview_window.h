#pragma once
#include <windows.h>
#include <string>

// Post-recording preview: Media Foundation IMFMediaEngine playback (frame-server mode, D3D11 -> Direct2D)
// with play/pause, scrubber, MM:SS / MM:SS and mute, plus Copy Video (CF_HDROP), Open Folder, Delete, Close.
// Every COM / Media Foundation / D3D resource is released when the window closes.
void Preview_Show(const std::wstring& mp4Path, int videoW, int videoH);
void Preview_Close();
bool Preview_IsOpen();
void Preview_Refresh();  // language changed
