# Owlshot
Windows tray app: screenshot, annotate, pin, color pick, OCR, screen record. One static `Owlshot.exe` (~470 KB).

## Hard rules
- C++20, MSVC only (`/utf-8 /W4 /permissive-`), CMake. **0 warnings, 0 errors.**
- ZERO external libs/DLLs (no FFmpeg/NuGet). Native only: Win32, D2D, DWrite, GDI+, D3D11, WGC, Media Foundation, WASAPI, Windows.Media.Ocr (C++/WinRT).
- Min OS: Win10 2004+ (WGC needs 1903, `WDA_EXCLUDEFROMCAPTURE` needs 2004), Win11.
- Idle tray RAM ~2–5 MB private. Heavy subsystems on demand; release everything on hide/close + `App_TrimMemory()` (HeapCompact + `SetProcessWorkingSetSize(-1,-1)`).
- Every string via `localization.h` (`S` enum + `kLoc`, EN/TR, same order, compile-time checked). Runtime switch: each window has `*_Refresh()`, called from `SetLanguage` (main.cpp).
- Theme (`theme.h`): bg `#121316`, surface `#18191C`, border `#22242A`/`#2A2C32`, coral `#FF7A59`, mint `#10B981`, stop `#FF4757`.
- UI in physical px (RTs at 96 DPI), scaled by monitor DPI `s`.
- Wait for user confirmation before starting a new phase.

## Memory rules (measured, do not regress)
| Rule | Why |
|---|---|
| All D2D RTs use `gfx::kTargetType` (SOFTWARE) | GPU RT leaves 80–120 MB driver commit forever |
| `App_ReleaseGraphicsIfIdle()` drops D2D/DWrite factories when no window holds a device | add every new D2D window's `*_IsOpen()`/`HasDevice()` to that check (main.cpp) |
| Main window drops RT 1.2 s after last paint; status pill drawn with GDI+ | WARP frees ~6 MB cache 1–2 s after last frame |
| OCR runs in child `Owlshot.exe --ocr-worker <section> <pipe>` | OCR runtime keeps ~100 MB committed in-process |
| `CoFreeUnusedLibrariesEx` at recorder thread end + in `App_TrimMemory` | unloads MF encoder/MediaEngine COM DLLs |
| Main window hit rects via `AddHit` (scroll offset applied); hotkey IDs `HKey0..HKeyLast` | IDs must cover `kHotkeyCount` |

## Build
- `.\build.cmd`: kills running `Owlshot.exe`, builds Release (VS 2022), runs `--selftest all` (fail → stop, no copy), copies to Desktop, refreshes Explorer icon cache (`tools\refresh_shell.ps1`), starts it with `--tray` via `Start-Process` (never `start`: inherited handles hang piped builds).
- Shell identity: `Config_RegisterShellIdentity()` at startup sets AUMID `Owlshot.ScreenshotRecorder` + writes Start Menu `Owlshot.lnk` (same AUMID, icon exe,0) → toast header icon/name.
- Icon: `powershell -File tools\make_icon.ps1` (Desktop `owlshot_logo.jpeg` → `src\owlshot.ico`, transparent squircle, 16–256). Resource 1 via `owlshot.rc` = exe/window/tray icon + main-window header (`logo.cpp`).
- Icon colors: idle `theme::IconFg` #E2E4E9, secondary `IconDim` #8A8F9D, hover/active `Accent`/`AccentHi`, confirm `Mint`; strokes `gfx::IconStroke()` (bevel joins, ~2 px).

## Module map (src/)
| Module | Files | Depends on | Selftest | Status |
|---|---|---|---|---|
| Core/Tray/Config | main, app.h, tray, hotkeys, config, localization.h, theme.h, gfx, icons, logo, image_utils, selftest | — | `--selftest core` | [VERIFIED] |
| MainUI | main_window | Core | `--selftest ui` | [VERIFIED] |
| Overlay/Annotations/Pin/Toast | overlay_window, annotations, pin_window, toast_window | Core | `--selftest overlay` | [VERIFIED] |
| OCR | ocr_engine, ocr_editor_window (+ overlay modes OcrQuick/OcrEditor) | Core, Overlay, Toast | `--selftest ocr` | [VERIFIED] |
| Update | updater (WinHTTP + BCrypt delay-loaded, SHA-256 check of the API digest, TaskDialog, `.bat` swap helper) | Core | `--selftest update` | [VERIFIED] |
| Video/Audio | recorder, recording_bar, recording_frame, video_preview_window | Core, Overlay | `--selftest video` | [VERIFIED] (after record+preview RAM settles ~12 MB: GPU driver/MF core) |

Key flows: hotkey → `WM_HOTKEY` → `AppCmd` → `BeginOverlay(mode)`; OCR result → `WM_APP_OCR`; recorder → `WM_APP_RECORDER`.
Overlay modes: Capture, Pin, ColorPicker, Video, OcrQuick, OcrEditor.
Default hotkeys: PrtSc, Ctrl+PrtSc, Ctrl+Shift+P/C/T, OCR editor Ctrl+Shift+E (Ctrl+Alt = AltGr on TR-Q, blocks ₺).

## Testing rule
- After an edit, test ONLY the modified module + its direct dependents (table above) with their `--selftest`. Never re-run end-to-end tests on untouched [VERIFIED] modules.
- Edit to Core → retest all dependents (`--selftest all`). Set a module back to [UNVERIFIED] when its code changes; [VERIFIED] once its selftest passes.
- Run: `build\Release\Owlshot.exe --selftest <core|ui|overlay|ocr|video|all> | Out-String` → report on stdout, `$LASTEXITCODE` 0 = pass, 1 = fail, 2 = usage. Headless (`App_Headless()`): windows are created + painted hidden, never shown/focused; no clipboard writes; config round-trip uses a temp ini; works while a normal Owlshot runs (full hotkey install then skipped).
- What each checks: core = config.ini round-trip, hotkeys valid/unique/registrable (+ full install), AUMID + Start Menu shortcut, tray icon add/remove · ui = EN/TR × 4 pages × default/min size (+ scrolled): hit rects inside client and non-overlapping, no fixed-width text overflow (`gfx::SetTextAudit`), RAM < 10 MB after close · overlay = capture/color-picker/video/OCR modes EN+TR: dock buttons present/in-screen/non-overlapping, text fit, hex sampling, annotated export, Select tool (pick / move / resize handles / Delete + undo/redo), smart detect (window-rect cache init/clear, receipt box, hover + single-click select), all resources freed; pin create/close · ocr = real OCR in the worker process on a rendered "OWLSHOT 2026", OCR editor EN+TR paint/close · video = WGC item/pool/session, D3D11, MF H.264 + AAC encoders, WASAPI (output/mic only warn), recording frame + pill EN+TR, preview window EN+TR, all closed.
- Timing: core/overlay/ocr/video < 1 s each; ui ~3 s because it waits for WARP's deferred cache release before the RAM check. Overlay/ocr/video report RAM without waiting (not a pass criterion).
- New windows: guard `ShowWindow`/`SWP_SHOWWINDOW` with `App_Headless()` and add a check to `selftest.cpp`.
- Manual memory check (when needed): idle → open → close/hide; private must return to ~2–5 MB within ~4 s.