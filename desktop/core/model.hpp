#pragma once
#include "ink.hpp"
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <map>

namespace pp {

enum class Tool { pen, highlighter, eraser };
enum class Mode { page, screen, mouse };
inline constexpr const char* toolNames[] = {"pen", "highlighter", "eraser"};
inline constexpr const char* modeNames[] = {"page", "screen", "mouse"};

/// Something the pen can cover: a display ("d...") or a window ("a...").
struct Target { std::string id, name; bool app = false; };
struct Place { enum { at, hidden, gone } kind = gone; Rect rect; }; // in the screen's own pixels
enum class MouseEvent { move, down, drag, up };

/// What the model needs from the system it runs on.
struct System {
    virtual ~System() = default;
    virtual std::vector<Target> targets() = 0; // displays first
    virtual std::string displayUnderCursor() = 0;
    virtual Rect mainDisplay() = 0;
    virtual Place place(const std::string& target) = 0;
    virtual void bringForward(const std::string& target) = 0;
    virtual std::string icon(const std::string& target) = 0; // PNG, or empty
    virtual void modeChanged(Mode) = 0; // PhonePen's own window gets out of the way, or comes back
    virtual void showOverlay(Rect) = 0; // also moves it
    virtual void hideOverlay() = 0;
    virtual void redraw(bool overlay) = 0;
    virtual std::string mouseProblem() = 0; // why the pen can't move the mouse, or empty
    virtual void mouse(MouseEvent, Point, bool right, double pressure) = 0;
};

/// Pen as mouse. Points are 0...1 across the chosen display or window.
class Pointer {
public:
    Rect area;
    explicit Pointer(System& s) : system(s) {}
    void move(Point unit);
    void down(Point unit, bool right, double pressure);
    void drag(Point unit, double pressure);
    void up();
private:
    struct Pressed { bool right; Point at; bool dragging; };
    System& system;
    std::optional<Pressed> pressed;
    Point last, clickAt;
    std::chrono::steady_clock::time_point clickTime{};
    Point global(Point u) const;
};

/// The notebook and the current tool. The phone only sends pen movement and button presses; everything is decided here.
/// Used from one thread. The rules are the same as in mac/Model.swift.
class Model {
public:
    struct Dot { Point at; double diameter; std::optional<int> color; }; // no colour: the eraser

    Model(System&, std::filesystem::path folder);

    void apply(std::string_view line); // from the phone: anything malformed is ignored
    void command(const std::vector<std::string_view>&);
    void command(std::string_view line);
    void penUp();
    void hover(std::optional<Point>);
    void tick(); // about 10 times a second: follows the covered window, saves
    void saveNow();
    std::string state() const; // what the phone needs to draw its buttons, as JSON
    std::function<void()> changed = [] {};

    const Page& page() const { return pages_[current_]; }
    const std::vector<Page>& pages() const { return pages_; }
    size_t current() const { return current_; }
    Tool tool() const { return tool_; }
    Mode mode() const { return mode_; }
    int size() const { return sizes_[int(tool_)]; }
    const std::string& target() const { return target_; }
    const std::vector<Target>& targets() const { return targets_; }
    void refreshTargets() { targets_ = system.targets(); }
    std::string icon(const std::string& id) { return system.icon(id); }
    const std::array<int, 5>& palette() const { return tool_ == Tool::highlighter ? highlighterColors_ : penColors_; }
    int colorIndex() const { return tool_ == Tool::highlighter ? highlighterColor_ : penColor_; }
    bool canUndo() const { return mode_ != Mode::mouse && has(undo_); }
    bool canRedo() const { return mode_ != Mode::mouse && has(redo_); }
    bool canPrev() const { return mode_ == Mode::page && current_ > 0; }
    bool canNext() const { return mode_ == Mode::page && (current_ + 1 < pages_.size() || !page().ink.empty()); }
    const Ink& overlayInk() const { return overlayInk_; }
    Size overlaySize() const { return overlaySize_; }
    /// What the phone shows under its pen.
    Ink phoneInk() const { return mode_ == Mode::mouse ? Ink{} : mode_ == Mode::screen ? overlayInk_ : page().ink; }
    double phoneWidth() const { return surface().w; }
    void showDelay(int ms) { if (ms != delay) { delay = ms; refresh(); } }
    void refresh() { system.redraw(false); } // draws the window again, not the ink over the screen
    /// The connection as bars, 1 to 4. The same limits as on the phone.
    int bars() const { return delay < 20 ? 4 : delay < 40 ? 3 : delay < 80 ? 2 : 1; }
    const std::optional<Stroke>& live() const { return live_; }
    const std::optional<Dot>& dot() const { return dot_; }

    std::string phone;   // empty when none is connected
    int delay = 0;       // to the phone and back, in milliseconds; 0 while not known
    std::string problem; // shown until dismissed

private:
    using History = std::map<std::string, std::vector<Ink>>;
    struct Erasing { Point last; Ink before; };

    System& system;
    Pointer pointer;
    std::filesystem::path file;
    std::vector<Page> pages_;
    size_t current_ = 0;
    Tool tool_ = Tool::pen;
    Mode mode_ = Mode::page;
    // The last one is the user's own: "c rgb RRGGBB" changes it.
    std::array<int, 5> penColors_{0x000000, 0xE53935, 0x1E66F5, 0x2E9E44, 0x8E44AD}, highlighterColors_{0xFFD60A, 0x7CE38B, 0xFF8AC4, 0x7CC4FF, 0xFFA94D};
    int penColor_ = 0, highlighterColor_ = 0;
    int sizes_[3] = {3, 4, 5}; // 0...10, each tool keeps its own
    std::vector<Target> targets_;
    std::string target_; // what the pen covers outside Notes
    Ink overlayInk_;
    Size overlaySize_;
    Rect place_;
    double unitsPerPixel_ = 1;
    bool overlayShown_ = false;
    Size pad_{2600, 1440};
    std::optional<Stroke> live_;
    std::optional<Dot> dot_;
    std::optional<Erasing> erasing_;
    History undo_, redo_;
    std::optional<std::chrono::steady_clock::time_point> saveAt_;
    std::future<std::string> saving_;

    void load(const std::filesystem::path& folder);
    Page blankPage() const;
    void setPad(Size);
    void setMode(Mode, std::string_view target);
    void track();
    Point at(double x, double y) const;
    Point unit(Point p) const { return {p.x / surface().w, p.y / surface().h}; }
    void penDown(Point, double pressure, bool button);
    void penMove(Point, double pressure);
    void eraseTo(Point);
    Ink& ink() { return mode_ == Mode::screen ? overlayInk_ : pages_[current_].ink; }
    std::string surfaceID() const { return mode_ == Mode::screen ? "overlay" : page().id; }
    Size surface() const { return mode_ == Mode::page ? page().size : overlaySize_; }
    int inkRGB() const { return palette()[size_t(colorIndex())]; }
    double inkWidth(double pressure) const;
    double eraserRadius() const;
    double toolWidth() const { return tool_ == Tool::eraser ? eraserRadius() * 2 : inkWidth(0.4); }
    bool has(const History& h) const { auto i = h.find(surfaceID()); return i != h.end() && !i->second.empty(); }
    void remember(Ink before);
    void swapHistory(History& from, History& to);
    void redraw() { system.redraw(mode_ == Mode::screen); }
    void didChange();
};

std::vector<std::string_view> split(std::string_view, char);
/// Writes to a second file first, so a crash never leaves half a file. Returns the problem, or nothing.
std::string writeFile(const std::filesystem::path&, std::string_view);
std::optional<std::string> readFile(const std::filesystem::path&);

} // namespace pp
