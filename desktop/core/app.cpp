#include "app.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <nlohmann/json.hpp>
#include <qrcodegen.hpp>

namespace pp {

namespace {

/// Icons are lines on a 24 x 24 grid: "x,y x,y; x,y ..."
namespace icon {
constexpr char pen[] = "4,20 5.5,14.5 15.5,4.5 19.5,8.5 9.5,18.5 4,20; 13,7 17,11";
constexpr char highlighter[] = "9,13 16.5,4 21,8 12.5,16 9,13; 9,13 7,17.5 10,17.5 12.5,16; 3,21 15,21";
constexpr char eraser[] = "8,19 3.5,14.5 13.5,4.5 20,11 12,19 8,19; 8.5,9.5 15,16; 12,19 20,19";
constexpr char undo[] = "8,4.5 3.5,9 8,13.5; 3.5,9 14,9 17.5,10.3 19.5,13.8 17.5,17.4 14,18.7 9,18.7";
constexpr char redo[] = "16,4.5 20.5,9 16,13.5; 20.5,9 10,9 6.5,10.3 4.5,13.8 6.5,17.4 10,18.7 15,18.7";
constexpr char clear[] = "6,6 18,18; 18,6 6,18";
constexpr char prev[] = "14.5,5.5 8,12 14.5,18.5";
constexpr char next[] = "9.5,5.5 16,12 9.5,18.5";
constexpr char add[] = "12,5 12,19; 5,12 19,12";
constexpr char paper[] = "4,4 20,4 20,20 4,20 4,4; 4,9.3 20,9.3; 4,14.6 20,14.6; 9.3,4 9.3,20; 14.6,4 14.6,20";
constexpr char copy[] = "8,8 20,8 20,20 8,20 8,8; 16,8 16,4 4,4 4,16 8,16";
constexpr char share[] = "12,15 12,3.5; 8,7.5 12,3.5 16,7.5; 8,11 5,11 5,20.5 19,20.5 19,11 16,11";
constexpr char bin[] = "4.5,7 19.5,7; 6.5,7 7.5,20 16.5,20 17.5,7; 9.5,7 9.5,4 14.5,4 14.5,7";
constexpr char info[] = "12,11 12,17; 12,7.5 12,7.6; 21,12 19.8,16.5 16.5,19.8 12,21 7.5,19.8 4.2,16.5 3,12 4.2,7.5 7.5,4.2 12,3 16.5,4.2 19.8,7.5 21,12";
constexpr char page[] = "5,3.5 19,3.5 19,20.5 5,20.5 5,3.5; 8.5,8.5 15.5,8.5; 8.5,12 15.5,12; 8.5,15.5 12.5,15.5";
constexpr char screen[] = "3,4.5 21,4.5 21,16 3,16 3,4.5; 12,16 12,20; 8,20 16,20";
constexpr char cursor[] = "6,3.5 6,17.5 9.8,14 12.5,20 15,19 12.3,13 17.5,13 6,3.5";
}

double decimal(std::string_view s) {
    double v = 0;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

void drawIcon(Painter& g, const char* lines, Rect r, Color c) {
    const double k = r.w / 24;
    for (auto part : split(lines, ';')) {
        std::vector<Point> p;
        for (auto xy : split(part, ' ')) {
            const auto v = split(xy, ',');
            p.push_back({r.x + decimal(v[0]) * k, r.y + decimal(v[1]) * k});
        }
        g.line(p.data(), p.size(), 1.7 * k, c);
    }
}

constexpr const char* modeTitles[] = {"Notes", "Draw on Screen", "Mouse"};
constexpr const char* modeIcons[] = {icon::page, icon::screen, icon::cursor};
constexpr double topHeight = 52, toolHeight = 74;

std::string capital(std::string s) { s[0] = char(s[0] - 32); return s; }

} // namespace

App::App(Desktop& d, const std::filesystem::path& folder)
    : model(d, folder), link(model, folder, [this, &d](auto f) {
        d.post([this, f = std::move(f)] { // at least twice a second
            f();
            if (std::chrono::steady_clock::now() >= nextCheck) checkForUpdates(false);
        });
    }), desktop(d) {}

App::~App() {
    stopping = true;
    if (checker.joinable()) checker.join();
}

bool newer(std::string_view a, std::string_view b) {
    int v[2][3] = {};
    for (int side = 0; side < 2; side++) {
        const auto parts = split(side ? b : a, '.');
        if (parts.empty() || parts.size() > 3) return false;
        for (size_t i = 0; i < parts.size(); i++) {
            const auto [end, error] = std::from_chars(parts[i].data(), parts[i].data() + parts[i].size(), v[side][i]);
            if (error != std::errc() || end != parts[i].data() + parts[i].size()) return false;
        }
    }
    return std::lexicographical_compare(v[1], v[1] + 3, v[0], v[0] + 3);
}

void App::checkForUpdates(bool byUser) {
    asked = asked || byUser;
    if (checking) return;
    checking = true;
    nextCheck = std::chrono::steady_clock::now() + std::chrono::hours(24);
    if (checker.joinable()) checker.join(); // it has posted its answer, so it's done
    checker = std::thread([this] {
        const auto text = desktop.fetch("https://phonepen.thethirdsourcers.com/version.json", stopping);
        if (stopping) return;
        desktop.post([this, text] {
            const auto found = nlohmann::json::parse(text.value_or(""), nullptr, false);
            const bool ok = found.is_object() && found.contains("latest") && found["latest"].is_string();
            if (ok && newer(found["latest"].get<std::string>(), PHONEPEN_VERSION)) update = found["latest"];
            else if (asked) news = ok ? "You have the newest version, " PHONEPEN_VERSION "." : "Couldn't check for updates. Is this computer online?";
            checking = asked = false;
            redraw();
        });
    });
}

std::string App::title() const { return model.phone.empty() ? "PhonePen - Waiting for phone" : "PhonePen - Connected to " + model.phone; }

// Commands: the model's own, and the window's starting with "app"

void App::command(const std::string& line) {
    const auto a = split(line, ' ');
    if (a.empty()) return;
    if (a[0] != "app") return model.command(a);
    const auto what = a.size() > 1 ? a[1] : std::string_view();
    if (what == "pair") { guide = false; link.startPairing(); desktop.showWindow(); }
    else if (what == "unpair") link.stopPairing();
    else if (what == "forget") { link.forgetPhones(); link.stopPairing(); }
    else if (what == "guide") { guide = !guide; link.stopPairing(); }
    else if (what == "ok") { if (model.problem.empty()) news.clear(); model.problem.clear(); }
    else if (what == "color") {
        model.command("color 4");
        if (const auto c = desktop.pickColor(model.palette()[4])) {
            char b[16];
            std::snprintf(b, sizeof b, "rgb %06X", unsigned(*c));
            model.command(b);
        }
    }
    else if (what == "check") { news.clear(); desktop.showWindow(); checkForUpdates(true); }
    else if (what == "get") desktop.openLink("https://phonepen.thethirdsourcers.com/#download");
    else if (what == "later") update.clear();
    else if (what == "copy") { if (!desktop.copyPicture(model.page())) model.problem = "The page couldn't be copied."; }
    else if (what == "export") exportPDF();
    else if (what == "delete") {
        const auto id = model.page().id;
        if (desktop.confirm("Delete this page? This can't be undone.", "Delete Page")) model.command("delete " + id);
    }
    else if (what == "show") desktop.showWindow();
    else if (what == "quit") desktop.quit();
    redraw();
}

void App::exportPDF() {
    const auto path = desktop.askWhereToSave("PhonePen notes.pdf");
    if (!path) return;
    if (const auto e = writeFile(*path, pdf(model.pages())); !e.empty()) model.problem = "The PDF couldn't be saved: " + e;
}

std::vector<MenuItem> App::menuBar() const {
    const bool notes = model.mode() == Mode::page;
    std::vector<MenuItem> papers, modes;
    for (int i = 0; i < 4; i++) papers.push_back({capital(paperNames[i]), std::string("paper ") + paperNames[i], "", true, int(model.page().paper) == i});
    for (int i = 0; i < 3; i++) modes.push_back({modeTitles[i], std::string("mode ") + modeNames[i], "Ctrl+" + std::to_string(i + 1), true, int(model.mode()) == i});
    modes.push_back({});
    for (int i = 0; i < 3; i++) modes.push_back({capital(toolNames[i]), std::string("tool ") + toolNames[i], "", true, int(model.tool()) == i});
    modes.push_back({});
    for (int i = 0; i < 4; i++) modes.push_back({"Colour " + std::to_string(i + 1), "color " + std::to_string(i), "", true, model.tool() != Tool::eraser && model.colorIndex() == i});
    modes.push_back({"Any Colour...", "app color", "", model.mode() != Mode::mouse, model.tool() != Tool::eraser && model.colorIndex() == 4});
    modes.push_back({"Thinner", "size " + std::to_string(model.size() - 1), "Ctrl+-", model.size() > 0});
    modes.push_back({"Thicker", "size " + std::to_string(model.size() + 1), "Ctrl+=", model.size() < 10});
    return {
        {"File", "", "", true, false, {{"New Page", "new", "Ctrl+N", notes}, {"Export as PDF...", "app export", "Ctrl+E"}, {}, {"Pair a Phone...", "app pair"}, {}, {"Quit", "app quit", "Ctrl+Q"}}},
        {"Edit", "", "", true, false, {{"Undo", "undo", "Ctrl+Z", model.canUndo()}, {"Redo", "redo", "Ctrl+Y", model.canRedo()}, {}, {"Copy Page as Image", "app copy", "Ctrl+C"}, {"Clear", "clear", "", model.mode() != Mode::mouse}}},
        {"Page", "", "", true, false, {{"Previous Page", "prev", "Ctrl+[", model.canPrev()}, {"Next Page", "next", "Ctrl+]", model.canNext()}, {}, {"Paper", "", "", true, false, papers}, {}, {"Delete Page...", "app delete", "", notes}}},
        {"Pen", "", "", true, false, modes},
        {"Help", "", "", true, false, {{"How to Use the Pen", "app guide", "F1"}, {"Check for Updates...", "app check"}}},
    };
}

std::vector<MenuItem> App::trayMenu() {
    model.refreshTargets();
    auto list = [&](Mode m) {
        std::vector<MenuItem> out;
        for (auto& t : model.targets()) out.push_back({t.name, std::string("mode ") + modeNames[int(m)] + " " + t.id, "", true, model.mode() == m && model.target() == t.id});
        return out;
    };
    std::vector<MenuItem> out = {
        {model.phone.empty() ? "Waiting for phone" : "Connected to " + model.phone, "", "", false}, {},
        {"Notes", "mode page", "", true, model.mode() == Mode::page},
        {"Draw on", "", "", true, false, list(Mode::screen)},
        {"Mouse on", "", "", true, false, list(Mode::mouse)}, {},
    };
    if (model.mode() == Mode::screen) for (auto& i : std::vector<MenuItem>{{"Undo", "undo", "", model.canUndo()}, {"Clear Drawing", "clear"}, {"Stop Drawing on Screen", "mode page"}, {}}) out.push_back(i);
    if (!update.empty()) out.push_back({"Get PhonePen " + update + "...", "app get"});
    for (auto& i : std::vector<MenuItem>{{"Show PhonePen", "app show"}, {"Pair a Phone...", "app pair"}, {"Quit PhonePen", "app quit"}}) out.push_back(i);
    return out;
}

bool App::key(const std::string& k) {
    if (k == "Escape" && (guide || !link.pairingCode().empty())) { guide = false; link.stopPairing(); redraw(); return true; }
    const std::string wanted = k == "Ctrl+Shift+Z" ? "Ctrl+Y" : k;
    for (auto& menu : menuBar()) for (auto& i : menu.items) if (!i.key.empty() && i.key == wanted) { if (i.enabled) command(i.command); return true; }
    return false;
}

// Mouse

void App::press(Point p) {
    mouse = p;
    if (slider.contains(p)) { sliding = true; return slide(p); }
    for (auto b = buttons.rbegin(); b != buttons.rend(); ++b) { // what is drawn last is on top
        if (!b->r.contains(p)) continue;
        if (b->enabled && !b->command.empty()) { const auto c = b->command; command(c); }
        return;
    }
}

void App::move(Point p) {
    mouse = p;
    if (sliding) return slide(p);
    const auto b = std::find_if(buttons.rbegin(), buttons.rend(), [&](auto& b) { return b.r.contains(p); });
    const int now = b == buttons.rend() ? -1 : int(buttons.rend() - b);
    if (now == over && !slider.contains(p) && !hovered.starts_with("Thickness")) return;
    over = now;
    hovered = now < 0 ? "" : b->name;
    redraw();
}

void App::slide(Point p) {
    const int v = int(std::lround(std::clamp((p.x - slider.x - 8) / (slider.w - 16), 0.0, 1.0) * 10));
    if (v != model.size()) model.command("size " + std::to_string(v));
}

// Drawing

/// Finished ink is kept as a picture, so writing never redraws the whole page.
void App::ink(Painter& g, Rect where, Drawn& drawn, const Ink& ink, Size size, std::optional<Paper> paper, bool live) {
    const bool dark = paper == Paper::dark;
    const bool kept = g.beginLayer(where) && drawn.size == size && drawn.paper == paper;
    const double k = where.w / size.w;
    const size_t old = drawn.ink.size();
    if (!kept || drawn.ink != ink) {
        g.push(0, 0, k);
        // One more pen stroke on top is the usual case.
        if (kept && ink.size() == old + 1 && !ink.back()->highlighter && std::equal(drawn.ink.begin(), drawn.ink.end(), ink.begin())) drawStroke(g, *ink.back(), dark);
        else {
            if (paper) drawPaper(g, *paper, size); else g.fill({0, 0, size.w, size.h}, -1, {0, 0, 0, 0});
            drawInk(g, ink, dark);
        }
        g.pop();
        drawn = {ink, size, paper};
    }
    g.endLayer();
    if (!live) return;
    g.push(where.x, where.y, k);
    if (model.live()) drawStroke(g, *model.live(), dark);
    if (auto& d = model.dot()) { // where the pen is: the ink's colour and thickness, or a ring for the eraser
        const double w = std::max(d->diameter, 8 / k);
        const Rect r{d->at.x - w / 2, d->at.y - w / 2, w, w};
        g.fill(r, w / 2, d->color ? rgb(inkColor(*d->color, dark), 0.75) : rgb(0x808080, 0.15));
        g.outline(r, w / 2, 1 / k, d->color ? rgb(0xFFFFFF) : rgb(0x808080));
    }
    g.pop();
}

void App::paintOverlay(Painter& g, Size pixels) { ink(g, {0, 0, pixels.w, pixels.h}, drawnOverlay, model.overlayInk(), model.overlaySize(), {}, true); }

void App::button(Painter& g, Rect r, const char* picture, std::string command, std::string name, bool enabled, bool on) {
    if (on) g.fill(r, 9, t.soft);
    else if (enabled && r.contains(mouse)) g.fill(r, 9, t.line);
    Color c = on ? t.accent : t.text;
    if (!enabled) c.a = 0.3;
    if (picture) drawIcon(g, picture, {r.x + r.w / 2 - 10, r.y + r.h / 2 - 10, 20, 20}, c);
    buttons.push_back({r, std::move(command), std::move(name), enabled});
}

void App::textButton(Painter& g, Rect r, std::string label, std::string command, bool filled) {
    g.fill(r, 8, filled ? t.accent : r.contains(mouse) ? t.line : t.soft);
    g.text(label, r, 14, filled ? rgb(0xFFFFFF) : t.text, Align::center, filled);
    buttons.push_back({r, std::move(command), "", true});
}

void App::topBar(Painter& g, Rect bar) {
    g.fill(bar, 0, t.bar);
    g.fill({bar.x, bar.y + bar.h - 1, bar.w, 1}, 0, t.line);
    const bool notes = model.mode() == Mode::page;
    const double y = bar.y + 8;
    button(g, {12, y, 36, 36}, icon::prev, "prev", "Previous page", model.canPrev());
    g.text(std::to_string(model.current() + 1) + " of " + std::to_string(model.pages().size()), {48, y, 78, 36}, 13, t.dim, Align::center);
    button(g, {126, y, 36, 36}, icon::next, "next", "Next or new page", model.canNext());

    if (!model.phone.empty() && model.delay > 0) { // bars like a phone's own signal
        const int bars = model.bars();
        for (int i = 0; i < 4; i++) g.fill({172 + i * 5.5, y + 21 - i * 3, 3.5, 4 + i * 3.0}, 1, i >= bars ? t.line : rgb(bars == 1 ? 0xE5484D : bars == 2 ? 0xE0912E : 0x2E9E44));
        g.text(std::to_string(model.delay) + " ms", {199, y, 56, 36}, 13, t.dim);
    }

    const double widths[] = {92, 156, 96};
    double x = std::min((bar.w - 344) / 2, bar.w - 260 - 344);
    for (int i = 0; i < 3; i++) {
        const Rect r{x, y, widths[i] - 4, 36};
        const bool on = int(model.mode()) == i;
        g.fill(r, 9, on || r.contains(mouse) ? t.soft : t.bar);
        drawIcon(g, modeIcons[i], {r.x + 10, r.y + 9, 18, 18}, on ? t.accent : t.text);
        g.text(modeTitles[i], {r.x + 35, r.y, r.w - 35, r.h}, 13.5, on ? t.accent : t.text, Align::left, on);
        buttons.push_back({r, std::string("mode ") + modeNames[i], "", true});
        x += widths[i];
    }

    const int paper = int(model.page().paper), nextPaper = (paper + 1) % 4;
    x = bar.w - 12 - 6 * 40;
    button(g, {x, y, 36, 36}, icon::add, "new", "New page", notes);
    button(g, {x + 40, y, 36, 36}, icon::paper, std::string("paper ") + paperNames[nextPaper], std::string("Change paper to ") + paperNames[nextPaper], true);
    button(g, {x + 80, y, 36, 36}, icon::copy, "app copy", "Copy page as image");
    button(g, {x + 120, y, 36, 36}, icon::share, "app export", "Export as PDF");
    button(g, {x + 160, y, 36, 36}, icon::bin, "app delete", "Delete page", notes);
    button(g, {x + 200, y, 36, 36}, icon::info, "app guide", "How to use the pen", true, guide);
}

void App::toolBar(Painter& g, Rect area) {
    const bool usable = model.mode() != Mode::mouse;
    const double w = 646, h = 48;
    const Rect bar{area.x + (area.w - w) / 2, area.y + (area.h - h) / 2 - 4, w, h};
    g.fill({bar.x, bar.y + 2, bar.w, bar.h}, 24, {0, 0, 0, 0.10});
    g.fill(bar, 24, t.panel);
    g.outline(bar, 24, 1, t.line);
    double x = bar.x + 12;
    const double y = bar.y + 6;
    auto gap = [&] { g.fill({x + 5, bar.y + 13, 1, 22}, 0, t.line); x += 12; };
    const char* pictures[] = {icon::pen, icon::highlighter, icon::eraser};
    for (int i = 0; i < 3; i++, x += 40) button(g, {x, y, 36, 36}, pictures[i], std::string("tool ") + toolNames[i], capital(toolNames[i]), usable, usable && int(model.tool()) == i);
    gap();
    for (int i = 0; i < 5; i++, x += 36) {
        button(g, {x, y, 34, 36}, nullptr, i == 4 ? "app color" : "color " + std::to_string(i), i == 4 ? "Any colour" : "Colour " + std::to_string(i + 1), usable);
        const Point c{x + 17, y + 18};
        g.circle(c, 20, rgb(model.palette()[size_t(i)], usable ? 1 : 0.35));
        if (i == 4) { // a rainbow around the user's own
            constexpr int rainbow[] = {0xFF3B30, 0xFFCC00, 0x34C759, 0x32ADE6, 0x5856D6, 0xFF2D92};
            for (int k = 0; k < 6; k++) {
                Point arc[5];
                for (int j = 0; j < 5; j++) { const double a = (k + j / 4.0) * 3.14159265 / 3; arc[j] = {c.x + 8.5 * std::sin(a), c.y - 8.5 * std::cos(a)}; }
                g.line(arc, 5, 3.5, rgb(rainbow[k], usable ? 1 : 0.35));
            }
        }
        g.outline({c.x - 10, c.y - 10, 20, 20}, 10, 1, {t.text.r, t.text.g, t.text.b, 0.3});
        if (usable && model.tool() != Tool::eraser && model.colorIndex() == i) g.outline({c.x - 14, c.y - 14, 28, 28}, 14, 2, t.accent);
    }
    gap();
    g.circle({x + 8, bar.y + 24}, 4, t.dim);
    slider = usable ? Rect{x + 18, bar.y + 6, 130, 36} : Rect{};
    const double left = x + 26, length = 114, at = length * model.size() / 10;
    g.fill({left, bar.y + 22, length, 4}, 2, t.line);
    if (usable) {
        g.fill({left, bar.y + 22, at, 4}, 2, t.accent);
        g.circle({left + at, bar.y + 24}, 16, t.accent);
        if (sliding || slider.contains(mouse)) hovered = "Thickness " + std::to_string(model.size());
    }
    g.circle({x + 160, bar.y + 24}, 13, t.dim);
    x += 172;
    gap();
    button(g, {x, y, 36, 36}, icon::undo, "undo", "Undo", model.canUndo());
    button(g, {x + 40, y, 36, 36}, icon::redo, "redo", "Redo", model.canRedo());
    button(g, {x + 80, y, 36, 36}, icon::clear, "clear", "Clear", usable);
}

/// A line under the top bar: a problem, or what the pen does outside Notes. Returns its height.
double App::banner(Painter& g, Rect r) {
    const bool problem = !model.problem.empty();
    r.h = 44;
    if (!problem && model.mode() == Mode::page) {
        if (update.empty() && news.empty()) return 0;
        g.fill(r, 0, t.soft);
        g.text(update.empty() ? news : "PhonePen " + update + " is here. You have " PHONEPEN_VERSION ".", {r.x + 16, r.y, r.w - 260, r.h}, 13.5, t.text);
        if (update.empty()) textButton(g, {r.x + r.w - 132, r.y + 7, 120, 30}, "OK", "app ok");
        else {
            textButton(g, {r.x + r.w - 222, r.y + 7, 80, 30}, "Later", "app later");
            textButton(g, {r.x + r.w - 132, r.y + 7, 120, 30}, "Get Update", "app get", true);
        }
        return r.h;
    }
    g.fill(r, 0, problem ? rgb(0xE5484D, 0.18) : t.soft);
    g.text(problem ? model.problem
           : model.mode() == Mode::screen ? "The pen draws on top of your screen. Clicks pass through."
                                          : "The pen moves the mouse. Hold the pen button for right-click.", {r.x + 16, r.y, r.w - 160, r.h}, 13.5, t.text);
    textButton(g, {r.x + r.w - 132, r.y + 7, 120, 30}, problem ? "OK" : "Back to Notes", problem ? "app ok" : "mode page");
    return r.h;
}

void App::pairing(Painter& g, Size window) {
    using qrcodegen::QrCode;
    const QrCode qr = QrCode::encodeText(link.pairingCode().c_str(), QrCode::Ecc::MEDIUM);
    const Rect p{(window.w - 420) / 2, std::max((window.h - 496) / 2, 4.0), 420, 496};
    buttons.push_back({{0, 0, window.w, window.h}, "", "", false}); // nothing behind the panel reacts
    slider = {};
    g.fill({0, 0, window.w, window.h}, 0, {0, 0, 0, 0.35});
    g.fill(p, 16, t.panel);
    g.text("Pair your phone", {p.x, p.y + 16, p.w, 30}, 20, t.text, Align::center, true);
    // Whole pixels per square and a white border, so any camera can read it.
    const double cell = std::floor(250.0 / qr.getSize()), side = cell * qr.getSize();
    const double qx = std::round(p.x + (p.w - side) / 2), qy = std::round(p.y + 70 + (250 - side) / 2);
    g.fill({qx - 16, qy - 16, side + 32, side + 32}, 10, rgb(0xFFFFFF));
    for (int y = 0; y < qr.getSize(); y++) for (int x = 0; x < qr.getSize();) {
        int end = x;
        while (end < qr.getSize() && qr.getModule(end, y)) end++;
        if (end > x) g.fill({qx + x * cell, qy + y * cell, (end - x) * cell, cell}, 0, rgb(0));
        x = end + 1;
    }
    g.text("Open PhonePen on the phone, tap Scan QR Code and point it here. Both must be on the same Wi-Fi.", {p.x + 28, p.y + 342, p.w - 56, 42}, 14, t.text, Align::center);
    g.text("The code works once, and only while it's on screen. Don't share a picture of it.", {p.x + 28, p.y + 388, p.w - 56, 38}, 12.5, t.dim, Align::center);
    if (link.hasPaired()) textButton(g, {p.x + 20, p.y + 442, 180, 34}, "Forget Paired Phones", "app forget");
    textButton(g, {p.x + p.w - 120, p.y + 442, 100, 34}, "Close", "app unpair", true);
}

void App::guidePanel(Painter& g, Size window) {
    struct Row { const char *name, *does; };
    static const Row rows[] = {
        {"On the phone screen", nullptr},
        {"Write", "Only the pen draws, not your fingers or palm."},
        {"Hover", "Just above the phone: shows where the pen is."},
        {"Hold the pen button", "Erases. In Mouse mode it right-clicks."},
        {"In the air", nullptr},
        {"Press the button", "Pen or eraser. Press twice to undo."},
        {"Hold, flick left or right", "Previous or next page"},
        {"Hold, flick up or down", "Next colour; Notes or Draw on Screen"},
        {"Hold and draw a circle", "Clear the page"},
        {"Keyboard", nullptr},
        {"Ctrl+1, 2, 3", "Notes, Draw on Screen, Mouse"},
        {"Ctrl+Z, Ctrl+Y", "Undo, redo"},
        {"Ctrl+C, Ctrl+E", "Copy page as image, export PDF"},
        {"Ctrl+N, Ctrl+[, Ctrl+]", "New, previous, next page"},
    };
    const Rect p{(window.w - 620) / 2, std::max((window.h - 500) / 2, 4.0), 620, 500};
    buttons.push_back({{0, 0, window.w, window.h}, "app guide", "", true}); // a click beside the panel closes it
    buttons.push_back({p, "", "", false});
    slider = {};
    g.fill({0, 0, window.w, window.h}, 0, {0, 0, 0, 0.35});
    g.fill(p, 16, t.panel);
    double y = p.y + 14;
    for (auto& r : rows) {
        if (!r.does) { g.text(r.name, {p.x + 24, y + 6, 400, 26}, 15, t.accent, Align::left, true); y += 34; continue; }
        g.text(r.name, {p.x + 24, y, 180, 25}, 13.5, t.text);
        g.text(r.does, {p.x + 208, y, p.w - 228, 25}, 13.5, t.dim);
        y += 25;
    }
    g.text("Turn air gestures on once, on the phone: Settings > Advanced features > S Pen > Air actions > App actions > PhonePen.",
           {p.x + 24, p.y + p.h - 70, p.w - 170, 54}, 12.5, t.dim);
    textButton(g, {p.x + p.w - 124, p.y + p.h - 54, 100, 34}, "Got it", "app guide", true);
}

void App::paint(Painter& g, Size window) {
    t = desktop.darkTheme()
        ? Theme{rgb(0x1B1B1F), rgb(0x26262B), rgb(0x3A3A41), rgb(0xF2F2F4), rgb(0xA2A2AB), rgb(0x5A9EFF), rgb(0x5A9EFF, 0.20), rgb(0x2B2B31)}
        : Theme{rgb(0xECEDF0), rgb(0xFAFAFB), rgb(0xDCDDE2), rgb(0x1C1C20), rgb(0x676870), rgb(0x1E66F5), rgb(0x1E66F5, 0.13), rgb(0xFFFFFF)};
    buttons.clear();
    if (hovered.starts_with("Thickness")) hovered.clear();
    g.fill({0, 0, window.w, window.h}, 0, t.back);
    topBar(g, {0, 0, window.w, topHeight});
    const double top = topHeight + banner(g, {0, topHeight, window.w, 0});
    const Rect area = Rect{0, top, window.w, window.h - top - toolHeight + 10}.inset(20);
    const Size s = model.page().size;
    if (area.w > 0 && area.h > 0) {
        const double k = std::min(area.w / s.w, area.h / s.h);
        const Rect page{area.x + (area.w - s.w * k) / 2, area.y + (area.h - s.h * k) / 2, s.w * k, s.h * k};
        for (int i = 3; i > 0; i--) g.fill(page.inset(-i), i + 1, {0, 0, 0, 0.05});
        ink(g, page, drawnPage, model.page().ink, s, model.page().paper, model.mode() == Mode::page);
        if (model.phone.empty() && model.page().ink.empty()) {
            const double x = page.x, y = page.y + page.h / 2;
            const Color c = rgb(0x808088);
            drawIcon(g, icon::pen, {x + page.w / 2 - 22, y - 92, 44, 44}, c);
            g.text("Open PhonePen on your phone", {x, y - 38, page.w, 30}, 19, c, Align::center, true);
            g.text("Same Wi-Fi as this computer. It connects by itself once paired.", {x, y - 8, page.w, 24}, 13.5, c, Align::center);
            const Rect r{x + page.w / 2 - 75, y + 26, 150, 34};
            g.fill(r, 8, rgb(0x1E66F5));
            g.text("Pair a Phone...", r, 14, rgb(0xFFFFFF), Align::center, true);
            buttons.push_back({r, "app pair", "", true});
        }
    }
    toolBar(g, {0, window.h - toolHeight, window.w, toolHeight});
    if (!link.pairingCode().empty()) pairing(g, window);
    else if (guide) guidePanel(g, window);
    else if (!hovered.empty()) { // the name of the button under the mouse
        const double w = 20 + 7.2 * double(hovered.size()), y = mouse.y < topHeight + 1 ? topHeight + 6 : window.h - toolHeight - 24;
        const Rect r{std::clamp(mouse.x - w / 2, 4.0, std::max(window.w - w - 4, 4.0)), y, w, 26};
        g.fill(r, 6, rgb(0x202024, 0.92));
        g.text(hovered, r, 12.5, rgb(0xFFFFFF), Align::center);
    }
}

} // namespace pp
