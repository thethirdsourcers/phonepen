#include "../core/app.hpp"
#include "../core/check.hpp"
#include <avahi-client/publish.h>
#include <avahi-common/alternative.h>
#include <avahi-common/error.h>
#include <avahi-common/malloc.h>
#include <avahi-glib/glib-watch.h>
#include <cmath>
#include <cstring>
#include <curl/curl.h>
#include <fcntl.h>
#include <gdk/gdkx.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <libayatana-appindicator/app-indicator.h>
#include <linux/uinput.h>
#include <X11/extensions/XTest.h>
#include <sys/ioctl.h>
#include <unistd.h>

// Runs through X11, also on Wayland desktops (they all bring XWayland): Wayland lets no app place a window over the others.
// There, only apps that use X11 themselves can be chosen to draw on; whole displays always work.

using namespace pp;

namespace {

struct CairoPainter final : Painter {
    struct Layer {
        cairo_surface_t* surface = nullptr;
        int w = 0, h = 0;
        ~Layer() { if (surface) cairo_surface_destroy(surface); }
    };
    cairo_t* c;
    cairo_t* window = nullptr; // while drawing into the layer
    Layer* layer;
    Rect layerAt;

    CairoPainter(cairo_t* cr, Layer* l) : c(cr), layer(l) {
        cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
    }
    void color(Color v) { cairo_set_source_rgba(c, v.r, v.g, v.b, v.a); }
    void shape(Rect r, double radius) {
        radius = std::min({radius, r.w / 2, r.h / 2});
        cairo_new_path(c);
        if (radius <= 0) return cairo_rectangle(c, r.x, r.y, r.w, r.h);
        cairo_arc(c, r.x + r.w - radius, r.y + radius, radius, -G_PI_2, 0);
        cairo_arc(c, r.x + r.w - radius, r.y + r.h - radius, radius, 0, G_PI_2);
        cairo_arc(c, r.x + radius, r.y + r.h - radius, radius, G_PI_2, G_PI);
        cairo_arc(c, r.x + radius, r.y + radius, radius, G_PI, 3 * G_PI_2);
        cairo_close_path(c);
    }
    void fill(Rect r, double radius, Color v) override {
        if (radius < 0) cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
        color(v);
        shape(r, radius);
        cairo_fill(c);
        cairo_set_operator(c, CAIRO_OPERATOR_OVER);
    }
    void outline(Rect r, double radius, double width, Color v) override {
        color(v);
        shape(r, radius);
        cairo_set_line_width(c, width);
        cairo_stroke(c);
    }
    void line(const Point* p, size_t n, double width, Color v) override {
        color(v);
        cairo_new_path(c);
        for (size_t i = 0; i < n; i++) cairo_line_to(c, p[i].x, p[i].y);
        cairo_set_line_width(c, width);
        cairo_stroke(c);
    }
    void push(double dx, double dy, double k) override { cairo_save(c); cairo_translate(c, dx, dy); cairo_scale(c, k, k); }
    void pop() override { cairo_restore(c); }
    void text(std::string_view s, Rect r, double size, Color v, Align align, bool bold) override {
        PangoLayout* l = pango_cairo_create_layout(c);
        PangoFontDescription* f = pango_font_description_from_string("sans");
        pango_font_description_set_absolute_size(f, size * PANGO_SCALE);
        if (bold) pango_font_description_set_weight(f, PANGO_WEIGHT_SEMIBOLD);
        pango_layout_set_font_description(l, f);
        pango_font_description_free(f);
        pango_layout_set_text(l, s.data(), int(s.size()));
        pango_layout_set_width(l, int(r.w * PANGO_SCALE));
        pango_layout_set_alignment(l, align == Align::left ? PANGO_ALIGN_LEFT : align == Align::center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_RIGHT);
        int h = 0;
        pango_layout_get_pixel_size(l, nullptr, &h);
        color(v);
        cairo_move_to(c, r.x, r.y + (r.h - h) / 2);
        pango_cairo_show_layout(c, l);
        g_object_unref(l);
    }
    bool beginLayer(Rect r) override {
        layerAt = r;
        const int w = int(std::ceil(r.w)), h = int(std::ceil(r.h));
        const bool kept = layer->surface && layer->w == w && layer->h == h;
        if (!kept) {
            if (layer->surface) cairo_surface_destroy(layer->surface);
            layer->surface = cairo_surface_create_similar(cairo_get_target(c), CAIRO_CONTENT_COLOR_ALPHA, w, h);
            layer->w = w;
            layer->h = h;
        }
        window = std::exchange(c, cairo_create(layer->surface));
        cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
        return kept;
    }
    void endLayer() override {
        cairo_destroy(c);
        c = std::exchange(window, nullptr);
        cairo_set_source_surface(c, layer->surface, layerAt.x, layerAt.y);
        cairo_rectangle(c, layerAt.x, layerAt.y, layerAt.w, layerAt.h);
        cairo_fill(c);
    }
};

/// The kernel's virtual mouse, for Wayland: there X11 can only move the pointer over X11 apps.
struct VirtualMouse {
    int fd = -1;
    bool open() {
        if (fd >= 0) return true;
        fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return false;
        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
        ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT);
        ioctl(fd, UI_SET_EVBIT, EV_ABS);
        for (int axis : {ABS_X, ABS_Y}) {
            uinput_abs_setup a{};
            a.code = uint16_t(axis);
            a.absinfo.maximum = 32767;
            ioctl(fd, UI_ABS_SETUP, &a);
        }
        uinput_setup s{};
        s.id.bustype = BUS_VIRTUAL;
        std::strcpy(s.name, "PhonePen");
        if (ioctl(fd, UI_DEV_SETUP, &s) >= 0 && ioctl(fd, UI_DEV_CREATE) >= 0) return true;
        close(fd);
        fd = -1;
        return false;
    }
    ~VirtualMouse() { if (fd >= 0) close(fd); }
    void put(int type, int code, int value) {
        input_event e{};
        e.type = uint16_t(type);
        e.code = uint16_t(code);
        e.value = value;
        if (write(fd, &e, sizeof e) < 0) {} // the next movement tries again
    }
};

struct LinuxDesktop final : Desktop {
    App* app = nullptr;
    GtkWidget *window = nullptr, *bar = nullptr, *canvas = nullptr, *overlay = nullptr;
    CairoPainter::Layer pageLayer, overlayLayer;
    AppIndicator* tray = nullptr;
    std::string trayShown;
    VirtualMouse virtualMouse;
    const bool wayland = std::getenv("WAYLAND_DISPLAY") || g_strcmp0(std::getenv("XDG_SESSION_TYPE"), "wayland") == 0;

    // X11 helpers

    Display* x() { return GDK_DISPLAY_XDISPLAY(gdk_display_get_default()); }
    ::Window root() { return DefaultRootWindow(x()); }
    Atom atom(const char* name) { return gdk_x11_get_xatom_by_name(name); }
    int scale() { return std::max(1, gdk_monitor_get_scale_factor(gdk_display_get_monitor(gdk_display_get_default(), 0))); }

    struct Trap { // windows can disappear between two calls
        Trap() { gdk_x11_display_error_trap_push(gdk_display_get_default()); }
        ~Trap() { gdk_x11_display_error_trap_pop_ignored(gdk_display_get_default()); }
    };

    std::vector<unsigned long> numbers(::Window w, const char* property) {
        Atom type;
        int format = 0;
        unsigned long n = 0, left = 0;
        unsigned char* data = nullptr;
        std::vector<unsigned long> out;
        if (XGetWindowProperty(x(), w, atom(property), 0, 1 << 22, False, AnyPropertyType, &type, &format, &n, &left, &data) == Success && data && format == 32)
            out.assign(reinterpret_cast<unsigned long*>(data), reinterpret_cast<unsigned long*>(data) + n);
        if (data) XFree(data);
        return out;
    }
    std::string string(::Window w, const char* property) {
        Atom type;
        int format = 0;
        unsigned long n = 0, left = 0;
        unsigned char* data = nullptr;
        std::string out;
        if (XGetWindowProperty(x(), w, atom(property), 0, 256, False, AnyPropertyType, &type, &format, &n, &left, &data) == Success && data && format == 8)
            out.assign(reinterpret_cast<char*>(data), n);
        if (data) XFree(data);
        return out;
    }
    bool contains(::Window w, const char* property, const char* value) {
        const auto all = numbers(w, property);
        return std::find(all.begin(), all.end(), atom(value)) != all.end();
    }

    /// The visible window: with the system's title bar, without the shadow some apps draw themselves.
    std::optional<Rect> bounds(::Window w) {
        ::Window parent, child;
        int px, py, rx = 0, ry = 0;
        unsigned width, height, border, depth;
        if (!XGetGeometry(x(), w, &parent, &px, &py, &width, &height, &border, &depth)) return {};
        if (!XTranslateCoordinates(x(), w, root(), 0, 0, &rx, &ry, &child)) return {};
        Rect r{double(rx), double(ry), double(width), double(height)};
        auto grow = [&](const char* property, double sign) {
            const auto e = numbers(w, property); // left, right, top, bottom
            if (e.size() == 4) r = {r.x - sign * double(e[0]), r.y - sign * double(e[2]), r.w + sign * double(e[0] + e[1]), r.h + sign * double(e[2] + e[3])};
        };
        grow("_NET_FRAME_EXTENTS", 1);
        grow("_GTK_FRAME_EXTENTS", -1);
        return r;
    }

    static ::Window windowOf(const std::string& id) { return std::strtoul(id.c_str() + 1, nullptr, 10); }

    std::optional<Rect> monitor(int i) {
        GdkMonitor* m = gdk_display_get_monitor(gdk_display_get_default(), i);
        if (!m) return {};
        GdkRectangle r;
        gdk_monitor_get_geometry(m, &r);
        const double k = scale();
        return Rect{r.x * k, r.y * k, r.width * k, r.height * k};
    }

    // System

    std::vector<Target> targets() override {
        Trap trap;
        std::vector<Target> out, apps;
        GdkDisplay* d = gdk_display_get_default();
        for (int i = 0; i < gdk_display_get_n_monitors(d); i++) {
            const char* model = gdk_monitor_get_model(gdk_display_get_monitor(d, i));
            out.push_back({"d" + std::to_string(i), "Screen " + std::to_string(i + 1) + (model ? std::string(": ") + model : ""), false});
        }
        for (auto w : numbers(root(), "_NET_CLIENT_LIST")) {
            const auto pid = numbers(w, "_NET_WM_PID");
            const auto r = bounds(w);
            if ((!pid.empty() && pid[0] == unsigned(getpid())) || !r || r->w <= 200 || r->h <= 200 || contains(w, "_NET_WM_STATE", "_NET_WM_STATE_SKIP_TASKBAR")) continue;
            auto name = string(w, "_NET_WM_NAME");
            if (name.empty()) name = string(w, "WM_NAME");
            if (name.size() > 80) name = name.substr(0, 80);
            if (apps.size() < 40) apps.push_back({"a" + std::to_string(w), name.empty() ? "App" : name, true});
        }
        std::sort(apps.begin(), apps.end(), [](auto& a, auto& b) { return g_ascii_strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
        out.insert(out.end(), apps.begin(), apps.end());
        return out;
    }
    std::string displayUnderCursor() override {
        GdkDisplay* d = gdk_display_get_default();
        int px = 0, py = 0;
        gdk_device_get_position(gdk_seat_get_pointer(gdk_display_get_default_seat(d)), nullptr, &px, &py);
        GdkMonitor* under = gdk_display_get_monitor_at_point(d, px, py);
        for (int i = 0; i < gdk_display_get_n_monitors(d); i++) if (gdk_display_get_monitor(d, i) == under) return "d" + std::to_string(i);
        return "d0";
    }
    Rect mainDisplay() override { return monitor(0).value_or(Rect{0, 0, 1920, 1080}); }
    Place place(const std::string& id) override {
        if (id.empty()) return {};
        if (id[0] == 'd') {
            const auto r = monitor(std::atoi(id.c_str() + 1));
            return r ? Place{Place::at, *r} : Place{};
        }
        Trap trap;
        const auto w = windowOf(id);
        const auto r = bounds(w);
        if (!r) return {};
        const auto active = numbers(root(), "_NET_ACTIVE_WINDOW");
        if (active.empty()) return {Place::hidden, {}};
        const auto owner = active[0] ? numbers(active[0], "WM_TRANSIENT_FOR") : std::vector<unsigned long>(); // its dialogs count too
        if (active[0] != w && (owner.empty() || owner[0] != w)) return {Place::hidden, {}};
        return {Place::at, *r};
    }
    void bringForward(const std::string& id) override {
        if (id.empty() || id[0] != 'a') return;
        Trap trap;
        XEvent e{};
        e.xclient.type = ClientMessage;
        e.xclient.window = windowOf(id);
        e.xclient.message_type = atom("_NET_ACTIVE_WINDOW");
        e.xclient.format = 32;
        e.xclient.data.l[0] = 2; // on the user's behalf
        XSendEvent(x(), root(), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    }
    std::string icon(const std::string& id) override {
        Trap trap;
        const auto data = numbers(windowOf(id), "_NET_WM_ICON"); // width, height, pixels; again for each size
        const unsigned long* best = nullptr;
        for (size_t i = 0; i + 2 < data.size();) {
            const auto w = data[i], h = data[i + 1];
            if (!w || !h || w > 1024 || h > 1024 || i + 2 + w * h > data.size()) break;
            if (!best || (best[0] < 112 ? w > best[0] : w >= 112 && w < best[0])) best = &data[i];
            i += 2 + w * h;
        }
        if (!best) return "";
        const int w = int(best[0]), h = int(best[1]);
        GdkPixbuf* p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, w, h);
        for (int y = 0; y < h; y++) for (int i = 0; i < w; i++) {
            const auto v = best[2 + y * w + i];
            guchar* to = gdk_pixbuf_get_pixels(p) + y * gdk_pixbuf_get_rowstride(p) + i * 4;
            to[0] = guchar(v >> 16);
            to[1] = guchar(v >> 8);
            to[2] = guchar(v);
            to[3] = guchar(v >> 24);
        }
        std::string out;
        for (int size : {112, 64}) { // has to fit in one message
            GdkPixbuf* small = gdk_pixbuf_scale_simple(p, size, size, GDK_INTERP_BILINEAR);
            gchar* png = nullptr;
            gsize n = 0;
            if (small && gdk_pixbuf_save_to_buffer(small, &png, &n, "png", nullptr, nullptr)) out.assign(png, n);
            g_free(png);
            if (small) g_object_unref(small);
            if (out.size() < 48'000) break;
        }
        g_object_unref(p);
        return out;
    }

    void modeChanged(Mode m) override {
        if (m == Mode::page) return showWindow();
        gboolean reachable = FALSE;
        if (tray) g_object_get(tray, "connected", &reachable, nullptr);
        if (reachable) gtk_widget_hide(window); else gtk_window_iconify(GTK_WINDOW(window)); // not every desktop has a tray
    }
    void showWindow() override {
        gtk_widget_show(window);
        gtk_window_deiconify(GTK_WINDOW(window));
        gtk_window_present(GTK_WINDOW(window));
    }
    void showOverlay(Rect r) override {
        if (!overlay) {
            GdkScreen* screen = gdk_screen_get_default();
            GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
            if (!visual || !gdk_screen_is_composited(screen)) {
                app->model.problem = "Drawing on the screen needs a desktop with window effects (compositing) turned on.";
                return;
            }
            overlay = gtk_window_new(GTK_WINDOW_POPUP); // the window manager leaves these alone, and on top
            gtk_widget_set_visual(overlay, visual);
            gtk_widget_set_app_paintable(overlay, TRUE);
            gtk_window_set_accept_focus(GTK_WINDOW(overlay), FALSE);
            g_signal_connect(overlay, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* c, gpointer self) -> gboolean {
                auto& d = *static_cast<LinuxDesktop*>(self);
                cairo_set_operator(c, CAIRO_OPERATOR_CLEAR);
                cairo_paint(c);
                cairo_set_operator(c, CAIRO_OPERATOR_OVER);
                CairoPainter g(c, &d.overlayLayer);
                d.app->paintOverlay(g, {double(gtk_widget_get_allocated_width(w)), double(gtk_widget_get_allocated_height(w))});
                return TRUE;
            }), this);
            gtk_widget_realize(overlay);
            cairo_region_t* nothing = cairo_region_create(); // clicks go through
            gdk_window_input_shape_combine_region(gtk_widget_get_window(overlay), nothing, 0, 0);
            cairo_region_destroy(nothing);
        }
        const double k = scale();
        gtk_window_move(GTK_WINDOW(overlay), int(std::lround(r.x / k)), int(std::lround(r.y / k)));
        gtk_window_resize(GTK_WINDOW(overlay), std::max(1, int(std::lround(r.w / k))), std::max(1, int(std::lround(r.h / k))));
        gtk_widget_show(overlay);
        gdk_window_raise(gtk_widget_get_window(overlay));
    }
    void hideOverlay() override { if (overlay) gtk_widget_hide(overlay); }
    void redraw(bool onOverlay) override {
        if (onOverlay && overlay) return gtk_widget_queue_draw(overlay);
        if (!canvas) return;
        gtk_widget_queue_draw(canvas);
        gtk_window_set_title(GTK_WINDOW(window), app->title().c_str());
    }

    std::string mouseProblem() override {
        if (!wayland || virtualMouse.open()) return "";
        return "PhonePen isn't allowed to move the mouse yet. Install the .deb package, then log out and in again.";
    }
    void mouse(MouseEvent e, Point p, bool right, double) override {
        const bool down = e == MouseEvent::down, up = e == MouseEvent::up;
        if (!wayland) {
            XTestFakeMotionEvent(x(), -1, int(p.x), int(p.y), 0);
            if (down || up) XTestFakeButtonEvent(x(), right ? 3 : 1, down, 0);
            XFlush(x());
            return;
        }
        if (virtualMouse.fd < 0) return;
        virtualMouse.put(EV_ABS, ABS_X, int(p.x * 32767 / (DisplayWidth(x(), DefaultScreen(x())) - 1)));
        virtualMouse.put(EV_ABS, ABS_Y, int(p.y * 32767 / (DisplayHeight(x(), DefaultScreen(x())) - 1)));
        if (down || up) virtualMouse.put(EV_KEY, right ? BTN_RIGHT : BTN_LEFT, down);
        virtualMouse.put(EV_SYN, SYN_REPORT, 0);
    }

    // Desktop

    void quit() override { gtk_main_quit(); }
    bool confirm(const std::string& question, const std::string& button) override {
        GtkWidget* d = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", question.c_str());
        gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
        gtk_dialog_add_button(GTK_DIALOG(d), button.c_str(), GTK_RESPONSE_ACCEPT);
        const bool yes = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
        gtk_widget_destroy(d);
        return yes;
    }
    std::optional<std::filesystem::path> askWhereToSave(const std::string& name) override {
        GtkFileChooserNative* d = gtk_file_chooser_native_new("Export as PDF", GTK_WINDOW(window), GTK_FILE_CHOOSER_ACTION_SAVE, nullptr, nullptr);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d), name.c_str());
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(d), TRUE);
        std::optional<std::filesystem::path> out;
        if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
            if (gchar* f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d))) { out = f; g_free(f); }
        }
        g_object_unref(d);
        return out;
    }
    bool copyPicture(const Page& p) override {
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, int(p.size.w), int(p.size.h));
        cairo_t* c = cairo_create(s);
        { CairoPainter g(c, nullptr); drawPage(g, p); }
        cairo_destroy(c);
        GdkPixbuf* b = gdk_pixbuf_get_from_surface(s, 0, 0, int(p.size.w), int(p.size.h));
        cairo_surface_destroy(s);
        if (!b) return false;
        gtk_clipboard_set_image(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), b);
        g_object_unref(b);
        return true;
    }
    bool darkTheme() override { // light letters mean a dark theme, whichever way it was chosen
        GdkRGBA text;
        gtk_style_context_get_color(gtk_widget_get_style_context(window), GTK_STATE_FLAG_NORMAL, &text);
        return text.red + text.green + text.blue > 1.5;
    }
    void post(std::function<void()> f) override {
        g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer p) -> gboolean { (*static_cast<std::function<void()>*>(p))(); return G_SOURCE_REMOVE; },
                        new std::function<void()>(std::move(f)), +[](gpointer p) { delete static_cast<std::function<void()>*>(p); });
    }

    std::optional<int> pickColor(int now) override {
        GtkWidget* d = gtk_color_chooser_dialog_new("Any Colour", GTK_WINDOW(window));
        auto* chooser = GTK_COLOR_CHOOSER(d);
        gtk_color_chooser_set_use_alpha(chooser, FALSE);
        GdkRGBA c{(now >> 16 & 255) / 255.0, (now >> 8 & 255) / 255.0, (now & 255) / 255.0, 1};
        gtk_color_chooser_set_rgba(chooser, &c);
        const bool yes = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK;
        gtk_color_chooser_get_rgba(chooser, &c);
        gtk_widget_destroy(d);
        if (!yes) return {};
        return int(std::lround(c.red * 255)) << 16 | int(std::lround(c.green * 255)) << 8 | int(std::lround(c.blue * 255));
    }
    void openLink(const std::string& url) override { gtk_show_uri_on_window(GTK_WINDOW(window), url.c_str(), GDK_CURRENT_TIME, nullptr); }

    // Menus

    void fill(GtkWidget* menu, const std::vector<MenuItem>& items) {
        for (auto& i : items) {
            GtkWidget* w;
            if (i.label.empty()) w = gtk_separator_menu_item_new();
            else if (i.checked) {
                w = gtk_check_menu_item_new_with_label(i.label.c_str());
                gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(w), TRUE);
            } else w = gtk_menu_item_new_with_label(i.label.c_str());
            if (!i.key.empty()) { // only shown; App::key does the work
                guint key = 0;
                GdkModifierType mods{};
                std::string k = i.key.starts_with("Ctrl+") ? "<Control>" + std::string(gdk_keyval_name(gdk_unicode_to_keyval(guint32(i.key[5])))) : i.key;
                gtk_accelerator_parse(k.c_str(), &key, &mods);
                gtk_accel_label_set_accel(GTK_ACCEL_LABEL(gtk_bin_get_child(GTK_BIN(w))), key, mods);
            }
            gtk_widget_set_sensitive(w, i.enabled);
            if (!i.items.empty()) {
                GtkWidget* sub = gtk_menu_new();
                fill(sub, i.items);
                gtk_menu_item_set_submenu(GTK_MENU_ITEM(w), sub);
            } else if (!i.command.empty()) {
                g_object_set_data_full(G_OBJECT(w), "command", g_strdup(i.command.c_str()), g_free);
                g_signal_connect(w, "activate", G_CALLBACK(+[](GtkWidget* w, gpointer self) {
                    // after the menu has closed: some commands open dialogs or rebuild this menu
                    auto* d = static_cast<LinuxDesktop*>(self);
                    d->post([d, c = std::string(static_cast<char*>(g_object_get_data(G_OBJECT(w), "command")))] { d->app->command(c); });
                }), this);
            }
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), w);
        }
        gtk_widget_show_all(menu);
    }
    void buildMenuBar() {
        const auto menus = app->menuBar();
        for (size_t i = 0; i < menus.size(); i++) {
            GtkWidget *top = gtk_menu_item_new_with_label(menus[i].label.c_str()), *menu = gtk_menu_new();
            fill(menu, menus[i].items);
            gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), menu);
            g_object_set_data(G_OBJECT(top), "index", GSIZE_TO_POINTER(i));
            g_signal_connect(top, "select", G_CALLBACK(+[](GtkWidget* top, gpointer self) { // what can be done has changed since
                auto& d = *static_cast<LinuxDesktop*>(self);
                GtkWidget* menu = gtk_menu_item_get_submenu(GTK_MENU_ITEM(top));
                gtk_container_foreach(GTK_CONTAINER(menu), +[](GtkWidget* w, gpointer) { gtk_widget_destroy(w); }, nullptr);
                d.fill(menu, d.app->menuBar()[GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(top), "index"))].items);
            }), this);
            gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);
        }
    }
    static std::string describe(const std::vector<MenuItem>& items) {
        std::string out;
        for (auto& i : items) out += i.label + '\1' + i.command + (i.enabled ? "1" : "0") + (i.checked ? "1" : "0") + "{" + describe(i.items) + "}";
        return out;
    }
    void updateTray() {
        const auto items = app->trayMenu();
        auto now = describe(items);
        if (now == trayShown) return;
        trayShown = std::move(now);
        GtkWidget* menu = gtk_menu_new();
        fill(menu, items);
        app_indicator_set_menu(tray, GTK_MENU(menu));
    }

    void build() {
        window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_default_size(GTK_WINDOW(window), int(App::usual.w), int(App::usual.h));
        gtk_window_set_icon_name(GTK_WINDOW(window), "phonepen");
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        bar = gtk_menu_bar_new();
        canvas = gtk_drawing_area_new();
        gtk_widget_set_size_request(canvas, int(App::minimum.w), int(App::minimum.h));
        gtk_widget_add_events(canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
        gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), canvas, TRUE, TRUE, 0);
        gtk_container_add(GTK_CONTAINER(window), box);
        buildMenuBar();
        g_signal_connect(window, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer self) -> gboolean { static_cast<LinuxDesktop*>(self)->quit(); return TRUE; }), this);
        g_signal_connect(canvas, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* c, gpointer self) -> gboolean {
            auto& d = *static_cast<LinuxDesktop*>(self);
            CairoPainter g(c, &d.pageLayer);
            d.app->paint(g, {double(gtk_widget_get_allocated_width(w)), double(gtk_widget_get_allocated_height(w))});
            return TRUE;
        }), this);
        g_signal_connect(canvas, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton* e, gpointer self) -> gboolean {
            if (e->type == GDK_BUTTON_PRESS && e->button == 1) static_cast<LinuxDesktop*>(self)->app->press({e->x, e->y});
            return TRUE;
        }), this);
        g_signal_connect(canvas, "button-release-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer self) -> gboolean { static_cast<LinuxDesktop*>(self)->app->release(); return TRUE; }), this);
        g_signal_connect(canvas, "motion-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventMotion* e, gpointer self) -> gboolean { static_cast<LinuxDesktop*>(self)->app->move({e->x, e->y}); return TRUE; }), this);
        g_signal_connect(canvas, "leave-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventCrossing*, gpointer self) -> gboolean { static_cast<LinuxDesktop*>(self)->app->leave(); return TRUE; }), this);
        g_signal_connect(window, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* e, gpointer self) -> gboolean {
            std::string k;
            if (e->keyval == GDK_KEY_Escape) k = "Escape";
            else if (e->keyval == GDK_KEY_F1) k = "F1";
            else if (e->state & GDK_CONTROL_MASK && !(e->state & GDK_MOD1_MASK)) {
                const guint32 c = gdk_keyval_to_unicode(gdk_keyval_to_upper(e->keyval));
                if (c < 33 || c > 126) return FALSE;
                k = std::string("Ctrl+") + (e->state & GDK_SHIFT_MASK && g_ascii_isalpha(gchar(c)) ? "Shift+" : "") + (c == '+' ? '=' : char(c));
            } else return FALSE;
            return static_cast<LinuxDesktop*>(self)->app->key(k);
        }), this);
        gtk_widget_show_all(window);

        tray = app_indicator_new("phonepen", "phonepen", APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
        app_indicator_set_status(tray, APP_INDICATOR_STATUS_ACTIVE);
        updateTray();
        g_timeout_add_seconds(2, +[](gpointer self) -> gboolean { static_cast<LinuxDesktop*>(self)->updateTray(); return G_SOURCE_CONTINUE; }, this);
    }
};

/// Lets the phone find this computer by name. Without Avahi running, the addresses in the QR code still work.
struct Advert {
    AvahiGLibPoll* poll = avahi_glib_poll_new(nullptr, G_PRIORITY_DEFAULT);
    AvahiClient* client = nullptr;
    AvahiEntryGroup* group = nullptr;
    std::string name = std::string(g_get_host_name()).substr(0, 60);
    uint16_t port;

    explicit Advert(uint16_t p) : port(p) {
        int error;
        client = avahi_client_new(avahi_glib_poll_get(poll), AVAHI_CLIENT_NO_FAIL, [](AvahiClient* c, AvahiClientState s, void* self) {
            auto& a = *static_cast<Advert*>(self);
            if (s == AVAHI_CLIENT_S_RUNNING) a.add(c);
            else if (a.group && (s == AVAHI_CLIENT_S_REGISTERING || s == AVAHI_CLIENT_S_COLLISION)) avahi_entry_group_reset(a.group);
        }, this, &error);
    }
    ~Advert() { if (client) avahi_client_free(client); avahi_glib_poll_free(poll); }
    void add(AvahiClient* c) {
        if (!group) group = avahi_entry_group_new(c, [](AvahiEntryGroup* g, AvahiEntryGroupState s, void* self) {
            auto& a = *static_cast<Advert*>(self);
            if (s != AVAHI_ENTRY_GROUP_COLLISION) return;
            a.rename();
            a.add(avahi_entry_group_get_client(g));
        }, this);
        if (!group) return;
        avahi_entry_group_reset(group);
        while (avahi_entry_group_add_service(group, AVAHI_IF_UNSPEC, AVAHI_PROTO_INET, AvahiPublishFlags(0), name.c_str(), "_phonepen._tcp", nullptr, nullptr, port, nullptr) == AVAHI_ERR_COLLISION) rename();
        avahi_entry_group_commit(group);
    }
    void rename() { char* n = avahi_alternative_service_name(name.c_str()); name = n; avahi_free(n); }
};

} // namespace

std::optional<std::string> pp::fetch(const std::string& url, const std::atomic<bool>& stop) {
    CURL* c = curl_easy_init();
    if (!c) return {};
    std::string out;
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, "PhonePen");
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char* p, size_t, size_t n, void* to) -> size_t {
        auto& s = *static_cast<std::string*>(to);
        return s.size() + n > 65536 ? 0 : (s.append(p, n), n);
    });
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &stop);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, +[](void* stop, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int { return *static_cast<const std::atomic<bool>*>(stop); });
    const bool ok = curl_easy_perform(c) == CURLE_OK;
    curl_easy_cleanup(c);
    return ok ? std::optional(out) : std::nullopt;
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selfcheck")) { selfCheck(); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "--version")) { std::puts(PHONEPEN_VERSION); return 0; }
    if (argc > 1 && !std::strcmp(argv[1], "--updates")) { std::atomic<bool> stop = false; std::puts(fetch(versionsURL, stop).value_or("no answer").c_str()); return 0; } // prints what the update check gets
    gdk_set_allowed_backends("x11");
    g_set_prgname("phonepen");
    g_set_application_name("PhonePen");
    if (!gtk_init_check(&argc, &argv)) {
        std::fputs("PhonePen needs a desktop with X11 or XWayland.\n", stderr);
        return 1;
    }
    LinuxDesktop desktop;
    App app(desktop, std::filesystem::path(g_get_user_data_dir()) / "phonepen");
    desktop.app = &app;
    desktop.build();
    desktop.redraw(false);
    Advert advert(app.link.port());
    for (int s : {SIGTERM, SIGINT}) g_unix_signal_add(s, +[](gpointer) -> gboolean { gtk_main_quit(); return G_SOURCE_CONTINUE; }, nullptr);
    gtk_main();
    app.model.saveNow();
    return 0;
}
