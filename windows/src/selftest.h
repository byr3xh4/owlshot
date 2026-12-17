#pragma once
#include <windows.h>

// Owlshot.exe --selftest <core|ui|overlay|ocr|video|update|all>
// Headless, deterministic module checks: windows are created and painted hidden (App_Headless), nothing is shown,
// focused, copied to the clipboard or written to the user's config. Prints a report to stdout (or the parent
// console) and returns the process exit code: 0 = every required check passed, 1 = a check failed, 2 = bad usage.
// `otherInstance`: a normal Owlshot is running (its hotkeys are taken, so the full hotkey install is skipped).
int SelfTest_Run(const wchar_t* module, bool otherInstance);
