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

## Privacy & Public Repo Hygiene (mandatory)

This repository is public. In every change, commit, doc, test and release:
- Never include real names, personal emails, local user paths (`<drive>:\Users\<name>`, `/Users/<name>`, `/home/<name>`), machine/host names, tokens, passwords or API keys.
- Attribution and copyright (`LICENSE`, `README.md`, docs) always use `byr3xh4`. Commits use `byr3xh4 <byr3xh4@users.noreply.github.com>`.
- Paths in docs, comments and tests use generic placeholders (`<repo-root>`, `%TEMP%`, `$TMPDIR`) or repo-relative paths, never an absolute path from this machine.
- Before every commit/push, check `git status` and the staged diff (`git diff --cached`) for personal info, secrets and build/temp artifacts. If anything is found, stop and ask.

## CI

`.github/workflows/build-all.yml` builds and tests both platforms in parallel on every push to `main` (artifacts only). Pushing a `v*` tag also stamps the version from the tag (Windows `version.h`, macOS `CFBundleShortVersionString`) and publishes a GitHub Release (marked latest) with `Owlshot.exe`, `Owlshot-<tag>-win-x64.zip`, `Owlshot-macOS.zip`, `Owlshot-macOS.dmg` and `SHA256SUMS.txt` (SHA-256 of the four files, generated and re-verified in the release job).

## Auto-update
Both apps check `https://api.github.com/repositories/1500495915/releases/latest` (manual: Settings / tray "Check for Updates"; silent once ~8 s after launch when `CheckUpdates`/`checkUpdates` is on). Windows downloads `Owlshot.exe` and swaps it with a self-deleting `.bat` (`windows/src/updater.cpp`); macOS downloads `Owlshot-macOS.zip` and swaps the bundle with a shell script (`macos/Sources/Owlshot/Core/Updater.swift`). Asset names are part of the contract: keep them in the workflow. User config is never touched. Selftest module: `update`.
- **Pinned by repository id** (`1500495915` = byr3xh4/owlshot), never by owner/name: the id survives a user/repo rename and cannot be squatted by someone registering a freed name. Do not change it back to a name-based URL.
- **Integrity:** an asset is offered only with a valid `sha256:` API `digest` and a `https://github.com/` download URL. The download must match the size and the SHA-256 exactly (Windows BCrypt, macOS CryptoKit), plus PE `MZ` (Windows) or a bundle-id-checked `.app` (macOS); otherwise the temp folder is deleted and nothing is replaced (`UpdBadChecksum` / `updBadChecksum`). The swap scripts keep the old binary when the copy fails.

## Pre-Push Privacy, Security & Release Gate (mandatory, no bypass)

Before every `git push` (and before any history rewrite, force-push, or deleting/recreating the GitHub repository) all of the following must pass. Any failure is a **hard stop**: fix it and re-run. Never use `--no-verify`, never weaken the scan patterns, never silence warnings or selftests to pass.
1. **Identity / path scan:** every commit to be pushed has author and committer `byr3xh4 <byr3xh4@users.noreply.github.com>` (co-author trailer `noreply@anthropic.com` allowed); no real names, personal e-mails, host names, or local user paths in added lines, file names or messages.
2. **Secret / endpoint scan:** no tokens (`ghp_`, `github_pat_`, `AKIA`, `sk-`, `xox?-`, `AIza`), private keys, inline credentials, Slack/Discord webhooks, or endpoints other than GitHub's own API/release hosts; no `.env`, keys, `settings.local.json`, `.DS_Store` or build outputs (`.exe`, `.dmg`, `.zip`, `.pdb`) tracked.
3. **Tests:** the selftest gate of every changed module and its dependents passes (Windows `build\Release\Owlshot.exe --selftest all` for Core/updater changes; macOS via CI `--selftest all`), with 0 build warnings.
4. **License / assets / README:** `LICENSE` is MIT © `byr3xh4`, both app metadata copyrights match, README EN/TR sections and the AS IS disclaimer agree; no third-party icons, fonts, sounds or copied code without a compatible license (emoji are Unicode text rendered by the system font).
5. **Release / updater sanity:** the workflow still publishes the contract asset names plus `SHA256SUMS.txt`; updater URL pinned by repository id; checksum verification in place on both platforms.

The hook `tools/git-hooks/pre-push` automates 1 and 2. Enable it once per clone: `git config core.hooksPath tools/git-hooks` (on macOS/Linux also `chmod +x tools/git-hooks/pre-push`). Dry run: `tools/git-hooks/pre-push --range origin/main..HEAD` (or `--range --all`). The only accepted historical match is commit `3ca4d62`: its rule text quoted the drive-letter path *pattern* with an ellipsis, not a real path (reworded since).
