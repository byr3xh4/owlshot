# Owlshot monorepo

- `windows/` — Win32 C++ app (CMake + Ninja + MSVC). See `windows/CLAUDE.md`.
- `macos/` — Swift app (SwiftPM, universal arm64 + x86_64 `.dmg`). See `macos/CLAUDE.md`.

## Parity rule (mandatory)

**Any feature, UI, or localization change MUST ALWAYS be implemented in parity across BOTH `windows/` and `macos/` before committing.**

- Never commit a change that touches only one platform when the change is user-visible (features, UI, behaviour, strings, translations, hotkeys, settings, selftests).
- Localization: every string added/changed/removed in `windows/src/localization.h` must have the matching change in `macos/Sources/Owlshot/Core/Localization.swift` (and `macos/Resources/*.lproj` where relevant), for every language.
- If something genuinely cannot be done on one platform, say so explicitly and get the user's approval before committing.
- Platform-only fixes (build, CI, OS-specific bugs) are allowed, but state that in the commit message.

## CI

`.github/workflows/build-all.yml` builds and tests both platforms in parallel on every push to `main` and attaches `Owlshot.exe`, `Owlshot-v1.0.0-win-x64.zip` and `Owlshot-macOS.dmg` to the `v1.0.0` GitHub Release (marked latest).
