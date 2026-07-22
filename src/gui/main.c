/* SPDX-License-Identifier: MIT
 * SVXConnect-PIOS — GTK3 desktop client for SvxLink reflectors.
 * Copyright (c) 2026 Joeri Van Dooren
 *
 * Released under the MIT License; see LICENSE.
 *
 * This is the GTK sibling of the SVXConnect terminal client. It links that
 * project's core (app.c) and reuses its configuration and PKI verbatim — the
 * `svxconnect` CLI must be installed, and you enrol once with `svxconnect
 * --enroll`. The two share a run lock (common/lock.c): only one may hold the
 * reflector connection at a time.
 */
#include "gui.h"

#include "app.h"
#include "common/config.h"
#include "common/lock.h"
#include "common/log.h"
#include "common/pki.h"
#include "common/util.h"

#include <glib-unix.h>
#include <locale.h>
#include <signal.h>
#include <getopt.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SVX_GUI_VERSION "0.1.0"
#define TICK_MS 100      /* ~10 Hz: meters, clock and activity ages stay live */

static void dialog(GtkMessageType type, const char *title, const char *fmt, ...) {
    char msg[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    GtkWidget *d = gtk_message_dialog_new(NULL, 0, type, GTK_BUTTONS_OK, "%s", title);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", msg);
    gtk_window_set_title(GTK_WINDOW(d), "SVXConnect");
    /* A transient alert, not a second app: keep it out of the taskbar/switcher
     * so "already running" does not itself look like a second instance. */
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(d), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(d), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(d), TRUE);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

/* Refuse to connect without a certificate, exactly like the CLI. */
static int is_enrolled(const svx_config *cfg) {
    char key[1024], crt[1024];
    pki_build_path(key, sizeof(key), cfg->pki_dir, cfg->callsign, "key");
    pki_build_path(crt, sizeof(crt), cfg->pki_dir, cfg->callsign, "crt");
    return pki_file_exists(key) && pki_file_exists(crt);
}

static gboolean on_tick(gpointer user) {
    svx_gui_refresh((svx_gui *)user);
    return G_SOURCE_CONTINUE;
}

/* The VU meters want a livelier cadence than the full repaint. */
static gboolean on_meter_tick(gpointer user) {
    svx_gui_tick_meters((svx_gui *)user);
    return G_SOURCE_CONTINUE;
}

/* SIGINT / SIGTERM: quit the loop cleanly so app_free() runs — that releases
 * the lock and removes the status file, rather than leaving a stale snapshot
 * for the panel to puzzle over. */
static gboolean on_term_signal(gpointer user) {
    (void)user;
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

/* SIGUSR1: a second launch asks us to come to the front (single-instance). */
static gboolean on_present_signal(gpointer user) {
    GtkWindow *w = user;
    if (w) { gtk_widget_show(GTK_WIDGET(w)); gtk_window_present(w); }
    return G_SOURCE_CONTINUE;
}

static void usage(FILE *f) {
    fprintf(f,
"svxconnect-gui " SVX_GUI_VERSION " — GTK desktop client for SvxLink reflectors\n"
"\n"
"Usage: svxconnect-gui [options]\n"
"  -c, --config FILE   configuration file (shared with the svxconnect CLI)\n"
"      --no-tx         receive only; never open the microphone\n"
"  -v, --verbose       log at debug level\n"
"  -V, --version       print the version and exit\n"
"  -h, --help          this help\n"
"\n"
"Configuration and PKI are shared with the svxconnect CLI; enrol once with\n"
"`svxconnect --enroll`. The two cannot be connected at the same time.\n");
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);

    /* App icon for every window (main + dialogs) and the taskbar. Load the file
     * directly so it works immediately, even before the icon cache is refreshed;
     * fall back to the themed name if the install path is missing. */
#ifdef SVX_ICON_FILE
    {
        GdkPixbuf *icon = gdk_pixbuf_new_from_file(SVX_ICON_FILE, NULL);
        if (icon) { gtk_window_set_default_icon(icon); g_object_unref(icon); }
        else        gtk_window_set_default_icon_name("svxconnect");
    }
#else
    gtk_window_set_default_icon_name("svxconnect");
#endif

    /* Same locale bargain as the CLI: UTF-8 UI, but LC_NUMERIC "C" so the
     * reflector's JSON position never comes out with a comma decimal. */
    setlocale(LC_ALL, "");
    setlocale(LC_NUMERIC, "C");
    signal(SIGPIPE, SIG_IGN);

    const char *conf_path = NULL;
    int no_tx = 0, verbose = 0;

    static const struct option LONG[] = {
        { "config",  required_argument, 0, 'c' },
        { "no-tx",   no_argument,       0,  1  },
        { "verbose", no_argument,       0, 'v' },
        { "version", no_argument,       0, 'V' },
        { "help",    no_argument,       0, 'h' },
        { 0, 0, 0, 0 }
    };
    for (;;) {
        int c = getopt_long(argc, argv, "c:vVh", LONG, NULL);
        if (c == -1) break;
        switch (c) {
        case 'c': conf_path = optarg; break;
        case  1:  no_tx = 1; break;
        case 'v': verbose = 1; break;
        case 'V': printf("svxconnect-gui %s\n", SVX_GUI_VERSION); return 0;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return 2;
        }
    }
    if (verbose) log_set_level(LOG_DBG);

    /* The svxconnect CLI is mandatory: the GUI reuses its configuration, its
     * PKI, and its enrolment (`svxconnect --enroll`). Refuse to go on without
     * it rather than fail confusingly later. */
    gchar *cli = g_find_program_in_path("svxconnect");
    if (!cli) {
        dialog(GTK_MESSAGE_ERROR, "SVXConnect CLI not found",
               "The svxconnect command-line client must be installed first — the "
               "GUI shares its configuration, certificate and enrolment.\n\n"
               "Install it from https://github.com/Guru-RF/SVXConnect-CLI, then "
               "run `svxconnect --enroll`.");
        return 3;
    }
    g_free(cli);

    /* ---- configuration (resolved exactly as the CLI does) ---- */
    svx_config cfg;
    config_defaults(&cfg);

    char resolved[1024];
    if (conf_path) path_expand(resolved, sizeof(resolved), conf_path);
    else           config_default_path(resolved, sizeof(resolved));

    if (access(resolved, R_OK) == 0) {
        if (config_load(&cfg, resolved) != 0) {
            dialog(GTK_MESSAGE_ERROR, "Cannot read configuration",
                   "Failed to load %s.", resolved);
            return 1;
        }
    } else {
        dialog(GTK_MESSAGE_ERROR, "No configuration found",
               "SVXConnect-GUI shares its configuration with the svxconnect CLI, "
               "but none was found at:\n\n%s\n\n"
               "Install and set up the CLI first:\n"
               "  cp example.conf %s\n"
               "  svxconnect --enroll", resolved, resolved);
        return 1;
    }
    if (!verbose) {
        int lvl = log_level_from_name(cfg.log_level);
        if (lvl >= 0) log_set_level(lvl);
    }

    if (config_validate(&cfg, 0) != 0) {
        dialog(GTK_MESSAGE_ERROR, "Configuration is incomplete",
               "The configuration at\n%s\nis missing required settings "
               "(callsign, reflector, talkgroups). Fix it with the CLI first — "
               "`svxconnect --dump-config` shows what was read.", resolved);
        return 1;
    }

    if (!is_enrolled(&cfg)) {
        dialog(GTK_MESSAGE_WARNING, "Not enrolled",
               "%s has no certificate in\n%s\n\n"
               "Enrol first, from a terminal:\n\n    svxconnect --enroll\n\n"
               "That sends a signing request to %s; once the reflector operator "
               "approves it, start SVXConnect again.",
               cfg.callsign, cfg.pki_dir, cfg.reflector);
        return 4;
    }

    /* ---- the shared run lock ---- */
    int lr = svx_lock_acquire(cfg.lock_file, "gui");
    if (lr != 0) {
        if (lr == -1) {
            char who[16] = ""; long pid = 0;
            svx_lock_who(cfg.lock_file, who, sizeof(who), &pid);
            /* Single-instance: if another GUI already runs, just raise its
             * window and exit quietly rather than pop a redundant window. */
            if (strcmp(who, "gui") == 0 && pid > 0) {
                kill((pid_t)pid, SIGUSR1);
                return 0;
            }
            dialog(GTK_MESSAGE_WARNING, "SVXConnect is already running",
                   "The terminal client (%s, pid %ld) already holds the reflector "
                   "connection. Only one may run at a time — the CLI and this GUI "
                   "share the same lock.\n\nQuit it first.",
                   who[0] ? who : "svxconnect", pid);
        } else {
            dialog(GTK_MESSAGE_ERROR, "Cannot start",
                   "Could not create the lock file:\n%s", cfg.lock_file);
        }
        return 5;
    }

    /* ---- the client ---- */
    svx_app *app = app_new(&cfg, no_tx);
    if (!app) { svx_lock_release(); dialog(GTK_MESSAGE_ERROR, "Out of memory", "app_new failed."); return 1; }
    app_set_owner_kind(app, "gui");

    svx_gui gui;
    memset(&gui, 0, sizeof(gui));
    gui.app = app;
    gui.cfg = &cfg;
    snprintf(gui.cfg_path, sizeof(gui.cfg_path), "%s", resolved);
    gui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(gui.window), "SVXConnect");
    gtk_window_set_default_size(GTK_WINDOW(gui.window), 700, 380);
    g_signal_connect(gui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    svx_gui_build(&gui);

    int core = (getenv("SVX_WINDOW_ONLY") == NULL);
    if (core) {
        app_start(app);
        svx_gui_refresh(&gui);

        /* Service the core inside the GLib loop, and repaint on a steady tick. */
        GSource *src = app_source_new(app);
        g_source_attach(src, NULL);
        g_source_unref(src);
        gui.tick_id  = g_timeout_add(TICK_MS, on_tick, &gui);
        gui.meter_id = g_timeout_add(45, on_meter_tick, &gui);
    }

    gtk_widget_show_all(gui.window);
    gtk_widget_hide(gui.info_bar);   /* show_all would reveal it; hidden until needed */
    gtk_window_present(GTK_WINDOW(gui.window));

    g_unix_signal_add(SIGINT,  on_term_signal, NULL);
    g_unix_signal_add(SIGTERM, on_term_signal, NULL);
    g_unix_signal_add(SIGUSR1, on_present_signal, gui.window);

    gtk_main();

    if (gui.tick_id)  g_source_remove(gui.tick_id);
    if (gui.meter_id) g_source_remove(gui.meter_id);
    app_free(app);
    svx_lock_release();
    return 0;
}
