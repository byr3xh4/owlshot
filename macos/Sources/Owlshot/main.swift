import AppKit

// Owlshot entry point. CLI modes run headless and exit; with no arguments the menu bar app starts.
//   --selftest <core|ui|overlay|ocr|video|update|all>   report on stdout; exit 0 pass, 1 fail, 2 usage
//   --make-iconset <dir>                         AppIcon PNGs for `iconutil -c icns` (scripts/build_app.sh)

let arguments = CommandLine.arguments

if let index = arguments.firstIndex(of: "--selftest") {
    let target = index + 1 < arguments.count ? arguments[index + 1] : ""
    let code = MainActor.assumeIsolated { SelfTest.run(target) }
    exit(code)
}

if let index = arguments.firstIndex(of: "--make-iconset") {
    guard index + 1 < arguments.count else {
        print("usage: Owlshot --make-iconset <dir>")
        exit(2)
    }
    do {
        try OwlLogo.writeIconset(to: URL(fileURLWithPath: arguments[index + 1], isDirectory: true))
        exit(0)
    } catch {
        FileHandle.standardError.write(Data("make-iconset failed: \(error)\n".utf8))
        exit(1)
    }
}

MainActor.assumeIsolated {
    let app = NSApplication.shared
    let delegate = AppDelegate()
    app.delegate = delegate
    _ = app.setActivationPolicy(.accessory)
    withExtendedLifetime(delegate) {
        app.run()
    }
}
