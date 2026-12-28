#include "model.hpp"
#include "crypto.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <ctime>
#include <fstream>
#include <nlohmann/json.hpp>

using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace pp {

namespace {


template <class E, size_t N> E named(std::string_view s, const char* const (&names)[N], E otherwise) {
    for (size_t i = 0; i < N; i++) if (s == names[i]) return E(i);
    return otherwise;
}

/// The whole text has to be a number: "nan", "inf" and hex are refused by the range check or here.
std::optional<double> number(std::string_view s) {
    double v = 0;
    auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (error != std::errc() || end != s.data() + s.size() || !(std::abs(v) <= 20'000)) return {};
    return v;
}

std::optional<int> whole(std::string_view s) {
    int v = 0;
    auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (error != std::errc() || end != s.data() + s.size()) return {};
    return v;
}

std::string uuid() {
    static const char hex[] = "0123456789ABCDEF";
    std::string raw = crypto::random(16), out;
    raw[6] = char((raw[6] & 0x0F) | 0x40);
    raw[8] = char((raw[8] & 0x3F) | 0x80);
    for (size_t i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
        out += hex[uint8_t(raw[i]) >> 4];
        out += hex[uint8_t(raw[i]) & 15];
    }
    return out;
}

/// The same file as PhonePen for Mac writes, so notes can be moved between computers.
std::string encode(const std::vector<Page>& pages, size_t current) {
    std::string out = "{\"current\":" + std::to_string(current) + ",\"pages\":[";
    auto list = [&](std::initializer_list<double> v) { for (double d : v) { appendNumber(out, float(d)); out += ','; } out.pop_back(); };
    for (auto& p : pages) {
        if (&p != &pages[0]) out += ',';
        out += "{\"id\":\"" + p.id + "\",\"paper\":\"" + paperNames[int(p.paper)] + "\",\"size\":[";
        list({p.size.w, p.size.h});
        out += "],\"strokes\":[";
        for (auto& s : p.ink) {
            if (&s != &p.ink[0]) out += ',';
            out += "{\"rgb\":" + std::to_string(s->rgb) + ",\"highlighter\":" + (s->highlighter ? "true" : "false") + ",\"bounds\":[[";
            list({s->left, s->top});
            out += "],[";
            list({s->right - s->left, s->bottom - s->top});
            out += "]],\"pts\":[";
            for (float v : s->pts) { appendNumber(out, v); out += ','; }
            out.back() = ']';
            out += '}';
        }
        out += "]}";
    }
    return out + "]}";
}

/// Throws if the file isn't a notebook.
std::pair<std::vector<Page>, size_t> decode(const std::string& text) {
    const json book = json::parse(text);
    std::vector<Page> pages;
    for (auto& p : book.at("pages")) {
        Page page{p.at("id").get<std::string>(), {p.at("size").at(0), p.at("size").at(1)}, named(p.at("paper").get<std::string>(), paperNames, Paper::plain), {}};
        if (!(page.size.w >= 1 && page.size.h >= 1)) throw std::runtime_error("page size");
        if (page.id.find_first_not_of("0123456789ABCDEFabcdef-") != std::string::npos) throw std::runtime_error("page id");
        for (auto& s : p.at("strokes")) {
            Stroke stroke{s.at("rgb"), s.at("highlighter"), {}};
            const auto pts = s.at("pts").get<std::vector<float>>();
            if (pts.empty() || pts.size() % 3) throw std::runtime_error("stroke");
            for (size_t i = 0; i < pts.size(); i += 3) stroke.add({pts[i], pts[i + 1]}, pts[i + 2]);
            page.ink.push_back(std::make_shared<Stroke>(std::move(stroke)));
        }
        pages.push_back(std::move(page));
    }
    return {std::move(pages), size_t(std::max(book.at("current").get<int>(), 0))};
}

} // namespace

std::vector<std::string_view> split(std::string_view s, char by) {
    std::vector<std::string_view> out;
    while (!s.empty()) {
        const size_t end = std::min(s.find(by), s.size());
        if (end) out.push_back(s.substr(0, end));
        s.remove_prefix(std::min(end + 1, s.size()));
    }
    return out;
}

std::string writeFile(const std::filesystem::path& path, std::string_view data) {
    auto part = path;
    part += ".part";
    std::error_code e;
    {
        std::ofstream f(part, std::ios::binary | std::ios::trunc);
        f.write(data.data(), std::streamsize(data.size()));
        f.close();
        if (!f) { std::filesystem::remove(part, e); return "the disk may be full, or the folder can't be written to."; }
    }
    std::filesystem::rename(part, path, e);
    return e ? e.message() : "";
}

std::optional<std::string> readFile(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::string s{std::istreambuf_iterator<char>(f), {}};
    if (f.bad()) return {};
    return s;
}

// Pointer

Point Pointer::global(Point u) const {
    return {area.x + std::min(u.x * area.w, area.w - 1), area.y + std::min(u.y * area.h, area.h - 1)};
}
void Pointer::move(Point unit) { system.mouse(MouseEvent::move, last = global(unit), false, 0); }
void Pointer::down(Point unit, bool right, double pressure) {
    Point p = global(unit);
    const auto now = Clock::now();
    // A second tap close by lands on the same spot: systems only count a double click within a few pixels.
    if (now - clickTime < std::chrono::milliseconds(500) && std::hypot(p.x - clickAt.x, p.y - clickAt.y) < 12) p = clickAt;
    clickAt = p;
    clickTime = now;
    pressed = Pressed{right, p, false};
    system.mouse(MouseEvent::down, last = p, right, pressure);
}
void Pointer::drag(Point unit, double pressure) {
    if (!pressed) return;
    const Point p = global(unit);
    // A pen tap always wobbles a little: stay a click until it has clearly moved.
    if (!pressed->dragging && std::hypot(p.x - pressed->at.x, p.y - pressed->at.y) <= 4) return;
    pressed->dragging = true;
    system.mouse(MouseEvent::drag, last = p, pressed->right, pressure);
}
void Pointer::up() {
    if (!pressed) return;
    const bool right = pressed->right;
    pressed.reset();
    system.mouse(MouseEvent::up, last, right, 0);
}

// Model

Model::Model(System& s, std::filesystem::path folder) : system(s), pointer(s), file(folder / "notes.json") {
    load(folder);
    if (pages_.empty()) pages_ = {Page{uuid(), pad_}};
    current_ = std::min(current_, pages_.size() - 1);
}

void Model::load(const std::filesystem::path& folder) {
    std::error_code e;
    std::filesystem::create_directories(folder, e);
    if (e) { problem = "Notes can't be saved: " + e.message(); return; }
    std::filesystem::permissions(folder, std::filesystem::perms::owner_all, e);
    if (!std::filesystem::exists(file, e)) return;
    try {
        const auto text = readFile(file);
        if (!text) throw std::runtime_error("unreadable");
        std::tie(pages_, current_) = decode(*text);
    } catch (const std::exception&) {
        // Never save over notes we couldn't read.
        pages_.clear();
        const auto name = "notes-unreadable-" + std::to_string(std::time(nullptr)) + ".json";
        std::filesystem::rename(file, folder / name, e);
        problem = e ? "Your saved notes couldn't be read, and new ones won't be saved." : "Your saved notes couldn't be read. They were kept as " + name + ".";
        if (e) file.clear();
    }
}

void Model::apply(std::string_view line) {
    const auto f = split(line, ' ');
    if (f.empty()) return;
    if (f[0] == "c") return command({f.begin() + 1, f.end()});
    if (f[0].size() != 1 || f.size() > 5) return;
    double n[4];
    for (size_t i = 1; i < f.size(); i++) {
        const auto v = number(f[i]);
        if (!v) return;
        n[i - 1] = *v;
    }
    const size_t count = f.size() - 1;
    switch (f[0][0]) {
    case 's': if (count == 2 && n[0] >= 100 && n[1] >= 100) setPad({n[0], n[1]}); break;
    case 'd': if (count == 4) penDown(at(n[0], n[1]), n[2], n[3] == 1); break;
    case 'm': if (count == 3) penMove(at(n[0], n[1]), n[2]); break;
    case 'u': if (count == 0) penUp(); break;
    case 'h': if (count == 2) hover(at(n[0], n[1])); else if (count == 0) hover({}); break;
    }
}

void Model::command(std::string_view line) { command(split(line, ' ')); }

void Model::command(const std::vector<std::string_view>& a) {
    penUp();
    if (a.empty()) return;
    const auto what = a[0], arg = a.size() > 1 ? a[1] : std::string_view();
    if (what == "tool") tool_ = named(arg, toolNames, tool_);
    else if (what == "color") {
        const auto i = whole(arg);
        if (!i || *i < 0 || *i > 4) return;
        if (tool_ == Tool::highlighter) highlighterColor_ = *i; else { penColor_ = *i; tool_ = Tool::pen; }
    }
    else if (what == "rgb") {
        int v = 0;
        const auto [end, error] = std::from_chars(arg.data(), arg.data() + arg.size(), v, 16);
        if (arg.size() != 6 || error != std::errc() || end != arg.data() + arg.size() || v < 0) return;
        if (tool_ == Tool::highlighter) { highlighterColors_[4] = v; highlighterColor_ = 4; } else { penColors_[4] = v; penColor_ = 4; tool_ = Tool::pen; }
    }
    else if (what == "size") sizes_[int(tool_)] = std::clamp(whole(arg).value_or(size()), 0, 10);
    else if (what == "mode") setMode(named(arg, modeNames, mode_), a.size() > 2 ? a[2] : std::string_view());
    else if (what == "targets") refreshTargets();
    else if (what == "undo") swapHistory(undo_, redo_);
    else if (what == "redo") swapHistory(redo_, undo_);
    else if (what == "clear") { if (mode_ != Mode::mouse && !ink().empty()) { remember(ink()); ink().clear(); } }
    else if (what == "prev") { if (canPrev()) current_--; }
    else if (what == "next") { if (canNext()) { if (current_ + 1 == pages_.size()) pages_.push_back(blankPage()); current_++; } }
    else if (what == "new") { if (mode_ == Mode::page) { pages_.insert(pages_.begin() + ptrdiff_t(current_) + 1, blankPage()); current_++; } }
    else if (what == "delete") {
        if (mode_ != Mode::page || (!arg.empty() && arg != page().id)) return; // the phone may have turned the page since it was confirmed
        undo_.erase(page().id);
        redo_.erase(page().id);
        Page blank = blankPage();
        pages_.erase(pages_.begin() + ptrdiff_t(current_));
        if (pages_.empty()) pages_.push_back(std::move(blank));
        current_ = std::min(current_, pages_.size() - 1);
    }
    else if (what == "paper") pages_[current_].paper = named(arg, paperNames, page().paper);
    else return;
    didChange();
}

void Model::setPad(Size s) {
    bool stale = false;
    for (auto& p : pages_) stale |= p.ink.empty() && p.size != s;
    if (s == pad_ && !stale) return;
    pad_ = s;
    for (auto& p : pages_) if (p.ink.empty()) p.size = s;
    didChange();
}

/// Phone pixels to page units. The page sits centred on the pad with its own proportions, so circles stay circles.
Point Model::at(double x, double y) const {
    const Size s = surface();
    const double k = std::min(pad_.w / s.w, pad_.h / s.h);
    return {std::clamp((x - (pad_.w - s.w * k) / 2) / k, 0.0, s.w), std::clamp((y - (pad_.h - s.h * k) / 2) / k, 0.0, s.h)};
}

void Model::penDown(Point p, double pressure, bool button) {
    penUp();
    hover({});
    if (mode_ == Mode::mouse) return pointer.down(unit(p), button, pressure);
    if (tool_ == Tool::eraser || button) {
        erasing_ = Erasing{p, ink()};
        eraseTo(p);
    } else {
        live_ = Stroke{inkRGB(), tool_ == Tool::highlighter, {}};
        penMove(p, pressure);
    }
}

void Model::penMove(Point p, double pressure) {
    if (mode_ == Mode::mouse) return pointer.drag(unit(p), pressure);
    if (erasing_) return eraseTo(p);
    if (!live_) return;
    // The lift-off sample has no pressure; keep the last width so the stroke doesn't end in a spike.
    live_->add(p, pressure <= 0 && !live_->pts.empty() ? live_->pts.back() : inkWidth(pressure));
    redraw();
}

/// Also called when the phone disappears mid-stroke, so ink is kept and a mouse button never stays down.
void Model::penUp() {
    pointer.up();
    if (live_) {
        remember(ink());
        ink().push_back(std::make_shared<Stroke>(std::move(*live_)));
        live_.reset();
        didChange();
    }
    if (erasing_) {
        const Ink before = std::move(erasing_->before);
        erasing_.reset();
        hover({});
        if (before.size() != ink().size()) { remember(before); didChange(); }
    }
}

void Model::eraseTo(Point p) {
    const Point from = std::exchange(erasing_->last, p);
    const double r = eraserRadius();
    const int steps = std::max(int(std::hypot(p.x - from.x, p.y - from.y) / r), 1);
    const auto gone = std::erase_if(ink(), [&](auto& s) {
        for (int i = 1; i <= steps; i++) {
            const double t = double(i) / steps;
            if (s->touches({from.x + (p.x - from.x) * t, from.y + (p.y - from.y) * t}, r)) return true;
        }
        return false;
    });
    dot_ = Dot{p, r * 2, {}};
    redraw();
    if (gone) changed();
}

void Model::hover(std::optional<Point> p) {
    if (mode_ == Mode::mouse) { if (p) pointer.move(unit(*p)); return; }
    if (!p && !dot_) return;
    dot_.reset();
    if (p) dot_ = Dot{*p, toolWidth(), tool_ == Tool::eraser ? std::nullopt : std::optional(inkRGB())};
    redraw();
}

double Model::inkWidth(double pressure) const {
    // Each step is the same relative change, so thin sizes are as easy to pick as thick ones.
    return tool_ == Tool::highlighter ? 24 * std::pow(1.2, size()) : (3 + 14 * std::clamp(pressure, 0.0, 1.0)) * 0.4 * std::pow(1.35, size());
}
double Model::eraserRadius() const { return 10 * std::pow(1.25, size()); }
Page Model::blankPage() const { return {uuid(), pad_, page().paper, {}}; }

void Model::setMode(Mode m, std::string_view wanted) {
    refreshTargets();
    std::string to;
    if (m != Mode::page) {
        for (auto& t : targets_) if (t.id == wanted) to = t.id;
        if (to.empty()) to = system.displayUnderCursor();
    }
    if (m == mode_ && to == target_) return;
    hover({});
    if (overlayShown_) system.hideOverlay();
    overlayShown_ = false;
    overlayInk_.clear();
    undo_.erase("overlay");
    redo_.erase("overlay");
    mode_ = m;
    target_ = to;
    if (m != Mode::page) {
        // Until the window shows up, use the main display's shape.
        const Place p = system.place(to);
        place_ = p.kind == Place::at ? p.rect : system.mainDisplay();
        // Units match the phone's pixels, so ink is as thick as on a page.
        unitsPerPixel_ = std::min(pad_.w / place_.w, pad_.h / place_.h);
        overlaySize_ = {place_.w * unitsPerPixel_, place_.h * unitsPerPixel_};
        pointer.area = place_;
        if (m == Mode::mouse) if (auto why = system.mouseProblem(); !why.empty()) problem = why;
    }
    system.modeChanged(m);
    system.bringForward(to);
    track();
}

/// Keeps the ink on its window as it moves, and out of sight while another one is in front.
void Model::track() {
    if (mode_ == Mode::page) return;
    const Place p = system.place(target_);
    if (p.kind == Place::gone) return command(std::string("mode ") + modeNames[int(mode_)]); // closed or unplugged: fall back to a display
    if (p.kind == Place::hidden) {
        if (overlayShown_) system.hideOverlay();
        overlayShown_ = false;
        return;
    }
    const bool moved = p.rect != place_, resized = p.rect.w != place_.w || p.rect.h != place_.h;
    place_ = pointer.area = p.rect;
    if (mode_ == Mode::screen && (moved || !overlayShown_)) { system.showOverlay(p.rect); overlayShown_ = true; }
    if (resized) {
        overlaySize_ = {place_.w * unitsPerPixel_, place_.h * unitsPerPixel_};
        redraw();
        changed();
    }
}

void Model::remember(Ink before) {
    auto& u = undo_[surfaceID()];
    u.push_back(std::move(before));
    if (u.size() > 100) u.erase(u.begin());
    redo_.erase(surfaceID());
}

void Model::swapHistory(History& from, History& to) {
    if (mode_ == Mode::mouse || !has(from)) return;
    auto& stack = from[surfaceID()];
    to[surfaceID()].push_back(std::exchange(ink(), std::move(stack.back())));
    stack.pop_back();
}

std::string Model::state() const {
    json colors = json::array(), list = json::array();
    for (int c : palette()) {
        char b[12];
        std::snprintf(b, sizeof b, "%06X", unsigned(c));
        colors.push_back(b);
    }
    for (auto& t : targets_) list.push_back({{"id", t.id}, {"name", t.name}, {"app", t.app}});
    const json s = {{"tool", toolNames[int(tool_)]}, {"mode", modeNames[int(mode_)]}, {"colors", colors}, {"color", colorIndex()}, {"size", size()},
                    {"width", toolWidth()}, {"undo", canUndo()}, {"redo", canRedo()}, {"prev", canPrev()}, {"next", canNext()},
                    {"aspect", surface().w / surface().h}, {"targets", list}, {"target", target_}};
    return s.dump(-1, ' ', false, json::error_handler_t::replace); // window names can hold anything
}

void Model::didChange() {
    redraw();
    if (mode_ == Mode::screen) system.redraw(false); // its buttons show the same state
    changed();
    // shortcut: rewrites the whole notebook a second after a change, use one file per page if it reaches tens of MB
    if (!saveAt_) saveAt_ = Clock::now() + std::chrono::seconds(1);
}

void Model::tick() {
    track();
    if (saving_.valid()) {
        if (saving_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        if (auto e = saving_.get(); !e.empty()) { problem = "Notes can't be saved: " + e; system.redraw(false); }
    }
    if (!saveAt_ || Clock::now() < *saveAt_ || file.empty()) return;
    saveAt_.reset();
    saving_ = std::async(std::launch::async, [pages = pages_, current = current_, file = file] { return writeFile(file, encode(pages, current)); });
}

void Model::saveNow() {
    penUp();
    if (saving_.valid()) saving_.wait();
    if (saveAt_ && !file.empty()) writeFile(file, encode(pages_, current_));
    saveAt_.reset();
}

} // namespace pp
