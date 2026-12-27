import CryptoKit
import Foundation
import Network

/// Encrypts one connection. Both sides prove who they are by holding the private half of the key exchanged with the QR code.
struct SecureChannel {
    private let sendKey, receiveKey: SymmetricKey
    private var sent: UInt64 = 0, received: UInt64 = 0

    init(mine: P256.KeyAgreement.PrivateKey, phone: Data, phoneNonce: Data, macNonce: Data) throws {
        let key = try P256.KeyAgreement.PublicKey(x963Representation: phone)
        let mac = mine.publicKey.x963Representation
        let bits = try mine.sharedSecretFromKeyAgreement(with: key)
            .hkdfDerivedSymmetricKey(using: SHA256.self, salt: phoneNonce + macNonce, sharedInfo: Data("phonepen".utf8) + phone + mac, outputByteCount: 64)
            .withUnsafeBytes { Data($0) }
        receiveKey = SymmetricKey(data: bits.prefix(32))
        sendKey = SymmetricKey(data: bits.suffix(32))
    }

    private static func nonce(_ n: UInt64) throws -> AES.GCM.Nonce {
        try AES.GCM.Nonce(data: Data(count: 4) + withUnsafeBytes(of: n.bigEndian) { Data($0) })
    }

    mutating func seal(_ plain: Data) throws -> Data {
        defer { sent += 1 }
        let box = try AES.GCM.seal(plain, using: sendKey, nonce: Self.nonce(sent))
        return box.ciphertext + box.tag
    }

    mutating func open(_ sealed: Data) throws -> Data {
        defer { received += 1 }
        return try AES.GCM.open(.init(nonce: Self.nonce(received), ciphertext: sealed.dropLast(16), tag: sealed.suffix(16)), using: receiveKey)
    }
}

/// One phone's connection: a plain hello each way, then encrypted frames (2-byte length + data).
@MainActor private final class Session {
    let conn: NWConnection
    var channel: SecureChannel?
    var phoneKey = Data(), name = ""
    private var refused = false
    var lastSeen = Date()
    private var buffer = Data()
    private unowned let link: Link

    init(_ conn: NWConnection, link: Link) {
        self.conn = conn
        self.link = link
        conn.start(queue: .main)
        read()
    }

    private func read() {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 65536) { [weak self] data, _, done, error in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.buffer.append(data ?? Data())
                if self.consume(), !done, error == nil { self.read() } else { self.link.drop(self) }
            }
        }
    }

    private func consume() -> Bool {
        if channel == nil {
            guard let end = buffer.firstIndex(of: 10) else { return buffer.count < 512 }
            let line = String(decoding: buffer[..<end], as: UTF8.self)
            buffer = Data(buffer[(end + 1)...])
            guard greet(line) else { return false }
        }
        while buffer.count >= 2 {
            let n = Int(buffer[0]) << 8 | Int(buffer[1])
            guard buffer.count >= 2 + n else { break }
            guard n >= 16, let plain = try? channel!.open(Data(buffer[2..<(2 + n)])) else { return false }
            buffer = Data(buffer[(2 + n)...])
            lastSeen = Date()
            if !refused { link.received(String(decoding: plain, as: UTF8.self), from: self) }
        }
        return true
    }

    private func greet(_ line: String) -> Bool {
        let f = line.split(separator: " ")
        guard f.count == 4, f[0] == "PP2", let key = Data(base64Encoded: String(f[1])), let nonce = Data(base64Encoded: String(f[2])),
              nonce.count == 16, let rawName = Data(base64Encoded: String(f[3])) else { return false }
        let mine = SymmetricKey(size: .bits128).withUnsafeBytes { Data($0) }
        guard let c = try? SecureChannel(mine: link.key, phone: key, phoneNonce: nonce, macNonce: mine) else { return false }
        channel = c
        phoneKey = key
        name = String(String(decoding: rawName, as: UTF8.self).filter { $0.isLetter || $0.isNumber || " -_'()".contains($0) }.prefix(40))
        let macName = Data((Host.current().localizedName ?? "Mac").utf8).base64EncodedString()
        let reply = "PP2 \(link.key.publicKey.x963Representation.base64EncodedString()) \(mine.base64EncodedString()) \(macName)\n"
        conn.send(content: Data(reply.utf8), completion: .contentProcessed { _ in })
        return true
    }

    func send(_ plain: Data, then: @escaping @MainActor () -> Void = {}) {
        // Checked before sealing: a sealed frame that isn't sent would put the two counters out of step.
        guard plain.count <= 65535 - 16, let sealed = try? channel?.seal(plain) else { return }
        conn.send(content: Data([UInt8(sealed.count >> 8), UInt8(sealed.count & 255)]) + sealed,
                  completion: .contentProcessed { _ in MainActor.assumeIsolated { then() } })
    }

    /// Tells the phone why, then hangs up.
    func refuse(_ reason: String) {
        refused = true
        send(Data(#"{"error":"\#(reason)"}"#.utf8)) { [weak self] in if let self { self.link.drop(self) } }
    }
}

/// Listens for the phone, on the local network only. A phone gets in by scanning the QR code once.
@MainActor final class Link {
    let key: P256.KeyAgreement.PrivateKey
    private let model: Model
    private var listener: NWListener?
    private var sessions: [Session] = []
    private var active: Session?
    private var secret: String? // in the QR code; works once, while the code is on screen
    private var lastState: PadState?
    private var iconsSent: Set<String> = [] // on this connection
    private var timer: Timer?
    private var awake: NSObjectProtocol?

    init(model: Model, folder: URL) throws {
        self.model = model
        let file = folder.appendingPathComponent("mac.key")
        if let saved = try? Data(contentsOf: file), let k = try? P256.KeyAgreement.PrivateKey(rawRepresentation: saved) {
            key = k
        } else {
            key = P256.KeyAgreement.PrivateKey()
            guard FileManager.default.createFile(atPath: file.path, contents: key.rawRepresentation, attributes: [.posixPermissions: 0o600])
            else { throw CocoaError(.fileWriteUnknown) }
        }

        let tcp = NWProtocolTCP.Options()
        tcp.noDelay = true
        let params = NWParameters(tls: nil, tcp: tcp)
        params.allowLocalEndpointReuse = true
        params.acceptLocalOnly = true
        let l = try NWListener(using: params, on: 45454)
        l.service = NWListener.Service(type: "_phonepen._tcp")
        l.newConnectionHandler = { [weak self] c in
            MainActor.assumeIsolated {
                guard let self, self.sessions.count < 8 else { return c.cancel() }
                self.sessions.append(Session(c, link: self))
            }
        }
        l.stateUpdateHandler = { s in
            if case .failed(let e) = s { MainActor.assumeIsolated { model.report("Can't listen for the phone: \(e.localizedDescription)") } }
        }
        l.start(queue: .main)
        listener = l
        model.send = { [weak self] in self?.push($0) }
        // Otherwise macOS slows the app down while you draw over other apps.
        awake = ProcessInfo.processInfo.beginActivity(options: .userInitiatedAllowingIdleSystemSleep, reason: "Receiving pen input")
        // Both sides send something at least every 2 seconds, so silence means the other one is gone.
        timer = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                for s in self.sessions { if s.lastSeen.timeIntervalSinceNow < -6 { self.drop(s) } else { s.send(Data()) } }
            }
        }
    }

    private(set) var paired: [String] {
        get { UserDefaults.standard.stringArray(forKey: "pairedPhones") ?? [] }
        set { UserDefaults.standard.set(newValue, forKey: "pairedPhones") }
    }

    func startPairing() {
        let new = SymmetricKey(size: .bits128).withUnsafeBytes { Data($0) }.base64EncodedString()
        secret = new
        let addresses = Self.addresses().joined(separator: ",") // for networks where the phone can't find the Mac by name
        model.pairingCode = "PHONEPEN1|\(key.publicKey.x963Representation.base64EncodedString())|\(new)|\(addresses)"
    }

    func stopPairing() {
        secret = nil
        model.pairingCode = nil
    }

    func forgetPhones() {
        paired = []
        active?.refuse("unpaired")
    }

    /// A frame that decrypts proves the phone holds the key it announced.
    fileprivate func received(_ text: String, from s: Session) {
        let lines = text.split(separator: "\n")
        if s !== active {
            let id = s.phoneKey.base64EncodedString()
            if let secret, let sent = lines.first(where: { $0.hasPrefix("k ") })?.dropFirst(2),
               SHA256.hash(data: Data(sent.utf8)) == SHA256.hash(data: Data(secret.utf8)) { // digests compare in constant time
                if !paired.contains(id) { paired.append(id) }
                stopPairing()
            } else if !paired.contains(id) {
                return s.refuse("unpaired")
            } else if let active, active.phoneKey != s.phoneKey {
                return s.refuse("busy")
            }
            activate(s)
        }
        lines.forEach(model.apply)
    }

    /// One phone at a time. A reconnecting phone replaces its own dead connection.
    private func activate(_ s: Session) {
        let old = active
        active = s
        if let old { drop(old) }
        model.penUp()
        model.phoneName = s.name
        lastState = nil
        iconsSent = []
        push(model.state)
    }

    fileprivate func drop(_ s: Session) {
        s.conn.cancel()
        sessions.removeAll { $0 === s }
        if active === s {
            active = nil
            model.penUp()
            model.hover(nil)
            model.phoneName = nil
        }
    }

    private func push(_ state: PadState) {
        guard let active, state != lastState, let json = try? JSONEncoder().encode(state) else { return }
        lastState = state
        active.send(json)
        for t in state.targets where t.app && iconsSent.insert(t.id).inserted {
            guard let png = Targets.icon(t.id), let json = try? JSONEncoder().encode(["icon": t.id, "png": png.base64EncodedString()]) else { continue }
            active.send(json)
        }
    }

    /// This Mac's Wi-Fi and Ethernet addresses.
    private static func addresses() -> [String] {
        var list: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&list) == 0 else { return [] }
        defer { freeifaddrs(list) }
        return sequence(first: list!, next: \.pointee.ifa_next).compactMap { p in
            let i = p.pointee
            guard let a = i.ifa_addr, a.pointee.sa_family == UInt8(AF_INET), String(cString: i.ifa_name).hasPrefix("en") else { return nil }
            var host = [CChar](repeating: 0, count: Int(NI_MAXHOST))
            guard getnameinfo(a, socklen_t(a.pointee.sa_len), &host, socklen_t(host.count), nil, 0, NI_NUMERICHOST) == 0 else { return nil }
            return String(cString: host)
        }
    }
}
