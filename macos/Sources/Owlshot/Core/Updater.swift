import AppKit
import CryptoKit

/// In-place updater fed by GitHub Releases (Windows `updater.cpp`): no Sparkle, only URLSession, `ditto` and `/bin/sh`.
/// Flow: check → dialog → download `Owlshot-macOS.zip` to a temp folder → `ditto -x -k` → a tiny shell script waits for
/// this process to exit, swaps the `.app` bundle in place (ditto keeps permissions, symlinks and the signature),
/// relaunches it and removes the temp folder. `~/Library/Application Support/Owlshot` is never touched.
struct UpdateRelease: Equatable {
    var tag = ""
    var version = ""
    var notes = ""
    var assetURL: URL?
    var assetSize = 0
    /// Asset "digest" from the API ("sha256:<hex>"), 64 lowercase hex chars.
    var sha256 = ""
}

enum UpdateLogic {
    /// By numeric repository id (byr3xh4/owlshot = 1500495915), not owner/name: the id survives a user or repo rename
    /// and can never be claimed by someone who registers a freed name (Windows `kUpdateApiUrl`).
    static let apiURL = URL(string: "https://api.github.com/repositories/1500495915/releases/latest")
    static let assetName = "Owlshot-macOS.zip"
    /// Only GitHub release downloads are fetched (they redirect to GitHub's own object storage).
    static let downloadPrefix = "https://github.com/"

    /// SHA-256 as 64 lowercase hex chars.
    static func sha256(_ data: Data) -> String {
        SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    /// SHA-256 of a file (memory-mapped; the update zip is a few MB); nil when it cannot be read.
    static func sha256(file: URL) -> String? {
        guard let data = try? Data(contentsOf: file, options: .alwaysMapped) else { return nil }
        return sha256(data)
    }

    /// "v1.2.3" → [1, 2, 3, 0]; nil when there is no leading number.
    static func parseVersion(_ text: String) -> [Int]? {
        var rest = Substring(text.trimmingCharacters(in: .whitespaces))
        while let first = rest.first, first == "v" || first == "V" { rest = rest.dropFirst() }
        var parts: [Int] = []
        while parts.count < 4 {
            let digits = rest.prefix { $0.isASCII && $0.isNumber }
            guard !digits.isEmpty, digits.count <= 5, let value = Int(digits) else { break }
            parts.append(value)
            rest = rest.dropFirst(digits.count)
            guard rest.first == "." else { break }
            rest = rest.dropFirst()
        }
        guard !parts.isEmpty else { return nil }
        return parts + Array(repeating: 0, count: 4 - parts.count)
    }

    /// < 0: a is older, 0: same, > 0: a is newer.
    static func compare(_ a: String, _ b: String) -> Int {
        let va = parseVersion(a) ?? [0, 0, 0, 0], vb = parseVersion(b) ?? [0, 0, 0, 0]
        for (x, y) in zip(va, vb) where x != y { return x < y ? -1 : 1 }
        return 0
    }

    /// GitHub "release" JSON; nil for API errors or garbage.
    static func parseRelease(_ data: Data) -> UpdateRelease? {
        guard let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let tag = object["tag_name"] as? String, !tag.isEmpty, parseVersion(tag) != nil else { return nil }
        var release = UpdateRelease()
        release.tag = tag
        release.version = String(tag.drop(while: { $0 == "v" || $0 == "V" }))
        var notes = ((object["body"] as? String) ?? "").replacingOccurrences(of: "\r", with: "")
        while let last = notes.last, last == "\n" || last == " " { notes.removeLast() }
        release.notes = notes
        let assets = (object["assets"] as? [[String: Any]]) ?? []
        // No verifiable SHA-256 digest or a non-GitHub url: no download offered at all.
        if let asset = assets.first(where: { ($0["name"] as? String) == assetName }),
           let digest = asset["digest"] as? String, digest.hasPrefix("sha256:"),
           case let hex = digest.dropFirst(7).lowercased(), hex.count == 64, hex.allSatisfy({ $0.isHexDigit && $0.isASCII }),
           let link = asset["browser_download_url"] as? String, link.hasPrefix(downloadPrefix), let url = URL(string: link) {
            release.assetURL = url
            release.assetSize = (asset["size"] as? Int) ?? 0
            release.sha256 = hex
        }
        return release
    }

    private static func quote(_ path: String) -> String {
        "'" + path.replacingOccurrences(of: "'", with: "'\\''") + "'"
    }

    /// Waits for `pid` to exit, replaces `target` with `newApp` (rollback on failure), relaunches it, removes `tempDir`.
    static func helperScript(pid: Int32, newApp: String, target: String, tempDir: String, relaunch: Bool) -> String {
        var s = "#!/bin/sh\n"
        s += "PID=\(pid)\nNEW=\(quote(newApp))\nTARGET=\(quote(target))\nTMP=\(quote(tempDir))\n"
        s += "BACKUP=\"$TMP/previous.app\"\n"
        s += "n=0\n"
        s += "while kill -0 \"$PID\" 2>/dev/null; do\n"
        s += "  n=$((n + 1)); [ \"$n\" -ge 240 ] && { rm -rf \"$TMP\"; exit 1; }\n"
        s += "  sleep 0.5\n"
        s += "done\n"
        s += "if mv \"$TARGET\" \"$BACKUP\"; then\n"
        s += "  if ditto \"$NEW\" \"$TARGET\"; then\n"
        s += "    xattr -dr com.apple.quarantine \"$TARGET\" 2>/dev/null\n"
        s += "  else\n"
        s += "    rm -rf \"$TARGET\"; mv \"$BACKUP\" \"$TARGET\"\n"   // roll back to the old bundle
        s += "  fi\n"
        s += "fi\n"
        if relaunch { s += "open \"$TARGET\"\n" }
        s += "rm -rf \"$TMP\"\n"
        return s
    }

    /// Starts `/bin/sh script` detached from our stdio; it keeps running after Owlshot quits.
    @discardableResult
    static func runScript(at url: URL) -> Process? {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/bin/sh")
        process.arguments = [url.path]
        process.standardInput = FileHandle.nullDevice
        process.standardOutput = FileHandle.nullDevice
        process.standardError = FileHandle.nullDevice
        do {
            try process.run()
            return process
        } catch {
            return nil
        }
    }

    /// The running bundle can be replaced: not on a disk image, not translocated, folder writable.
    static func canReplace(_ bundle: URL) -> Bool {
        let path = bundle.path
        guard bundle.pathExtension == "app", !path.contains("/AppTranslocation/"), !path.hasPrefix("/Volumes/") else { return false }
        let fm = FileManager.default
        return fm.isWritableFile(atPath: bundle.deletingLastPathComponent().path) && fm.isWritableFile(atPath: path)
    }
}

@MainActor
final class Updater {
    static let shared = Updater()

    private(set) var isBusy = false
    private(set) var pending: UpdateRelease?
    var onStateChange: (() -> Void)?

    // MARK: Check

    func check(manual: Bool) {
        guard !AppEnv.headless else { return }
        if isBusy {
            if manual, pending != nil { showDialog() }
            return
        }
        guard let url = UpdateLogic.apiURL else { return }
        setBusy(true)
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        request.setValue("Owlshot-Updater/\(AppEnv.version)", forHTTPHeaderField: "User-Agent")
        URLSession.shared.dataTask(with: request) { data, response, _ in
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            let release = status == 200 ? data.flatMap { UpdateLogic.parseRelease($0) } : nil
            DispatchQueue.main.async {
                MainActor.assumeIsolated { Updater.shared.checked(release, manual: manual) }
            }
        }.resume()
    }

    private func checked(_ release: UpdateRelease?, manual: Bool) {
        setBusy(false)
        guard let release else {
            if manual { message(L(.updSection), L(.updCheckFailed), style: .warning) }
            return
        }
        guard UpdateLogic.compare(release.version, AppEnv.version) > 0 else {
            pending = nil
            if manual { message(L(.updUpToDate), String(format: L(.updUpToDateFmt), AppEnv.version), style: .informational) }
            return
        }
        pending = release
        if manual {
            showDialog()
        } else {
            Toast.shared.show(String(format: L(.updAvailableFmt), release.version), L(.updClickToUpdate), accent: Theme.coral)
        }
        onStateChange?()
    }

    // MARK: Dialog

    func showDialog() {
        guard !AppEnv.headless, let release = pending else { return }
        let alert = NSAlert()
        alert.messageText = String(format: L(.updAvailableFmt), release.version)
        alert.informativeText = String(format: L(.updCurrentFmt), AppEnv.version)
        alert.icon = NSApp.applicationIconImage
        alert.addButton(withTitle: L(.updNow))
        alert.addButton(withTitle: L(.updLater))
        if !release.notes.isEmpty {
            let text = release.notes.count > 3000 ? String(release.notes.prefix(3000)) + "…" : release.notes
            let scroll = NSTextView.scrollableTextView()
            scroll.frame = NSRect(x: 0, y: 0, width: 420, height: 180)
            scroll.borderType = .bezelBorder
            if let view = scroll.documentView as? NSTextView {
                view.isEditable = false
                view.string = L(.updReleaseNotes) + "\n\n" + text
                view.font = NSFont.systemFont(ofSize: 12)
                view.textContainerInset = NSSize(width: 4, height: 6)
            }
            alert.accessoryView = scroll
        }
        NSApp.activate()
        if alert.runModal() == .alertFirstButtonReturn { download(release) }
    }

    private func message(_ title: String, _ text: String, style: NSAlert.Style) {
        guard !AppEnv.headless else { return }
        let alert = NSAlert()
        alert.alertStyle = style
        alert.messageText = title
        alert.informativeText = text
        NSApp.activate()
        _ = alert.runModal()
    }

    private func fail(_ text: S) {
        message(L(.updFailed), L(text), style: .warning)
    }

    // MARK: Download + install

    private func download(_ release: UpdateRelease) {
        guard !isBusy else { return }
        guard let url = release.assetURL, !release.sha256.isEmpty else { return fail(.updNoAsset) }
        let bundle = Bundle.main.bundleURL
        guard UpdateLogic.canReplace(bundle) else { return fail(.updNoWrite) }
        let temp = FileManager.default.temporaryDirectory
            .appendingPathComponent("Owlshot-update-\(ProcessInfo.processInfo.processIdentifier)-\(UUID().uuidString)", isDirectory: true)
        do {
            try FileManager.default.createDirectory(at: temp, withIntermediateDirectories: true)
        } catch {
            return fail(.updTryAgain)
        }
        setBusy(true)
        Toast.shared.show(L(.updSection), L(.updDownloading), accent: Theme.coral)
        let expected = release.assetSize, digest = release.sha256
        URLSession.shared.downloadTask(with: url) { file, response, _ in
            // Runs off the main thread: move, size + SHA-256 check and unzip here; the temp file vanishes after return.
            var app: URL?
            var badChecksum = false
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            if status == 200, let file {
                let zip = temp.appendingPathComponent(UpdateLogic.assetName)
                let size = (try? FileManager.default.attributesOfItem(atPath: file.path)[.size] as? Int) ?? 0
                if (try? FileManager.default.moveItem(at: file, to: zip)) != nil, size > 0, expected == 0 || size == expected {
                    // Corrupted / truncated / swapped download: refused before anything is unpacked.
                    if UpdateLogic.sha256(file: zip) == digest {
                        app = Updater.unzip(zip, into: temp.appendingPathComponent("new", isDirectory: true))
                    } else {
                        badChecksum = true
                    }
                }
            }
            DispatchQueue.main.async {
                MainActor.assumeIsolated {
                    Updater.shared.downloaded(app, temp: temp, bundle: bundle, badChecksum: badChecksum)
                }
            }
        }.resume()
    }

    /// `ditto -x -k` keeps the bundle's permissions and symlinks; returns Owlshot.app when it is a valid bundle of ours.
    nonisolated static func unzip(_ zip: URL, into dir: URL) -> URL? {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
        process.arguments = ["-x", "-k", zip.path, dir.path]
        process.standardOutput = FileHandle.nullDevice
        process.standardError = FileHandle.nullDevice
        do {
            try process.run()
        } catch {
            return nil
        }
        process.waitUntilExit()
        let app = dir.appendingPathComponent("Owlshot.app", isDirectory: true)
        guard process.terminationStatus == 0,
              FileManager.default.isExecutableFile(atPath: app.appendingPathComponent("Contents/MacOS/Owlshot").path),
              let plist = try? Data(contentsOf: app.appendingPathComponent("Contents/Info.plist")),
              let info = try? PropertyListSerialization.propertyList(from: plist, format: nil) as? [String: Any],
              (info["CFBundleIdentifier"] as? String) == (Bundle.main.bundleIdentifier ?? "io.owlshot.Owlshot") else { return nil }
        return app
    }

    private func downloaded(_ app: URL?, temp: URL, bundle: URL, badChecksum: Bool) {
        setBusy(false)
        guard let app else {
            try? FileManager.default.removeItem(at: temp)
            return fail(badChecksum ? .updBadChecksum : .updTryAgain)
        }
        let script = temp.appendingPathComponent("update.sh")
        let text = UpdateLogic.helperScript(pid: ProcessInfo.processInfo.processIdentifier, newApp: app.path,
                                            target: bundle.path, tempDir: temp.path, relaunch: true)
        guard (try? Data(text.utf8).write(to: script)) != nil, UpdateLogic.runScript(at: script) != nil else {
            try? FileManager.default.removeItem(at: temp)
            return fail(.updTryAgain)
        }
        NSApp.terminate(nil)  // the script waits for us, swaps the bundle and relaunches it
    }

    private func setBusy(_ busy: Bool) {
        isBusy = busy
        onStateChange?()
    }
}
