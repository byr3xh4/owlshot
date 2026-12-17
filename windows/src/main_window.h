#pragma once
#include <windows.h>
#include <string>

enum class Page : int { Capture = 0, Shortcuts = 1, Video = 2, Settings = 3, Guide = 4 };

void MainWindow_Show(int page = -1);   // -1 keeps the current page
void MainWindow_Hide(bool releaseResources);
bool MainWindow_IsVisible();
bool MainWindow_HasDevice();         // a Direct2D render target is alive (even while hidden/minimized)
void MainWindow_Refresh();             // language or config changed
void MainWindow_Destroy();
// --selftest ui: lays the window out hidden for EN/TR x every page x default/minimum size, checks hit rects stay
// inside the client and never overlap, and that no fixed-width text overflows. Destroys the window afterwards.
bool MainWindow_SelfTest(std::wstring& log);
