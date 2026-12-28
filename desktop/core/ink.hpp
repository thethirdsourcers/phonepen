#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pp {

struct Point { double x = 0, y = 0; };
struct Size { double w = 1, h = 1; bool operator==(const Size&) const = default; };
struct Rect {
    double x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Rect&) const = default;
    bool contains(Point p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
    Rect inset(double d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
};
struct Color { double r = 0, g = 0, b = 0, a = 1; };
constexpr Color rgb(int hex, double a = 1) { return {(hex >> 16 & 255) / 255.0, (hex >> 8 & 255) / 255.0, (hex & 255) / 255.0, a}; }

enum class Align { left, center, right };

/// What each system has to be able to draw. Direct2D on Windows, Cairo on Linux, and the PDF writer.
struct Painter {
    virtual ~Painter() = default;
    /// A radius below 0 replaces what was there, also with nothing.
    virtual void fill(Rect r, double radius, Color c) = 0;
    /// One path with round ends and corners.
    virtual void line(const Point* p, size_t n, double width, Color c) = 0;
    virtual void push(double dx, double dy, double scale) = 0;
    virtual void pop() = 0;
    virtual void outline(Rect, double /*radius*/, double /*width*/, Color) {}
    /// Wraps, and is centred vertically.
    virtual void text(std::string_view, Rect, double /*size*/, Color, Align = Align::left, bool /*bold*/ = false) {}
    /// Everything until endLayer goes into a picture kept between frames. False if the picture is new and empty.
    virtual bool beginLayer(Rect) { return false; }
    virtual void endLayer() {}

    void circle(Point c, double diameter, Color color) { fill({c.x - diameter / 2, c.y - diameter / 2, diameter, diameter}, diameter / 2, color); }
};

enum class Paper { plain, lined, grid, dark };
inline constexpr const char* paperNames[] = {"plain", "lined", "grid", "dark"};

struct Stroke {
    int rgb = 0;
    bool highlighter = false;
    std::vector<float> pts; // x, y, width triples, in page units
    double left = 1e30, top = 1e30, right = -1e30, bottom = -1e30;

    void add(Point p, double width);
    bool touches(Point p, double radius) const;
    Point at(size_t i) const { return {pts[i], pts[i + 1]}; }
};

/// Finished strokes never change, so undo steps and saving share them instead of copying.
using Ink = std::vector<std::shared_ptr<const Stroke>>;

struct Page {
    std::string id;
    Size size;
    Paper paper = Paper::plain;
    Ink ink{};
};

int inkColor(int rgb, bool dark); // black ink turns white on dark paper
void drawPaper(Painter&, Paper, Size);
void drawStroke(Painter&, const Stroke&, bool dark);
void drawInk(Painter&, const Ink&, bool dark);
void drawPage(Painter&, const Page&);
std::string pdf(const std::vector<Page>&);

/// Shortest text that reads back as the same number, whatever the system's language.
void appendNumber(std::string&, float);

} // namespace pp
