#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

// Screen + audio recorder: Windows.Graphics.Capture -> Direct3D11 -> Media Foundation sink writer
// (hardware H.264, 60 FPS constant frame rate) with WASAPI loopback / microphone mixed into AAC.
// Everything runs on a worker thread; Media Foundation is started only while recording so idle RAM stays tiny.
//
// The host receives WM_APP_RECORDER with wParam = RecEvent and must call Recorder_Join() on
// Finished / Failed.

enum class RecEvent : WPARAM { Started = 1, Finished = 2, Failed = 3 };

// `region` is in physical screen pixels; it is clipped to the monitor under its center.
bool Recorder_Start(RECT region);
void Recorder_Stop();                 // asynchronous; Finished follows once the file is finalized
void Recorder_Join();                 // waits for the worker and frees everything

bool Recorder_IsActive();             // from Start until Join
bool Recorder_Succeeded();            // valid after Join
const std::wstring& Recorder_Path();  // output .mp4
RECT Recorder_Region();               // the region actually recorded (even-sized, single monitor)
int64_t Recorder_ElapsedMs();

// Pause cuts the paused span out of the file: video, audio and the elapsed timer all freeze.
bool Recorder_IsPaused();
void Recorder_SetPaused(bool paused);

bool Recorder_MicAvailable();

// --selftest video: WGC support + capture item/pool/session (never started), D3D11 device, MF H.264/AAC encoders,
// WASAPI endpoints (output/mic only warn). Runs on its own MTA thread and releases everything before returning.
bool Recorder_SelfTest(std::wstring& log);
bool Recorder_MicMuted();
void Recorder_SetMicMuted(bool muted);
