// SPDX-License-Identifier: MIT
// SVXConnect-PIOS — wf-panel-pi widget.
// Copyright (c) 2026 Joeri Van Dooren
//
// A small status + control widget for the Raspberry Pi Wayland panel
// (wf-panel-pi, under labwc). It is the panel sibling of the macOS menubar
// extra: it does NOT own the reflector connection — it MONITORS whichever
// SVXConnect client is running by reading the status snapshot the core writes
// (~/.local/state/svxconnect/status), and it CONTROLS that client by writing
// the existing control-FIFO vocabulary (~/.local/state/svxconnect/ctl):
//
//   * a dot + "TG n" that turns green when connected, red while transmitting
//   * click with no client running  -> launch svxconnect-gui
//   * click with a client running   -> a menu: PTT toggle, TG next/prev,
//                                       lock toggle, quit
//
// It is loaded by wf-panel-pi as /usr/lib/<triplet>/wf-panel-pi/libsvxconnect.so
// and enabled by adding `svxconnect` to widgets_left/right in wf-panel-pi.ini.
#include <widget.hpp>

#include <gtkmm.h>
#include <giomm.h>
#include <glibmm.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

namespace {

// Mirror the CLI's config_state_dir(): $XDG_STATE_HOME/svxconnect else
// ~/.local/state/svxconnect. The paths must match what the core writes.
std::string state_dir() {
    const char *xdg = getenv("XDG_STATE_HOME");
    if (xdg && *xdg) return std::string(xdg) + "/svxconnect";
    const char *home = getenv("HOME");
    if (home && *home) return std::string(home) + "/.local/state/svxconnect";
    return "./.svxconnect";
}

const char *COLOR_GREEN = "#2ecc40";
const char *COLOR_RED   = "#ff3b30";
const char *COLOR_AMBER = "#ff9500";
const char *COLOR_GREY  = "#8e8e93";

} // namespace

class WayfireSvxConnect : public WayfireWidget {
    std::unique_ptr<Gtk::Button> button;
    Gtk::Label *dot   = nullptr;   // managed children of `button`
    Gtk::Label *label = nullptr;

    std::string status_path, ctl_path;
    Glib::RefPtr<Gio::FileMonitor> monitor;
    sigc::connection poll_conn;

    // last parsed snapshot
    bool     running = false;
    bool     tx      = false;
    bool     locked  = false;
    unsigned tg      = 0;
    std::string conn = "idle";

  public:
    void init(Gtk::HBox *container) override;
    void command(const char *cmd) override { (void)cmd; }   // silence base default
    ~WayfireSvxConnect() override { poll_conn.disconnect(); }

  private:
    void read_status();
    void update_display();
    bool on_poll();
    void on_file_changed(const Glib::RefPtr<Gio::File> &,
                         const Glib::RefPtr<Gio::File> &,
                         Gio::FileMonitorEvent);
    void on_clicked();
    void popup_menu();
    void write_ctl(const char *cmd);
    void launch_gui();
};

void WayfireSvxConnect::init(Gtk::HBox *container) {
    status_path = state_dir() + "/status";
    ctl_path    = state_dir() + "/ctl";

    button = std::make_unique<Gtk::Button>();
    button->set_relief(Gtk::RELIEF_NONE);

    auto *box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 4));
    dot   = Gtk::manage(new Gtk::Label());
    label = Gtk::manage(new Gtk::Label());
    box->pack_start(*dot,   false, false);
    box->pack_start(*label, false, false);
    button->add(*box);
    button->signal_clicked().connect(sigc::mem_fun(*this, &WayfireSvxConnect::on_clicked));

    container->pack_start(*button, false, false);
    button->show_all();

    // Watch the status file for changes; the 1 s poll is both a fallback (some
    // atomic rename-replaces do not always surface as a monitor event) and the
    // staleness check that greys the widget out when a client has gone.
    try {
        auto f = Gio::File::create_for_path(status_path);
        monitor = f->monitor_file();
        monitor->signal_changed().connect(
            sigc::mem_fun(*this, &WayfireSvxConnect::on_file_changed));
    } catch (const Glib::Error &) { /* poll still covers us */ }
    poll_conn = Glib::signal_timeout().connect(
        sigc::mem_fun(*this, &WayfireSvxConnect::on_poll), 1000);

    read_status();
    update_display();
}

void WayfireSvxConnect::read_status() {
    running = false; tx = false; locked = false; tg = 0; conn = "idle";

    struct stat st;
    if (stat(status_path.c_str(), &st) != 0) return;   // no client running
    // Owners refresh the file at least once a second and remove it on a clean
    // exit; treat an old mtime as "gone" so a crash still greys us out.
    if (time(nullptr) - st.st_mtime > 6) return;

    FILE *fp = fopen(status_path.c_str(), "r");
    if (!fp) return;
    char line[256] = {0};
    char *got = fgets(line, sizeof(line), fp);
    fclose(fp);
    if (!got) return;

    running = true;
    char *save = nullptr;
    for (char *tok = strtok_r(line, " \n", &save); tok;
         tok = strtok_r(nullptr, " \n", &save)) {
        if      (!strncmp(tok, "conn=",   5)) conn   = tok + 5;
        else if (!strncmp(tok, "tx=",     3)) tx     = atoi(tok + 3) != 0;
        else if (!strncmp(tok, "locked=", 7)) locked = atoi(tok + 7) != 0;
        else if (!strncmp(tok, "tg=",     3)) tg     = (unsigned)strtoul(tok + 3, nullptr, 10);
    }
}

void WayfireSvxConnect::update_display() {
    const char *color = COLOR_GREY;
    std::string text  = "SVX";
    std::string tip   = "SVXConnect — not running (click to start)";

    if (running) {
        if (conn == "connected") color = tx ? COLOR_RED : COLOR_GREEN;
        else                     color = COLOR_AMBER;
        text = tx ? "TX" : (tg ? ("TG " + std::to_string(tg)) : std::string("SVX"));
        if (locked) text += " 🔒";
        tip  = "SVXConnect: " + conn + (tx ? " · transmitting" : "")
             + (locked ? " · locked" : "");
    }

    dot->set_markup(std::string("<span foreground='") + color + "'>●</span>");
    label->set_text(text);
    button->set_tooltip_text(tip);
}

bool WayfireSvxConnect::on_poll() {
    read_status();
    update_display();
    return true;    // keep firing
}

void WayfireSvxConnect::on_file_changed(const Glib::RefPtr<Gio::File> &,
                                        const Glib::RefPtr<Gio::File> &,
                                        Gio::FileMonitorEvent) {
    read_status();
    update_display();
}

void WayfireSvxConnect::on_clicked() {
    if (running) popup_menu();
    else         launch_gui();
}

void WayfireSvxConnect::popup_menu() {
    auto *menu = Gtk::manage(new Gtk::Menu());
    auto item = [&](const char *text, const char *cmd) {
        auto *mi = Gtk::manage(new Gtk::MenuItem(text));
        std::string c = cmd;
        mi->signal_activate().connect([this, c]() { write_ctl(c.c_str()); });
        menu->append(*mi);
    };
    item("Transmit (toggle)",   "ptt toggle");
    item("Next talkgroup",      "tg next");
    item("Previous talkgroup",  "tg prev");
    item("Lock (toggle)",       "lock toggle");
    menu->append(*Gtk::manage(new Gtk::SeparatorMenuItem()));
    item("Quit client",         "quit");
    menu->show_all();
    menu->popup_at_widget(button.get(), Gdk::GRAVITY_SOUTH_WEST,
                          Gdk::GRAVITY_NORTH_WEST, nullptr);
}

void WayfireSvxConnect::write_ctl(const char *cmd) {
    // Non-blocking: if there is no client reading the FIFO the open fails with
    // ENXIO and we simply drop the command rather than stall the panel.
    int fd = open(ctl_path.c_str(), O_WRONLY | O_NONBLOCK);
    if (fd < 0) return;
    std::string line = std::string(cmd) + "\n";
    ssize_t n = write(fd, line.c_str(), line.size());
    (void)n;
    close(fd);
}

void WayfireSvxConnect::launch_gui() {
    try { Glib::spawn_command_line_async("svxconnect-gui"); }
    catch (const Glib::Error &) { /* not installed / not in PATH */ }
}

// ---- wf-panel-pi plugin entry points -------------------------------------

extern "C" {
    WayfireWidget *create()  { return new WayfireSvxConnect; }
    void destroy(WayfireWidget *w) { delete w; }

    static constexpr conf_table_t conf_table[1] = {
        { CONF_TYPE_NONE, nullptr, nullptr, nullptr }
    };
    const conf_table_t *config_params(void) { return conf_table; }
    const char *display_name(void)          { return "SVXConnect"; }
    const char *package_name(void)          { return GETTEXT_PACKAGE; }
}
