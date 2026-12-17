# Owlshot monorepo

- `windows/` — Win32 C++ app (CMake + Ninja + MSVC). See `windows/CLAUDE.md`.
- `macos/` — Swift app (SwiftPM, universal arm64 + x86_64 `.dmg`). See `macos/CLAUDE.md`.
- `shared/emoji_catalog.json` — single emoji catalog (categories + EN/TR keywords) for both apps: Windows embeds it as RCDATA 2 (`owlshot.rc`), macOS copies it into `Contents/Resources` (`scripts/build_app.sh`). Edit only this file.

## Parity rule (mandatory)

**Any feature, UI, or localization change MUST ALWAYS be implemented in parity across BOTH `windows/` and `macos/` before committing.**

- Never commit a change that touches only one platform when the change is user-visible (features, UI, behaviour, strings, translations, hotkeys, settings, selftests).
- Localization: every string added/changed/removed in `windows/src/localization.h` must have the matching change in `macos/Sources/Owlshot/Core/Localization.swift` (and `macos/Resources/*.lproj` where relevant), for every language.
- If something genuinely cannot be done on one platform, say so explicitly and get the user's approval before committing.
- Platform-only fixes (build, CI, OS-specific bugs) are allowed, but state that in the commit message.

### Known platform exceptions (approved)
- **`Fn` / Globe shortcuts are macOS-only.** macOS sees Fn as `NSEvent.ModifierFlags.function` (Carbon bit 17): `Hotkey.function`, standalone `Hotkey.fnAlone` (fires on release if no other key was pressed) and combos such as `🌐⇧A`. Carbon `RegisterEventHotKey` ignores Fn, so these go through `NSEvent` global/local monitors (global needs Accessibility). Arrows, F-keys, Home/End/PgUp/PgDn always carry `.function`, so Fn cannot be combined with them. On Windows the keyboard firmware/BIOS consumes Fn before the OS sees it: no Windows counterpart is possible.
- Annotation palette (`kPalette` / `Theme.annotationColors`, 12 colours) and the dock tool order (`Select, Arrow, Rect, Pen, Highlighter, Pixelate, Text, Emoji, Step, Spotlight, Magnifier`: Windows `Tool` / `DArrow…`, macOS `AnnotationTool.dockTools`) must stay identical and in the same order on both platforms. Emoji stamps come only from `shared/emoji_catalog.json`. Custom colour uses the native dialog (Windows `ChooseColorW`, macOS `NSColorPanel` incl. its HEX field); "More emoji" opens the native picker (Windows Win+. panel, macOS Character Viewer).

## CI

`.github/workflows/build-all.yml` builds and tests both platforms in parallel on every push to `main` and attaches `Owlshot.exe`, `Owlshot-v1.0.0-win-x64.zip` and `Owlshot-macOS.dmg` to the `v1.0.0` GitHub Release (marked latest).
