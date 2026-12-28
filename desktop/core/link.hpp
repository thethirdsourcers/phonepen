#pragma once
#include "crypto.hpp"
#include "model.hpp"
#include <atomic>
#include <semaphore>
#include <set>
#include <thread>

namespace pp {

/// This computer's Wi-Fi and Ethernet addresses, "192.168.1.5", most likely first.
std::vector<std::string> addresses();
std::string base64(std::string_view);
std::optional<std::string> unbase64(std::string_view);

/// The change from one version of the ink to the next, in frames the phone can take: cut some strokes out, add others, show the result.
std::vector<std::string> inkFrames(const Ink& old, const Ink& now, double width);

/// Encrypts one connection. Both sides prove who they are by holding the private half of the key exchanged with the QR code.
/// `ours` is this computer's side; the self-check also plays the phone.
class SecureChannel {
public:
    SecureChannel(std::string bits, bool phoneSide = false);
    /// The 64 bytes both directions' keys are cut from. Nothing if the phone's key is invalid.
    static std::optional<std::string> derive(const crypto::Key& mine, std::string_view phone, std::string_view phoneNonce, std::string_view myNonce);
    std::string seal(std::string_view plain);
    std::optional<std::string> open(std::string_view sealed);
private:
    std::string sendKey, receiveKey;
    uint64_t sent = 0, received = 0;
};

/// Listens for the phone, on the local network only. A phone gets in by scanning the QR code once.
/// A thread waits for the sockets; everything else happens in pump(), on the app's own thread.
class Link {
public:
    /// `post` runs a function on the app's own thread.
    Link(Model&, std::filesystem::path folder, std::function<void(std::function<void()>)> post);
    ~Link();
    void startPairing();
    void stopPairing() { secret.clear(); code.clear(); }
    void forgetPhones();
    bool hasPaired() const { return !paired.empty(); }
    const std::string& pairingCode() const { return code; } // text of the QR code while it is on screen
    uint16_t port() const { return port_; }
    static uint16_t wantedPort();

private:
    using Clock = std::chrono::steady_clock;
    struct Session {
        intptr_t socket = -1;
        std::string in, out, phoneKey, name;
        std::optional<SecureChannel> channel;
        Clock::time_point seen = Clock::now(), pinged = Clock::now();
        bool refused = false, dead = false;
        /// The ink the phone has, once it asked for it. Phones before 1.2.0 don't, and couldn't read it.
        std::optional<Ink> ink;
        double width = 0;
    };
    struct Watch { intptr_t socket; bool write; };

    Model& model;
    std::filesystem::path folder;
    std::function<void(std::function<void()>)> post;
    crypto::Key key;
    std::vector<std::string> paired;
    intptr_t listener = -1;
    uint16_t port_ = 0;
    std::vector<std::unique_ptr<Session>> sessions;
    Session* active = nullptr;
    std::string secret, code; // the secret works once, while the code is on screen
    Clock::time_point secretSince{};
    bool wasNotes = true;
    std::string lastState;
    std::set<std::string> iconsSent; // on this connection
    std::vector<Watch> watch; // handed over to the thread between pumps
    int timeout = 500;
    std::atomic<bool> stopping = false;
    std::binary_semaphore pumped{0};
    std::thread waiter;

    void loadKey();
    void listen();
    void wait();
    void pump();
    void accept();
    void read(Session&);
    bool consume(Session&);
    bool greet(Session&, std::string_view line);
    void received(Session&, const std::string& text);
    void activate(Session&);
    void send(Session&, std::string_view plain);
    void flush(Session&);
    void refuse(Session&, std::string_view reason);
    void drop(Session&);
    void push();
    void syncInk();
    void answer(Session&, std::string_view line);
};

} // namespace pp
