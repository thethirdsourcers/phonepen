#pragma once
#include "link.hpp"

namespace pp {

struct MenuItem {
    std::string label{};   // empty: a line between items
    std::string command{}; // for App::command
    std::string key{};     // "Ctrl+Z"
    bool enabled = true, checked = false;
    std::vector<MenuItem> items{};
};

/// The window's side of the system: dialogs and the like.
struct Desktop : System {
    virtual void showWindow() = 0;
    virtual void quit() = 0;
    virtual bool confirm(const std::string& question, const std::string& button) = 0;
    virtual std::optional<std::filesystem::path> askWhereToSave(const std::string& name) = 0;
    virtual bool copyPicture(const Page&) = 0;
    virtual bool darkTheme() = 0;
    virtual void post(std::function<void()>) = 0;
    virtual std::optional<int> pickColor(int rgb) = 0; // nothing if cancelled
    virtual void openLink(const std::string& url) = 0;
};

inline constexpr const char* versionsURL = "https://phonepen.thethirdsourcers.com/version.json";
/// Each system's own. Waits for the answer: call it on a thread of its own. Nothing if it can't be reached, or `stop` turns true.
std::optional<std::string> fetch(const std::string& url, const std::atomic<bool>& stop);

/// 1.10.0 is newer than 1.9.2. Anything that isn't a version never is.
bool newer(std::string_view a, std::string_view b);

/// Everything both apps share: the window's content, its buttons and the menus. Drawn the same way on Windows and Linux.
class App {
public:
    Model model;
    Link link;

    App(Desktop&, const std::filesystem::path& folder);
    ~App();

    void command(const std::string&);
    std::vector<MenuItem> menuBar() const;
    std::vector<MenuItem> trayMenu();
    std::string title() const;
    /// Runs the menu command with this shortcut. False if there is none.
    bool key(const std::string&);

    void paint(Painter&, Size window);
    void paintOverlay(Painter&, Size pixels);
    void press(Point);
    void move(Point); // the mouse, with or without its button
    void release() { sliding = false; }
    void leave() { move({-1, -1}); }

    static constexpr Size minimum{860, 520}, usual{1180, 800};

private:
    struct Button { Rect r; std::string command, name; bool enabled; };
    struct Theme { Color back, bar, line, text, dim, accent, soft, panel; };
    struct Drawn { Ink ink; Size size; std::optional<Paper> paper; };

    Desktop& desktop;
    std::vector<Button> buttons;
    Point mouse{-1, -1};
    std::string hovered; // name shown beside the mouse
    int over = -1;       // which button it is on
    Rect slider;
    bool sliding = false, guide = false;
    Drawn drawnPage, drawnOverlay;
    Theme t{};
    std::string update, news; // a newer version; what a check found out
    std::chrono::steady_clock::time_point nextCheck{};
    std::thread checker;
    std::atomic<bool> stopping = false;
    bool checking = false, asked = false; // asked: by the user, who wants an answer either way

    /// Looks for a newer version. It only tells: the download is on the website.
    void checkForUpdates(bool byUser);

    void redraw() { desktop.redraw(false); }
    void slide(Point);
    void ink(Painter&, Rect where, Drawn&, const Ink&, Size, std::optional<Paper>, bool live);
    void button(Painter&, Rect, const char* icon, std::string command, std::string name, bool enabled = true, bool on = false);
    void textButton(Painter&, Rect, std::string label, std::string command, bool filled = false);
    void topBar(Painter&, Rect);
    void toolBar(Painter&, Rect);
    double banner(Painter&, Rect);
    void pairing(Painter&, Size);
    void guidePanel(Painter&, Size);
    void exportPDF();
};

} // namespace pp
