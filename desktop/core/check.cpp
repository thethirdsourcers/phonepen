#include "check.hpp"
#include "app.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>

// The same cases as mac/SelfCheck.swift, plus encryption against values made with Apple's CryptoKit.

#define CHECK(...) do { if (!(__VA_ARGS__)) { std::fprintf(stderr, "selfcheck failed, line %d: %s\n", __LINE__, #__VA_ARGS__); std::exit(1); } } while (0)

namespace pp {

namespace {

struct FakeSystem : System {
    std::vector<Target> list{{"d1", "Screen 1", false}, {"a7", "Editor \"x\" \xFF", true}};
    Place window{Place::at, {10, 20, 800, 600}};
    Rect overlay{};
    std::vector<MouseEvent> events;
    Point at;
    std::vector<Target> targets() override { return list; }
    std::string displayUnderCursor() override { return "d1"; }
    Rect mainDisplay() override { return {0, 0, 1920, 1080}; }
    Place place(const std::string& id) override { return id == "d1" ? Place{Place::at, mainDisplay()} : id == "a7" ? window : Place{}; }
    void bringForward(const std::string&) override {}
    std::string icon(const std::string&) override { return ""; }
    void modeChanged(Mode) override {}
    void showOverlay(Rect r) override { overlay = r; }
    void hideOverlay() override { overlay = {}; }
    void redraw(bool) override {}
    std::string mouseProblem() override { return ""; }
    void mouse(MouseEvent e, Point p, bool, double) override { events.push_back(e); at = p; }
};

std::string unhex(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i += 2) out += char(std::strtol(std::string(s.substr(i, 2)).c_str(), nullptr, 16));
    return out;
}

void checkModel(const std::filesystem::path& folder) {
    FakeSystem sys;
    auto run = [](Model& m, std::initializer_list<const char*> lines) { for (auto l : lines) m.apply(l); };
    {
        Model m(sys, folder);
        run(m, {"m 1 1 1", "s 2000 1000", "d 100 100 0.5 0", "m 300 100 0.5", "m 1 2", "m nan 1 1", "m inf 1 1", "m 0x1 1 1", "m 1 1e9 1", "m 1 1 1x", "junk", "", "c", "c color 9", "c rgb 12345", "c rgb -12345", "c rgb 12345G", "c rgb", "u"});
        CHECK(m.page().size == Size{2000, 1000});
        CHECK(m.page().ink.size() == 1 && m.page().ink[0]->pts.size() == 6);

        run(m, {"c tool highlighter", "d 0 500 1 0", "m 900 500 1", "u", "d 200 120 1 1", "u"}); // pen button erases the first stroke
        CHECK(m.page().ink.size() == 1 && m.page().ink[0]->highlighter);
        run(m, {"c undo"});
        CHECK(m.page().ink.size() == 2 && m.canRedo());
        run(m, {"c redo", "c undo", "c undo", "c undo"});
        CHECK(m.page().ink.empty() && !m.canUndo());
        run(m, {"c redo", "c clear", "c undo"});
        CHECK(m.page().ink.size() == 1);

        run(m, {"c next", "c next"}); // adds one page, then stops: it's still blank
        CHECK(m.pages().size() == 2 && m.current() == 1 && !m.canNext());
        run(m, {"s 1000 1000", "c prev", "d 500 500 1 0", "u"}); // a page keeps its proportions on another phone
        CHECK(m.page().ink.back()->pts[0] == 1000 && m.page().ink.back()->pts[1] == 500);

        const auto before = m.page().ink.size();
        run(m, {"c mode screen", "d 500 500 1 0", "u"}); // screen drawings never touch the page
        CHECK(m.target() == "d1" && m.overlayInk().size() == 1 && sys.overlay.w == 1920);
        run(m, {"c clear", "c mode screen a7"});
        CHECK(m.target() == "a7" && sys.overlay.x == 10 && m.overlayInk().empty());
        sys.window.rect.x = 50;
        m.tick();
        CHECK(sys.overlay.x == 50); // follows its window
        sys.window.kind = Place::hidden;
        m.tick();
        CHECK(sys.overlay.w == 0);
        sys.window.kind = Place::gone;
        sys.list.pop_back();
        m.tick();
        CHECK(m.mode() == Mode::screen && m.target() == "d1" && sys.overlay.w == 1920);
        run(m, {"c mode page"});
        CHECK(m.page().ink.size() == before && sys.overlay.w == 0);

        run(m, {"c mode mouse d1", "s 1920 1080", "d 100 100 1 0", "m 102 101 1"}); // a wobble stays a click
        CHECK(sys.events == std::vector{MouseEvent::down} && std::lround(sys.at.x) == 100);
        run(m, {"m 200 200 1"});
        m.penUp(); // what losing the phone does
        CHECK(sys.events.back() == MouseEvent::up && sys.events.size() == 3 && std::lround(sys.at.x) == 200);
        run(m, {"c mode page"});

        run(m, {"c tool pen", "c size 0"});
        const auto thin = m.state();
        run(m, {"c size 99"});
        CHECK(m.size() == 10 && m.state() != thin);
        run(m, {"c tool eraser", "c size 1", "c tool pen"});
        CHECK(m.size() == 10); // each tool keeps its own size
        m.saveNow();
    }
    CHECK(pdf(Model(sys, folder).pages()).starts_with("%PDF"));
    {
        Model again(sys, folder);
        CHECK(again.pages().size() == 2 && again.page().ink.size() == 2 && again.problem.empty());
        CHECK(again.page().ink.back()->pts[0] == 1000);
    }
    { std::ofstream(folder / "notes.json") << "broken"; }
    CHECK(!Model(sys, folder).problem.empty());
    bool kept = false;
    for (auto& f : std::filesystem::directory_iterator(folder)) kept |= f.path().filename().string().starts_with("notes-unreadable");
    CHECK(kept);
}

void checkInk() {
    Ink ink;
    for (int n = 0; n < 6; n++) {
        auto s = std::make_shared<Stroke>(Stroke{n, n == 2, {}});
        for (int i = 0; i < (n == 3 ? 10'000 : 4); i++) s->add({double(i % 900), n * 10.0}, 4);
        ink.push_back(s);
    }
    const auto part = [&](std::initializer_list<int> which) { Ink out; for (int i : which) out.push_back(ink[size_t(i)]); return out; };
    for (auto& [old, now] : std::vector<std::pair<Ink, Ink>>{{{}, ink}, {ink, {}}, {ink, ink}, {ink, part({0, 4})}, {part({1, 5}), ink}, {part({0, 1, 2}), part({2, 3, 4, 5})}}) {
        std::vector<std::vector<float>> got;
        for (auto& s : old) got.push_back(s->pts);
        std::string raw;
        for (auto& f : inkFrames(old, now, 900)) {
            CHECK(f.size() <= 65535 - 16);
            const auto j = nlohmann::json::parse(f);
            if (j["ink"] == "cut") got.erase(got.begin() + j["at"].get<int>(), got.begin() + j["at"].get<int>() + j["drop"].get<int>());
            if (j["ink"] != "add") continue;
            raw += *unbase64(j["pts"].get<std::string>());
            if (j["more"]) continue;
            std::vector<float> pts(raw.size() / sizeof(float));
            std::memcpy(pts.data(), raw.data(), raw.size());
            got.insert(got.begin() + j["at"].get<int>(), pts);
            raw.clear();
        }
        CHECK(got.size() == now.size());
        for (size_t i = 0; i < got.size(); i++) CHECK(got[i] == now[i]->pts);
    }
    CHECK(newer("1.10.0", "1.9.2") && newer("2.0", "1.9.9") && !newer("1.2.0", "1.2.0") && !newer("1.1.9", "1.2.0") && !newer("new", "1.0.0") && !newer("", "1.0.0"));
}

void checkLink() {
    const crypto::Key mine{
        unhex("04515c3d6eb9e396b904d3feca7f54fdcd0cc1e997bf375dca515ad0a6c3b4035f4536be3a50f318fbf9a5475902a221502bef0d57e08c53b2cc0a56f17d9f9354"),
        unhex("0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20")};
    const auto phone = unhex("041f140146bfb1b251f84f4ddbe0d4cdcfd77afd984a9520e35794021f8312bb9eec995a08b1fa7704df3dcc0b50a9665263fb7711f95f9f8a449c5096e47c892b");
    CHECK(crypto::agree(mine, phone) == unhex("4fe243908f378aa1c2a69538822e6ed908c3225d8692575507c649901245150a"));
    const auto bits = SecureChannel::derive(mine, phone, unhex("000102030405060708090a0b0c0d0e0f"), unhex("101112131415161718191a1b1c1d1e1f"));
    CHECK(bits == unhex("e8a18fdd3f8f3e5bfa03f971d53856b84434b7ef7c4c6e0ffe4ec57690da39b715c4117b8b73d84a0b00f936fe69856dfb81c98857d4b6c952d3e4ebf41d4b67"));
    SecureChannel c(*bits), other(*bits, true);
    CHECK(c.open(unhex("10d8dbdd49d1e3acf85ecce17b226e8b43c3e23a9dd32f898c1ebfc1a82ce10e5fcbccd9")) == "k secret\ns 2000 1000");
    CHECK(c.open(unhex("427a2bcff72db27775e943e9ba6af3c1")) == "");
    const auto first = c.seal("{\"tool\":\"pen\"}");
    CHECK(first == unhex("eef5cf3e60983e017a862ce9f94fcefb875fb1b42806f5dc929cfba4f687"));
    CHECK(c.seal("") == unhex("ee3bb17db1ff4fbac1c8ba94df04f511"));
    CHECK(!c.open(first)); // our own frame can't be played back to us
    auto damaged = first;
    damaged[3] ^= 1;
    CHECK(!SecureChannel(*bits, true).open(damaged) && other.open(first));

    auto off = phone;
    off[64] ^= 1;
    CHECK(!SecureChannel::derive(mine, off, "", "") && !SecureChannel::derive(mine, "short", "", "")); // not a point on the curve
    const auto a = crypto::newKey(), b = crypto::newKey();
    CHECK(a.pub.size() == 65 && a.priv.size() == 32 && a.pub != b.pub && crypto::agree(a, b.pub) == crypto::agree(b, a.pub));
    for (auto s : {"", "a", "ab", "abc", "\xff\x01"}) CHECK(unbase64(base64(s)) == std::string(s));
    CHECK(!unbase64("a") && !unbase64("a*==") && !unbase64("===="));
}

} // namespace

void selfCheck() {
    const auto folder = std::filesystem::temp_directory_path() / ("phonepen-check-" + std::to_string(uint8_t(crypto::random(1)[0])) + std::to_string(uint8_t(crypto::random(1)[0])));
    std::filesystem::remove_all(folder);
    checkLink();
    checkInk();
    checkModel(folder);
    std::filesystem::remove_all(folder);
    std::puts("selfcheck ok");
}

} // namespace pp
