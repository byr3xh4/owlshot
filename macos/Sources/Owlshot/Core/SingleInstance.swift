import AppKit

/// One Owlshot per user session. A second launch asks the running one to show its main window, then quits.
@MainActor
enum SingleInstance {
    static let showMainNotification = Notification.Name("io.owlshot.Owlshot.showMain")

    /// Another Owlshot with the same bundle id, if any (never in `--selftest`).
    static func otherInstance() -> NSRunningApplication? {
        guard !AppEnv.headless, let bundleID = Bundle.main.bundleIdentifier else { return nil }
        let me = ProcessInfo.processInfo.processIdentifier
        return NSRunningApplication.runningApplications(withBundleIdentifier: bundleID)
            .first { $0.processIdentifier != me && !$0.isTerminated }
    }

    /// True when another instance was found and told to bring its main window to the front.
    static func handOffToRunningInstance() -> Bool {
        guard otherInstance() != nil else { return false }
        DistributedNotificationCenter.default().postNotificationName(showMainNotification, object: nil,
                                                                     userInfo: nil, deliverImmediately: true)
        return true
    }

    /// The running instance listens for `showMainNotification`.
    static func listen(_ observer: AnyObject, selector: Selector) {
        DistributedNotificationCenter.default().addObserver(observer, selector: selector,
                                                            name: showMainNotification, object: nil)
    }
}
