import AppKit
import Observation

/// Looks for a newer version once a day while the app runs. It only tells: the download is on the website.
@MainActor @Observable final class Updates {
    static let installed = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "0"
    private(set) var available: String?
    private var dismissed = false // until the next start
    private var news: String? // what a check the user asked for found out
    @ObservationIgnored private var timer: Timer?

    func start() {
        Task { await check() }
        timer = Timer.scheduledTimer(withTimeInterval: 24 * 60 * 60, repeats: true) { [weak self] _ in Task { await self?.check() } }
    }

    /// False if the website couldn't be reached.
    @discardableResult func check() async -> Bool {
        struct Versions: Decodable { var latest: String }
        var request = URLRequest(url: URL(string: "https://phonepen.thethirdsourcers.com/version.json")!, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 8)
        request.setValue("PhonePen", forHTTPHeaderField: "User-Agent") // the usual one names the macOS version
        var data = Data()
        do { for try await b in try await URLSession.shared.bytes(for: request).0.prefix(4096) { data.append(b) } } catch { return false }
        guard let v = try? JSONDecoder().decode(Versions.self, from: data) else { return false }
        available = Self.newer(v.latest, than: Self.installed) ? v.latest : nil
        return true
    }

    func checkNow() {
        dismissed = false
        news = nil
        Task { news = await check() ? "You have the newest version, \(Self.installed)." : "Couldn’t check for updates. Is this Mac online?" }
    }

    /// What the window says about it.
    var text: String? { available.map { dismissed ? nil : "PhonePen \($0) is here. You have \(Self.installed)." } ?? news }
    func dismiss() { dismissed = true; news = nil }

    func open() { NSWorkspace.shared.open(URL(string: "https://phonepen.thethirdsourcers.com/#download")!) }

    /// 1.10.0 is newer than 1.9.2. Anything that isn't a version never is.
    static func newer(_ a: String, than b: String) -> Bool {
        let x = a.split(separator: ".", omittingEmptySubsequences: false).map { Int($0) }, y = b.split(separator: ".", omittingEmptySubsequences: false).map { Int($0) }
        guard !x.contains(nil), !y.contains(nil) else { return false }
        for i in 0..<max(x.count, y.count) {
            let p = i < x.count ? x[i]! : 0, q = i < y.count ? y[i]! : 0
            if p != q { return p > q }
        }
        return false
    }
}
