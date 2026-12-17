#pragma once
#include <windows.h>
#include <string>

// Friendly 5-card onboarding guide (Back / Next / Skip / Done). Shown once on first launch and from the tray /
// Settings anytime. Shortcut chips come from the live hotkey config. Closing releases every resource.
void Guide_Show();
void Guide_Close();
bool Guide_IsOpen();
void Guide_Refresh();  // language or hotkeys changed
// --selftest: paints every card hidden in EN + TR with the text audit on (titles, buttons, chips must fit,
// wrapped body text must fit its box), steps Back/Next, then closes.
bool Guide_SelfTest(std::wstring& log);
