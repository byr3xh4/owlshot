#pragma once
#include <windows.h>

bool Tray_Create(HWND owner);
void Tray_Recreate();          // after Explorer restarts (TaskbarCreated)
void Tray_Destroy();
void Tray_UpdateTip();         // after language / hotkey change
void Tray_ShowMenu(HWND owner, POINT anchor);
void Tray_Balloon(const wchar_t* title, const wchar_t* text);
UINT Tray_TaskbarCreatedMsg();

// Undocumented-but-stable uxtheme switch that gives Win32 context menus the dark theme.
void Tray_EnableDarkMenus();
