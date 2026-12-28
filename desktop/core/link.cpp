#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "link.hpp"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <nlohmann/json.hpp>

namespace pp {

namespace {

constexpr size_t maxFrame = 65535, maxPlain = maxFrame - 16;

#ifdef _WIN32
void closeSocket(intptr_t s) { closesocket(SOCKET(s)); }
bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
void nonBlocking(intptr_t s) { u_long on = 1; ioctlsocket(SOCKET(s), FIONBIO, &on); }
#define poll WSAPoll
#define SHUT_WR SD_SEND
constexpr int sendFlags = 0;
#else
void closeSocket(intptr_t s) { ::close(int(s)); }
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
void nonBlocking(intptr_t s) { fcntl(int(s), F_SETFL, fcntl(int(s), F_GETFL) | O_NONBLOCK); }
constexpr int sendFlags = MSG_NOSIGNAL;
#endif

struct Network { uint32_t address, mask; bool lan; }; // in host byte order

/// This computer's IPv4 networks. `lan`: real Wi-Fi or Ethernet, not one made by Docker, WSL or a VPN.
std::vector<Network> networks() {
    std::vector<Network> out;
#ifdef _WIN32
    ULONG size = 32 * 1024;
    std::vector<char> memory;
    ULONG result;
    const ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    do {
        memory.resize(size);
        result = GetAdaptersAddresses(AF_INET, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data()), &size);
    } while (result == ERROR_BUFFER_OVERFLOW);
    if (result != NO_ERROR) return out;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        const bool lan = (a->IfType == IF_TYPE_ETHERNET_CSMACD || a->IfType == IF_TYPE_IEEE80211) && a->FirstGatewayAddress;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            const auto ip = ntohl(reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr);
            const int bits = u->OnLinkPrefixLength;
            out.push_back({ip, bits ? ~uint32_t(0) << (32 - bits) : 0, lan});
        }
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list)) return out;
    for (auto* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP)) continue;
        std::error_code e;
        const bool hardware = std::filesystem::exists(std::string("/sys/class/net/") + i->ifa_name + "/device", e);
        out.push_back({ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr), ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_netmask)->sin_addr.s_addr), hardware});
    }
    freeifaddrs(list);
#endif
    return out;
}

bool isLoopback(uint32_t ip) { return ip >> 24 == 127; }

bool isLocal(uint32_t peer) {
    if (isLoopback(peer)) return true;
    for (auto& n : networks()) if ((peer & n.mask) == (n.address & n.mask)) return true;
    return false;
}

std::string nonce(uint64_t n) {
    std::string out(12, 0);
    for (int i = 0; i < 8; i++) out[size_t(11 - i)] = char(n >> (8 * i));
    return out;
}

constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

} // namespace

/// The phone waits up to 2 seconds for each address that doesn't answer, so only likely ones are listed.
std::vector<std::string> addresses() {
    auto all = networks();
    std::erase_if(all, [](auto& n) { return isLoopback(n.address); });
    if (std::any_of(all.begin(), all.end(), [](auto& n) { return n.lan; })) std::erase_if(all, [](auto& n) { return !n.lan; });
    if (all.size() > 4) all.resize(4);
    std::vector<std::string> out;
    for (auto& n : all) {
        out.emplace_back();
        for (int shift : {24, 16, 8, 0}) out.back() += std::to_string(n.address >> shift & 255) + (shift ? "." : "");
    }
    return out;
}

std::string base64(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i += 3) {
        uint32_t v = uint32_t(uint8_t(s[i])) << 16;
        if (i + 1 < s.size()) v |= uint32_t(uint8_t(s[i + 1])) << 8;
        if (i + 2 < s.size()) v |= uint8_t(s[i + 2]);
        out += alphabet[v >> 18];
        out += alphabet[v >> 12 & 63];
        out += i + 1 < s.size() ? alphabet[v >> 6 & 63] : '=';
        out += i + 2 < s.size() ? alphabet[v & 63] : '=';
    }
    return out;
}

std::optional<std::string> unbase64(std::string_view s) {
    if (s.size() % 4) return {};
    size_t pad = 0;
    while (pad < 2 && pad < s.size() && s[s.size() - 1 - pad] == '=') pad++;
    std::string out;
    uint32_t v = 0;
    for (size_t i = 0; i < s.size(); i++) {
        const char* at = i < s.size() - pad ? std::strchr(alphabet, s[i]) : alphabet;
        if (!at || !*at) return {};
        v = v << 6 | uint32_t(at - alphabet);
        if (i % 4 == 3) { out += char(v >> 16); out += char(v >> 8); out += char(v); v = 0; }
    }
    out.resize(out.size() - pad);
    return out;
}

std::vector<std::string> inkFrames(const Ink& old, const Ink& now, double width) {
    using nlohmann::json;
    const size_t most = std::min(old.size(), now.size());
    size_t head = 0, tail = 0; // finished strokes are shared, so the same one has the same address
    while (head < most && old[head] == now[head]) head++;
    while (tail < most - head && old[old.size() - 1 - tail] == now[now.size() - 1 - tail]) tail++;
    std::vector<std::string> out{json{{"ink", "cut"}, {"at", head}, {"drop", old.size() - head - tail}}.dump()};
    for (size_t i = head; i < now.size() - tail; i++) {
        const auto& s = *now[i];
        for (size_t from = 0; from < s.pts.size(); from += 9000) { // a frame holds 64 KB
            const size_t n = std::min<size_t>(9000, s.pts.size() - from);
            const std::string_view raw(reinterpret_cast<const char*>(s.pts.data() + from), n * sizeof(float));
            out.push_back(json{{"ink", "add"}, {"at", i}, {"rgb", s.rgb}, {"highlighter", s.highlighter}, {"pts", base64(raw)}, {"more", from + n < s.pts.size()}}.dump());
        }
    }
    out.push_back(json{{"ink", "show"}, {"width", width}}.dump());
    return out;
}

// SecureChannel

std::optional<std::string> SecureChannel::derive(const crypto::Key& mine, std::string_view phone, std::string_view phoneNonce, std::string_view myNonce) {
    if (phone.size() != 65 || phone[0] != 4) return {};
    const auto shared = crypto::agree(mine, phone);
    if (!shared) return {};
    // HKDF-SHA256, 64 bytes
    const std::string prk = crypto::hmac(std::string(phoneNonce) + std::string(myNonce), *shared);
    const std::string info = "phonepen" + std::string(phone) + mine.pub;
    const std::string first = crypto::hmac(prk, info + '\1');
    return first + crypto::hmac(prk, first + info + '\2');
}

SecureChannel::SecureChannel(std::string bits, bool phoneSide) : sendKey(bits.substr(phoneSide ? 0 : 32, 32)), receiveKey(bits.substr(phoneSide ? 32 : 0, 32)) {}
std::string SecureChannel::seal(std::string_view plain) { return crypto::seal(sendKey, nonce(sent++), plain); }
std::optional<std::string> SecureChannel::open(std::string_view sealed) {
    if (sealed.size() < 16) return {};
    return crypto::open(receiveKey, nonce(received++), sealed);
}

// Link

uint16_t Link::wantedPort() {
    const char* p = std::getenv("PHONEPEN_PORT"); // for tests: the phone only knows 45454
    return p ? uint16_t(std::atoi(p)) : 45454;
}

Link::Link(Model& m, std::filesystem::path f, std::function<void(std::function<void()>)> p) : model(m), folder(std::move(f)), post(std::move(p)) {
#ifdef _WIN32
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    loadKey();
    if (const auto saved = readFile(folder / "paired.txt")) for (auto id : split(*saved, '\n')) paired.emplace_back(id);
    model.changed = [this] { push(); };
    listen();
    if (listener >= 0 && paired.empty()) startPairing();
    waiter = std::thread([this] { wait(); });
}

Link::~Link() {
    stopping = true;
    pumped.release();
    if (waiter.joinable()) waiter.join();
    model.changed = [] {};
    for (auto& s : sessions) closeSocket(s->socket);
    if (listener >= 0) closeSocket(listener);
}

void Link::loadKey() {
    const auto file = folder / "computer.key"; // public then private half
    if (const auto saved = readFile(file); saved && saved->size() == 97) {
        key = {saved->substr(0, 65), saved->substr(65)};
        return;
    }
    key = crypto::newKey();
    const auto problem = writeFile(file, key.pub + key.priv);
    if (!problem.empty()) model.problem = "Phones will have to be paired again next time: " + problem;
}

void Link::listen() {
    const intptr_t s = intptr_t(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    const int on = 1;
#ifdef _WIN32
    setsockopt(SOCKET(s), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof on);
#else
    setsockopt(int(s), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port_ = wantedPort());
    if (s < 0 || ::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) || ::listen(s, 8)) {
        if (s >= 0) closeSocket(s);
        model.problem = "Can't listen for the phone: another program, or another PhonePen, is using port " + std::to_string(port_) + ".";
        return;
    }
    nonBlocking(s);
    listener = s;
    watch = {{s, false}};
}

/// Runs on its own thread and only touches what pump() left for it.
void Link::wait() {
    std::vector<pollfd> fds;
    while (!stopping) {
        fds.clear();
        for (auto& w : watch) {
            pollfd p{};
            p.fd = decltype(p.fd)(w.socket);
            p.events = short(POLLIN | (w.write ? POLLOUT : 0));
            fds.push_back(p);
        }
        if (fds.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(timeout)); // the port is taken, but notes still get saved
        else poll(fds.data(), unsigned(fds.size()), timeout);
        if (stopping) return;
        post([this] { pump(); pumped.release(); });
        pumped.acquire();
    }
}

void Link::pump() {
    if (listener >= 0) accept();
    const auto now = Clock::now();
    for (size_t i = 0; i < sessions.size(); i++) { // activating one can end another, but none are removed until below
        Session& s = *sessions[i];
        if (!s.dead) read(s);
        // Both sides send something at least every 2 seconds, so silence means the other one is gone.
        if (!s.dead && now - s.seen > std::chrono::seconds(6)) drop(s);
        if (!s.dead && !s.refused && s.channel && now - s.pinged > std::chrono::seconds(2)) { s.pinged = now; send(s, ""); }
        if (!s.dead) flush(s);
        if (!s.dead && s.out.size() > 64u << 20) drop(s); // it asks but doesn't read
    }
    if (!secret.empty() && now - secretSince > std::chrono::minutes(5)) { startPairing(); model.refresh(); } // a photo of the code is soon worthless
    std::erase_if(sessions, [](auto& s) { return s->dead; });
    model.tick();
    timeout = model.mode() == Mode::page ? 500 : 100;
    watch.clear();
    if (listener >= 0) watch.push_back({listener, false});
    for (auto& s : sessions) watch.push_back({s->socket, !s->out.empty()});
}

void Link::accept() {
    for (;;) {
        sockaddr_in from{};
        socklen_t size = sizeof from;
        const intptr_t c = intptr_t(::accept(listener, reinterpret_cast<sockaddr*>(&from), &size));
        if (c < 0) return;
        if (!isLocal(ntohl(from.sin_addr.s_addr))) { closeSocket(c); continue; }
        // Strangers holding connections open mustn't keep the real phone out.
        if (std::count_if(sessions.begin(), sessions.end(), [](auto& s) { return !s->dead; }) >= 8)
            drop(**std::find_if(sessions.begin(), sessions.end(), [this](auto& s) { return !s->dead && s.get() != active; }));
        nonBlocking(c);
        const int on = 1;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
        sessions.push_back(std::make_unique<Session>());
        sessions.back()->socket = c;
    }
}

void Link::read(Session& s) {
    char b[65536];
    for (int i = 0; i < 16 && !s.dead; i++) { // others get a turn too
        const auto n = ::recv(s.socket, b, sizeof b, 0);
        if (n < 0 && wouldBlock()) return;
        if (n <= 0) return drop(s);
        s.in.append(b, size_t(n));
        if (!consume(s)) return drop(s);
    }
}

/// False if the other side doesn't follow the protocol.
bool Link::consume(Session& s) {
    size_t used = 0;
    if (!s.channel) {
        const size_t end = s.in.find('\n');
        if (end == std::string::npos) return s.in.size() < 512;
        if (end >= 512 || !greet(s, std::string_view(s.in).substr(0, end))) return false;
        used = end + 1;
    }
    while (s.in.size() - used >= 2 && !s.dead && !s.refused) {
        const size_t n = size_t(uint8_t(s.in[used])) << 8 | uint8_t(s.in[used + 1]);
        if (n < 16) return false;
        if (s.in.size() - used < 2 + n) break;
        const auto plain = s.channel->open(std::string_view(s.in).substr(used + 2, n));
        if (!plain) return false;
        used += 2 + n;
        s.seen = Clock::now();
        received(s, *plain);
    }
    if (s.refused) used = s.in.size(); // nothing it says counts any more, not even as a sign of life
    s.in.erase(0, used);
    return true;
}

bool Link::greet(Session& s, std::string_view line) {
    const auto f = split(line, ' ');
    if (f.size() != 4 || f[0] != "PP2") return false;
    const auto phone = unbase64(f[1]), theirs = unbase64(f[2]), name = unbase64(f[3]);
    if (!phone || !theirs || theirs->size() != 16 || !name) return false;
    const auto mine = crypto::random(16);
    auto bits = SecureChannel::derive(key, *phone, *theirs, mine);
    if (!bits) return false;
    s.channel.emplace(std::move(*bits));
    s.phoneKey = base64(*phone);
    for (char c : *name) if (s.name.size() < 40 && ((c > 0 && std::isalnum(c)) || (c && std::strchr(" -_'()", c)))) s.name += c;
    if (s.name.empty()) s.name = "phone";
    char host[256] = "computer";
    gethostname(host, sizeof host - 1);
    s.out += "PP2 " + base64(key.pub) + " " + base64(mine) + " " + base64(std::string_view(host).substr(0, 60)) + "\n";
    return true;
}

/// A frame that decrypts proves the phone holds the key it announced.
void Link::received(Session& s, const std::string& text) {
    const auto lines = split(text, '\n');
    if (&s != active) {
        const auto k = std::find_if(lines.begin(), lines.end(), [](auto l) { return l.starts_with("k "); });
        const bool known = std::find(paired.begin(), paired.end(), s.phoneKey) != paired.end();
        // comparing digests says nothing about the secret through timing
        if (!secret.empty() && k != lines.end() && crypto::sha256(k->substr(2)) == crypto::sha256(secret)) {
            if (!known) {
                paired.push_back(s.phoneKey);
                std::string all;
                for (auto& id : paired) all += id + "\n";
                if (const auto e = writeFile(folder / "paired.txt", all); !e.empty()) model.problem = "This phone will have to be paired again next time: " + e;
            }
            stopPairing();
        }
        else if (!known) return refuse(s, "unpaired");
        else if (active && active->phoneKey != s.phoneKey) return refuse(s, "busy");
        activate(s);
    }
    for (auto l : lines) {
        if (l == "i") { if (!s.ink) { s.ink.emplace(); syncInk(); } }
        else if (l.starts_with("p ")) answer(s, l);
        else model.apply(l);
    }
}

/// The phone measures the time there and back, and tells us the last one: "p ID MILLISECONDS"
void Link::answer(Session& s, std::string_view line) {
    const auto f = split(line, ' ');
    int n[2];
    if (f.size() != 3) return;
    for (int i = 0; i < 2; i++) {
        const auto word = f[size_t(i) + 1];
        const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), n[i]);
        if (error != std::errc() || end != word.data() + word.size()) return;
    }
    if (n[0] < 0 || n[0] > 9999) return;
    send(s, nlohmann::json{{"pong", n[0]}}.dump());
    if (n[1] > 0) model.showDelay(n[1]);
}

void Link::syncInk() {
    if (!active || !active->ink) return;
    Session& s = *active;
    const Ink now = model.phoneInk();
    const double width = model.phoneWidth();
    if (now == *s.ink && width == s.width) return;
    for (auto& f : inkFrames(*s.ink, now, width)) send(s, f);
    s.ink = now;
    s.width = width;
}

/// One phone at a time. A reconnecting phone replaces its own dead connection.
void Link::activate(Session& s) {
    if (active) drop(*active);
    active = &s;
    model.phone = s.name;
    model.delay = 0;
    lastState.clear();
    iconsSent.clear();
    push();
    model.command("targets"); // also shows the new phone's name
}

void Link::drop(Session& s) {
    if (s.dead) return;
    s.dead = true;
    closeSocket(s.socket);
    if (active != &s) return;
    active = nullptr;
    model.phone.clear();
    model.penUp();
    model.hover({});
    model.command("targets");
}

void Link::send(Session& s, std::string_view plain) {
    // Checked before sealing: a sealed frame that isn't sent would put the two counters out of step.
    if (plain.size() > maxPlain || s.dead || !s.channel) return;
    const auto sealed = s.channel->seal(plain);
    s.out += char(sealed.size() >> 8);
    s.out += char(sealed.size());
    s.out += sealed;
    flush(s);
}

/// Sends what fits; the rest goes when the thread sees room. Never drops the session itself, as callers may still be using it.
void Link::flush(Session& s) {
    while (!s.out.empty()) {
        const auto n = ::send(s.socket, s.out.data(), int(std::min(s.out.size(), size_t(1) << 20)), sendFlags);
        if (n <= 0) { if (!wouldBlock()) s.out.clear(); return; } // reading reports the broken connection
        s.out.erase(0, size_t(n));
    }
    if (s.refused) ::shutdown(s.socket, SHUT_WR); // the phone hangs up once it has read why
}

void Link::refuse(Session& s, std::string_view reason) {
    s.refused = true;
    send(s, "{\"error\":\"" + std::string(reason) + "\"}");
}

void Link::startPairing() {
    secret = base64(crypto::random(16));
    secretSince = Clock::now();
    code = "PHONEPEN1|" + base64(key.pub) + "|" + secret + "|";
    for (auto& a : addresses()) code += (code.back() == '|' ? "" : ",") + a; // for networks where the phone can't find us by name
}

void Link::forgetPhones() {
    paired.clear();
    if (const auto e = writeFile(folder / "paired.txt", ""); !e.empty()) model.problem = "The paired phones couldn't be forgotten: " + e;
    if (!active) return;
    Session& s = *active;
    active = nullptr;
    model.phone.clear();
    model.penUp();
    model.hover({});
    refuse(s, "unpaired");
}

void Link::push() {
    if (wasNotes && model.mode() != Mode::page) stopPairing(); // the window with the code goes away
    wasNotes = model.mode() == Mode::page;
    if (!active) return;
    syncInk();
    auto state = model.state();
    if (state == lastState) return;
    lastState = std::move(state);
    Session& s = *active;
    send(s, lastState);
    for (auto& t : model.targets()) {
        if (!t.app || !iconsSent.insert(t.id).second) continue;
        const auto png = model.icon(t.id);
        if (!png.empty()) send(s, nlohmann::json{{"icon", t.id}, {"png", base64(png)}}.dump());
    }
}

} // namespace pp
