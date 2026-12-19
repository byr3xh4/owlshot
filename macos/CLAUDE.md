# Owlshot for macOS
Menu bar app: screenshot, annotate, pin, color pick, OCR, screen record. A native port of the Windows app in `../windows` (same features, palette, EN/TR strings, module split).

## Hard rules
- Swift 5.10+ (SwiftPM, `Package.swift`), only system frameworks (AppKit, ScreenCaptureKit, Vision, AVFoundation, AVKit, Carbon hotkeys, ServiceManagement, CoreGraphics, ImageIO, CryptoKit for the updater SHA-256). No third-party packages.
- **0 warnings, 0 errors**: the target builds with `-warnings-as-errors`. No force unwraps (`!`, `try!`); no deprecated API.
- Min OS macOS 14 (Sonoma: `SCScreenshotManager`). Universal binary, arm64 + x86_64.
- Menu bar app: `LSUIElement = true`, `NSApp.setActivationPolicy(.accessory)`, no Dock icon or main menu. One `NSStatusItem` with `OwlLogo.menuBarImage()` (template image). Windows open only on demand and are released on close.
- UI on the main actor (`@MainActor`); capture, OCR and encoding run off the main thread.
- Every string comes from the localization table (EN/TR, same keys and order as Windows `localization.h`). Switching language at runtime refreshes every open window. Usage strings live in `Resources/<lang>.lproj/InfoPlist.strings`.
- Theme (`Core/Theme.swift`): charcoal bg `#181A1F`, surface `#20232A`/`#292D35`, border `#2C3038`, text `#ECEDEF`/`#A3A6AE`/`#6E727B`, coral `#FF6B5B`, mint `#3CD094`, stop `#FF4757`, icon `#E2E4E9`. Config is JSON at `~/Library/Application Support/Owlshot/config.json`.
- Brand icon: `Sources/Owlshot/OwlLogo.swift` only (vector tracing of the Windows `owlshot.ico` source). Never add PNG/ICNS files to the repo; `AppIcon.icns` is generated at build time.
- Wait for the user to confirm before starting a new phase.

## Modules (Sources/Owlshot/<Module>/; `main.swift` and `OwlLogo.swift` at the root belong to Core)
| Module | Scope | Depends on | Gate |
|---|---|---|---|
| Core | App, TrayController, Hotkeys (Carbon), Config (JSON), Localization, Theme, Controls, ScreenCapture, Toast, SingleInstance, Autostart, Selftest, OwlLogo | none | `--selftest core` |
| UI | MainWindow: sidebar (Capture / Shortcuts / Video & Audio / Settings, as on Windows), 3 × 2 action cards + Quick Settings, six hotkey pickers, EN/TR, folder, switches | Core | `--selftest ui` |
| Overlay | OverlayWindow (per display; modes capture, pin, colorPicker, ocr, video), Annotations, AnnotationDock, ColorPickerPopover, PinWindow | Core | `--selftest overlay` |
| OCR | OcrEngine (Vision tr-TR + en-US), Quick OCR (clipboard) + OcrEditorWindow | Core, Overlay | `--selftest ocr` |
| Update | Updater (URLSession, NSAlert, SHA-256 check of the API digest via CryptoKit, `ditto` unzip + `/bin/sh` swap script) | Core | `--selftest update` |
| Video | VideoRecorder (SCStream → AVAssetWriter, H.264 + AAC MP4), RecordingPill, VideoPreviewWindow | Core, Overlay | `--selftest video` |

Status: Core/UI/Overlay/OCR/Video/Update [UNVERIFIED]. Mark a module [UNVERIFIED] when its code changes, [VERIFIED] once its gate passes.

## Build
- `scripts/build_app.sh`: `swift build -c release --arch arm64 --arch x86_64`, bundles `build/Owlshot.app` (Info.plist, lproj), creates `AppIcon.icns` (`Owlshot --make-iconset` + `iconutil`), ad-hoc `codesign`, runs `--selftest all` (fail = stop), then builds `build/Owlshot-macOS.dmg` with `hdiutil`.
- CI: `.github/workflows/build-all.yml` runs the same script on `macos-15-intel` for every push to `main` and uploads the DMG + ZIP; a `v*` tag sets `OWLSHOT_VERSION` and publishes them in the release.
- This repo is edited on Windows: Swift cannot be compiled here. Keep code simple enough to check by reading; CI is the compiler.

## Testing
- `Owlshot.app/Contents/MacOS/Owlshot --selftest <core|ui|overlay|ocr|video|all>`: report on stdout, exit 0 = pass, 1 = fail, 2 = usage.
- Headless: no windows shown, no clipboard writes, no permission prompts. A check that needs a TCC permission CI lacks (Screen Recording, Microphone, Accessibility) prints WARN, not FAIL.
- After an edit, run the gate of the changed module plus its dependents (table above). A Core change requires `all`.
- Each module adds its checks to the selftest and reports `[module] check: PASS|FAIL|WARN` (no SKIP).
