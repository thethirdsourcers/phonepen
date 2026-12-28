#include "ink.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>

namespace pp {

void Stroke::add(Point p, double width) {
    pts.insert(pts.end(), {float(p.x), float(p.y), float(width)});
    left = std::min(left, p.x - width / 2);
    top = std::min(top, p.y - width / 2);
    right = std::max(right, p.x + width / 2);
    bottom = std::max(bottom, p.y + width / 2);
}

bool Stroke::touches(Point p, double radius) const {
    if (p.x < left - radius || p.x > right + radius || p.y < top - radius || p.y > bottom + radius) return false;
    for (size_t i = 0; i < pts.size(); i += 3) {
        Point a = at(i < 3 ? 0 : i - 3), b = at(i);
        double dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy;
        double t = len == 0 ? 0 : std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len, 0.0, 1.0);
        if (std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy) <= radius + pts[i + 2] / 2) return true;
    }
    return false;
}

int inkColor(int c, bool dark) { return c == 0 && dark ? 0xFFFFFF : c; }

void drawPaper(Painter& g, Paper p, Size s) {
    g.fill({0, 0, s.w, s.h}, 0, p == Paper::dark ? rgb(0x1C1C1F) : rgb(0xFFFFFF));
    if (p != Paper::lined && p != Paper::grid) return;
    const double step = p == Paper::lined ? 90 : 60;
    const Color c = rgb(0xCCD9EB);
    for (double y = step; y < s.h; y += step) g.fill({0, y - 1, s.w, 2}, 0, c);
    if (p == Paper::grid) for (double x = step; x < s.w; x += step) g.fill({x - 1, 0, 2, s.h}, 0, c);
}

void drawStroke(Painter& g, const Stroke& s, bool dark) {
    if (s.pts.size() < 3) return;
    const Color c = rgb(inkColor(s.rgb, dark), s.highlighter ? 0.4 : 1);
    if (s.pts.size() == 3) return g.circle(s.at(0), s.pts[2], c);
    if (s.highlighter) { // one path, so overlaps don't darken
        std::vector<Point> path(s.pts.size() / 3);
        for (size_t i = 0; i < path.size(); i++) path[i] = s.at(i * 3);
        return g.line(path.data(), path.size(), s.pts[2], c);
    }
    g.circle(s.at(0), s.pts[2], c);
    for (size_t i = 3; i < s.pts.size(); i += 3) {
        const Point piece[] = {s.at(i - 3), s.at(i)};
        g.line(piece, 2, s.pts[i + 2], c);
    }
}

void drawInk(Painter& g, const Ink& ink, bool dark) {
    for (auto& s : ink) if (s->highlighter) drawStroke(g, *s, dark); // under the pen
    for (auto& s : ink) if (!s->highlighter) drawStroke(g, *s, dark);
}

void drawPage(Painter& g, const Page& p) {
    drawPaper(g, p.paper, p.size);
    drawInk(g, p.ink, p.paper == Paper::dark);
}

void appendNumber(std::string& out, float v) {
    char b[48];
    out.append(b, std::to_chars(b, b + sizeof b, v).ptr);
}

namespace {

/// Page content in PDF's drawing language. shortcut: not compressed, add zlib if exports get too big to send
struct PdfPainter final : Painter {
    std::string out;

    void number(double v) {
        char b[48];
        out.append(b, std::to_chars(b, b + sizeof b, v, std::chars_format::fixed, 2).ptr);
        out += ' ';
    }
    void color(Color c, const char* op) {
        out += c.a < 1 ? "/T gs " : "/S gs ";
        for (double v : {c.r, c.g, c.b}) { char b[48]; out.append(b, std::to_chars(b, b + sizeof b, v, std::chars_format::fixed, 4).ptr); out += ' '; }
        out += op;
    }
    void fill(Rect r, double radius, Color c) override {
        if (radius > 0) { // only used for dots
            const Point p[] = {{r.x + r.w / 2, r.y + r.h / 2}, {r.x + r.w / 2, r.y + r.h / 2}};
            return line(p, 2, r.w, c);
        }
        color(c, "rg ");
        for (double v : {r.x, r.y, r.w, r.h}) number(v);
        out += "re f\n";
    }
    void line(const Point* p, size_t n, double width, Color c) override {
        color(c, "RG ");
        number(width);
        out += "w ";
        for (size_t i = 0; i < n; i++) { number(p[i].x); number(p[i].y); out += i ? "l " : "m "; }
        out += "S\n";
    }
    void push(double, double, double) override {}
    void pop() override {}
};

} // namespace

std::string pdf(const std::vector<Page>& pages) {
    std::string out = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<size_t> offsets;
    auto object = [&](const std::string& body) {
        offsets.push_back(out.size());
        out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    // 1 catalog, 2 page list, 3 opaque and 4 highlighter ink, then a page and its content for each page
    object("<< /Type /Catalog /Pages 2 0 R >>");
    std::string kids;
    for (size_t i = 0; i < pages.size(); i++) kids += std::to_string(5 + i * 2) + " 0 R ";
    object("<< /Type /Pages /Count " + std::to_string(pages.size()) + " /Kids [ " + kids + "] >>");
    object("<< /Type /ExtGState /ca 1 /CA 1 >>");
    object("<< /Type /ExtGState /ca 0.4 /CA 0.4 >>");
    for (auto& p : pages) {
        const double k = 0.3; // brings the phone's pixels to about A4 landscape width
        PdfPainter box, g;
        box.number(p.size.w * k);
        box.number(p.size.h * k);
        g.out = "0.3 0 0 -0.3 0 "; // PDF counts from the bottom
        g.number(p.size.h * k);
        g.out += "cm 1 J 1 j\n";
        drawPage(g, p);
        const auto content = std::to_string(offsets.size() + 2);
        object("<< /Type /Page /Parent 2 0 R /MediaBox [ 0 0 " + box.out + "] /Contents " + content +
               " 0 R /Resources << /ExtGState << /S 3 0 R /T 4 0 R >> >> >>");
        object("<< /Length " + std::to_string(g.out.size()) + " >>\nstream\n" + g.out + "\nendstream");
    }
    const size_t table = out.size();
    out += "xref\n0 " + std::to_string(offsets.size() + 1) + "\n0000000000 65535 f \n";
    for (size_t o : offsets) { auto s = std::to_string(o); out += std::string(10 - s.size(), '0') + s + " 00000 n \n"; }
    return out + "trailer\n<< /Size " + std::to_string(offsets.size() + 1) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(table) + "\n%%EOF\n";
}

} // namespace pp
