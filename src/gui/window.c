/* SPDX-License-Identifier: MIT
 * SVXConnect-PIOS — Copyright (c) 2026 Joeri Van Dooren
 *
 * The window. A deliberately small layout that mirrors the ncurses interface:
 *
 *   ┌ header:  ● Connected   be.svx.link:5300   id 42  nodes 7   cert … ┐
 *   ├ (banner, only when the core has something to say)                 ┤
 *   │ TALKGROUPS        │  ACTIVE                                       │
 *   │  ▶ 8   ++  ● 12s  │   8   ON4XYZ   12s                            │
 *   │    1745 +   2m    │  RECENT                                       │
 *   │  MIC ▁▃▅          │   8   ON4ZZZ   0:42  1m ago                   │
 *   │  SPK ▁▂           │                                               │
 *   │  VOL ────●──  80% │                                               │
 *   ├ [ TRANSMIT (hold / Space) ]   [Lock]  [Reconnect]                 ┤
 *   └───────────────────────────────────────────────────────────────────┘
 *
 * Hold-to-talk is the improvement a terminal could not give: press and hold the
 * PTT button (mouse) to transmit, release to stop. Space is a safe toggle,
 * Escape always stops.
 */
#include "gui.h"

#include "common/pki.h"
#include "common/util.h"
#include "reflector/client.h"
#include "tg/tgmanager.h"

#include <gdk/gdkkeysyms.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------------ helpers */

static const char *DOT_GREEN  = "#2ecc40";
static const char *DOT_AMBER  = "#ff9500";
static const char *DOT_RED    = "#ff3b30";
static const char *DOT_GREY   = "#8e8e93";

static void set_dot(GtkWidget *lbl, const char *color) {
    char m[64];
    snprintf(m, sizeof(m), "<span foreground='%s' size='large'>●</span>", color);
    gtk_label_set_markup(GTK_LABEL(lbl), m);
}

static void clear_container(GtkWidget *c) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(c));
    for (GList *k = kids; k; k = k->next) gtk_widget_destroy(GTK_WIDGET(k->data));
    g_list_free(kids);
}

static GtkWidget *mono_label(const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    PangoAttrList *a = pango_attr_list_new();
    pango_attr_list_insert(a, pango_attr_family_new("monospace"));
    gtk_label_set_attributes(GTK_LABEL(l), a);
    pango_attr_list_unref(a);
    return l;
}

/* A self-drawn level meter — GtkLevelBar renders near-invisibly on the Pi's
 * panel theme. user data is a pointer to the 0..1 value (updated elsewhere);
 * we fill proportionally and shift green→amber→red as it approaches clipping. */
static gboolean meter_draw(GtkWidget *w, cairo_t *cr, gpointer user) {
    float level = *(const float *)user;
    if (level < 0.0f) level = 0.0f;
    if (level > 1.0f) level = 1.0f;

    GtkAllocation al;
    gtk_widget_get_allocation(w, &al);
    double W = al.width, H = al.height;

    cairo_set_source_rgb(cr, 0.14, 0.14, 0.15);          /* trough */
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_fill(cr);

    double r = 0.18, g = 0.80, b = 0.25;                 /* green */
    if (level >= 0.90)      { r = 1.00; g = 0.23; b = 0.19; }   /* red   */
    else if (level >= 0.70) { r = 1.00; g = 0.60; b = 0.00; }   /* amber */
    cairo_set_source_rgb(cr, r, g, b);
    cairo_rectangle(cr, 0, 0, W * level, H);
    cairo_fill(cr);
    return TRUE;
}

/* Priority as a "+"-string: 0 -> "", 1 -> "+", 2 -> "++". */
static const char *prio_plus(int p) {
    static const char *P[] = { "", "+", "++", "+++" };
    if (p < 0) p = 0;
    if (p > 3) p = 3;
    return P[p];
}

/* ---------------------------------------------------------- talkgroup rows */

/* The fixed, ordered talkgroup set the list shows: switchable first in their
 * configured order, then any monitor-only ones. Mirrors ui.c's tg_row list. */
static void build_tg_rows(svx_gui *g) {
    const svx_config *c = g->cfg;
    g->n_tgw = 0;

    for (int i = 0; i < c->n_switchable && g->n_tgw < SVX_GUI_MAX_TG; i++)
        g->tgw[g->n_tgw++].tg = c->switchable[i].id;

    for (int i = 0; i < c->n_monitored && g->n_tgw < SVX_GUI_MAX_TG; i++) {
        uint32_t id = c->monitored[i].id;
        int dup = 0;
        for (int j = 0; j < g->n_tgw; j++) if (g->tgw[j].tg == id) { dup = 1; break; }
        if (!dup) g->tgw[g->n_tgw++].tg = id;
    }

    for (int i = 0; i < g->n_tgw; i++) {
        uint32_t tg = g->tgw[i].tg;
        int prio = config_tg_priority(g->cfg, tg);

        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *hb  = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_margin_start(hb, 0);   /* flush left, lined up with the header dot */
        gtk_widget_set_margin_end(hb, 4);
        gtk_widget_set_margin_top(hb, 1);
        gtk_widget_set_margin_bottom(hb, 1);

        /* Fixed-width columns, so numbers and priorities line up regardless of
         * font: marker | talkgroup | priority | status. Each is its own label
         * with a set width, which the box keeps aligned across rows. */
        GtkWidget *marker = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(marker), 0.0f);
        gtk_label_set_width_chars(GTK_LABEL(marker), 2);

        char numbuf[16]; snprintf(numbuf, sizeof(numbuf), "%u", tg);
        GtkWidget *num = mono_label(numbuf);
        gtk_label_set_width_chars(GTK_LABEL(num), 6);

        GtkWidget *pr = mono_label(prio_plus(prio));
        gtk_label_set_width_chars(GTK_LABEL(pr), 3);

        /* The status is the only variable-width field. Ellipsize it and cap its
         * natural width so a talker's "● CALL 12s" can never widen the column —
         * that widening was what made the whole layout jump sideways. */
        GtkWidget *status = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(status), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(status), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(status), 6);
        gtk_widget_set_hexpand(status, TRUE);

        gtk_box_pack_start(GTK_BOX(hb), marker, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb), num,    FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb), pr,     FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb), status, TRUE,  TRUE,  0);

        gtk_container_add(GTK_CONTAINER(row), hb);
        g_object_set_data(G_OBJECT(row), "tg", GUINT_TO_POINTER(tg));
        gtk_list_box_insert(GTK_LIST_BOX(g->tg_listbox), row, -1);

        g->tgw[i].row    = row;
        g->tgw[i].marker = marker;
        g->tgw[i].status = status;
    }
    gtk_widget_show_all(g->tg_listbox);
}

static void refresh_tg_rows(svx_gui *g) {
    tg_manager *m = app_tgm(g->app);
    uint32_t sel  = tgm_selected(m);
    uint64_t now  = now_ms();

    for (int i = 0; i < g->n_tgw; i++) {
        uint32_t tg = g->tgw[i].tg;
        int selected = (tg == sel);
        const tgm_talker *t = tgm_talker_on(m, tg);
        int muted = tgm_is_muted(m, tg);

        char mk[64];
        snprintf(mk, sizeof(mk), "<span foreground='%s'>▸</span>", DOT_GREEN);
        gtk_label_set_markup(GTK_LABEL(g->tgw[i].marker), selected ? mk : " ");

        /* Keep this column narrow: just an activity dot + short age. Who is
         * actually talking (callsign) is shown in the Active pane, which is the
         * one that grows sideways. */
        char status[96];
        if (t) {
            char age[16]; fmt_age(age, sizeof(age), now - t->start_ms);
            snprintf(status, sizeof(status),
                     "<span foreground='%s'>●</span> %s", DOT_GREEN, age);
        } else if (muted) {
            snprintf(status, sizeof(status), "<span foreground='%s'>M</span>", DOT_GREY);
        } else {
            uint64_t lh = tgm_last_heard(m, tg);
            if (lh) {
                char age[16]; fmt_age(age, sizeof(age), now - lh);
                snprintf(status, sizeof(status), "<span foreground='%s'>%s</span>", DOT_GREY, age);
            } else {
                status[0] = '\0';   /* never heard: leave it clean */
            }
        }
        gtk_label_set_markup(GTK_LABEL(g->tgw[i].status), status);

        GtkStyleContext *ctx = gtk_widget_get_style_context(g->tgw[i].row);
        if (selected) gtk_style_context_add_class(ctx, "svx-tg-sel");
        else          gtk_style_context_remove_class(ctx, "svx-tg-sel");
    }
}

static void on_tg_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer user) {
    (void)box;
    svx_gui *g = user;
    if (!row) return;
    uint32_t tg = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "tg"));
    app_tg_select(g->app, tg);
    svx_gui_refresh(g);
}

/* ------------------------------------------------------------- activity */

static void add_activity_row(GtkWidget *list, const char *text) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *lbl = mono_label(text);
    gtk_widget_set_margin_start(lbl, 2);
    gtk_widget_set_margin_end(lbl, 6);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_container_add(GTK_CONTAINER(row), lbl);
    gtk_list_box_insert(GTK_LIST_BOX(list), row, -1);
}

static void refresh_activity(svx_gui *g) {
    tg_manager *m = app_tgm(g->app);
    uint64_t now = now_ms();

    clear_container(g->active_list);
    for (int i = 0; i < m->n_active; i++) {
        char age[16]; fmt_age(age, sizeof(age), now - m->active[i].start_ms);
        char line[96];
        snprintf(line, sizeof(line), "%-6u %-10s %s",
                 m->active[i].tg, m->active[i].call, age);
        add_activity_row(g->active_list, line);
    }
    if (m->n_active == 0)
        add_activity_row(g->active_list, "—");
    gtk_widget_show_all(g->active_list);

    clear_container(g->recent_list);
    for (int i = 0; i < m->n_recent; i++) {
        char dur[16]; fmt_duration(dur, sizeof(dur), m->recent[i].duration_s);
        char ago[16]; fmt_age(ago, sizeof(ago), now - m->recent[i].stop_ms);
        char line[112];
        snprintf(line, sizeof(line), "%-6u %-10s %5s  %s ago",
                 m->recent[i].tg, m->recent[i].call, dur, ago);
        add_activity_row(g->recent_list, line);
    }
    gtk_widget_show_all(g->recent_list);
}

/* --------------------------------------------------------------- controls */

static void on_ptt_pressed(GtkWidget *w, GdkEventButton *e, gpointer user) {
    (void)w; (void)e;
    svx_gui *g = user;
    g->ptt_held = 1;
    app_ptt(g->app, CTL_ON);
    svx_gui_refresh(g);
}
static void on_ptt_released(GtkWidget *w, GdkEventButton *e, gpointer user) {
    (void)w; (void)e;
    svx_gui *g = user;
    g->ptt_held = 0;
    app_ptt(g->app, CTL_OFF);
    svx_gui_refresh(g);
}

static void on_lock_toggled(GtkToggleButton *b, gpointer user) {
    svx_gui *g = user;
    if (g->syncing) return;
    tg_manager *m = app_tgm(g->app);
    if (tgm_locked(m) != gtk_toggle_button_get_active(b))
        app_toggle_lock(g->app);
    svx_gui_refresh(g);
}

static void on_reconnect(GtkButton *b, gpointer user) {
    (void)b;
    app_reconnect(((svx_gui *)user)->app);
}

/* Update (or append) "key = value" in the shared config file, preserving the
 * rest, so a device choice survives a restart and the CLI sees it too. */
static void persist_config_key(const char *path, const char *key, const char *value) {
    if (!path || !*path) return;
    GString *out = g_string_new(NULL);
    int replaced = 0;
    size_t klen = strlen(key);
    FILE *f = fopen(path, "r");
    if (f) {
        char line[2048];
        while (fgets(line, sizeof(line), f)) {
            const char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (!replaced && strncmp(p, key, klen) == 0) {
                const char *q = p + klen;
                while (*q == ' ' || *q == '\t') q++;
                if (*q == '=') {
                    g_string_append_printf(out, "%s = %s\n", key, value);
                    replaced = 1;
                    continue;
                }
            }
            g_string_append(out, line);
        }
        fclose(f);
    }
    if (!replaced) g_string_append_printf(out, "%s = %s\n", key, value);

    char tmp[1200];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *w = fopen(tmp, "w");
    if (w) { fputs(out->str, w); fclose(w); rename(tmp, path); }
    g_string_free(out, TRUE);
}

/* Fill a combo with "System default" plus the enumerated devices, and preselect
 * whatever the config currently resolves to. */
static void combo_fill(GtkComboBoxText *combo, int capture, const char *current) {
    gtk_combo_box_text_append(combo, "default", "System default");
    svx_devinfo devs[64];
    int n = svx_audio_list(capture, devs, 64);
    svx_devinfo chosen;
    int exact = svx_audio_resolve(capture, current, &chosen);
    const char *active = "default";
    for (int i = 0; i < n; i++) {
        char label[320];
        snprintf(label, sizeof(label), "%s%s",
                 devs[i].name, devs[i].is_default ? "  (default)" : "");
        const char *id = devs[i].id[0] ? devs[i].id : "default";
        gtk_combo_box_text_append(combo, id, label);
        if (exact && strcmp(devs[i].id, chosen.id) == 0) active = id;
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), active);
}

static void on_devices_clicked(GtkButton *b, gpointer user) {
    (void)b;
    svx_gui *g = user;
    GtkWidget *d = gtk_dialog_new_with_buttons("Audio devices", GTK_WINDOW(g->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_APPLY, NULL);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    GtkWidget *in_combo  = gtk_combo_box_text_new();
    GtkWidget *out_combo = gtk_combo_box_text_new();
    gtk_widget_set_hexpand(in_combo, TRUE);
    gtk_widget_set_hexpand(out_combo, TRUE);
    combo_fill(GTK_COMBO_BOX_TEXT(in_combo),  1, g->cfg->input_device);
    combo_fill(GTK_COMBO_BOX_TEXT(out_combo), 0, g->cfg->output_device);
    GtkWidget *mic = gtk_label_new("Microphone:");
    GtkWidget *spk = gtk_label_new("Speaker:");
    gtk_label_set_xalign(GTK_LABEL(mic), 0.0f);
    gtk_label_set_xalign(GTK_LABEL(spk), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), mic,       0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), in_combo,  1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), spk,       0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), out_combo, 1, 1, 1, 1);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(d))), grid);
    gtk_widget_show_all(d);

    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_APPLY) {
        const char *in_id  = gtk_combo_box_get_active_id(GTK_COMBO_BOX(in_combo));
        const char *out_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(out_combo));
        if (in_id)  { app_set_input_device(g->app, in_id);   persist_config_key(g->cfg_path, "input_device", in_id); }
        if (out_id) { app_set_output_device(g->app, out_id); persist_config_key(g->cfg_path, "output_device", out_id); }
        svx_gui_refresh(g);
    }
    gtk_widget_destroy(d);
}

static void on_vol_changed(GtkRange *r, gpointer user) {
    svx_gui *g = user;
    if (g->syncing) return;
    app_set_volume(g->app, (int)gtk_range_get_value(r));
}

static void on_banner_response(GtkInfoBar *bar, gint resp, gpointer user) {
    (void)bar; (void)resp;
    app_dismiss_banner(((svx_gui *)user)->app);
}

/* Space toggles PTT; Escape always stops. Keyboard is a toggle on purpose: key
 * auto-repeat under Wayland makes true keyboard hold-to-talk unreliable, so the
 * *mouse* button is the hold control and the spacebar the deterministic toggle
 * (the same bargain the CLI makes, and the reason the control FIFO exists for
 * real PTT hardware). */
static gboolean on_key_press(GtkWidget *w, GdkEventKey *e, gpointer user) {
    (void)w;
    svx_gui *g = user;
    if (e->keyval == GDK_KEY_space) {
        if (app_tx_active(g->app)) app_ptt(g->app, CTL_OFF);
        else                       app_ptt(g->app, CTL_ON);
        svx_gui_refresh(g);
        return TRUE;
    }
    if (e->keyval == GDK_KEY_Escape) {
        app_ptt(g->app, CTL_OFF);
        svx_gui_refresh(g);
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------- build */

/* A titled block: a small bold heading directly above its content, both flush
 * with the column's left edge. No GtkFrame — a frame reserves an indent for its
 * label, which pushed the talkgroup list to the right of the header's status
 * dot. Flat and left-aligned keeps everything on the same margin. */
static GtkWidget *titled_frame(const char *title, GtkWidget *child) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *lbl = gtk_label_new(NULL);
    char m[80]; snprintf(m, sizeof(m), "<b>%s</b>", title);
    gtk_label_set_markup(GTK_LABEL(lbl), m);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_margin_top(lbl, 4);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), child, FALSE, FALSE, 0);
    return box;
}

void svx_gui_build(svx_gui *g) {
    /* Selected-talkgroup highlight, applied as a style class on the row. */
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        ".svx-tg-sel { background-color: rgba(46,204,64,0.16); }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    /* one-time cert summary for the header */
    char cert_path[1024], notafter[64] = "";
    int days = 0;
    pki_build_path(cert_path, sizeof(cert_path), g->cfg->pki_dir, g->cfg->callsign, "crt");
    if (pki_cert_info(cert_path, NULL, 0, notafter, sizeof(notafter), &days) == 0)
        snprintf(g->cert_note, sizeof(g->cert_note),
                 "cert %s %.10s", days < 30 ? "EXPIRES" : "ok", notafter);
    else
        snprintf(g->cert_note, sizeof(g->cert_note), "no cert");

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(g->window), root);

    /* ---- header ---- */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(hdr, 8);
    gtk_widget_set_margin_end(hdr, 8);
    gtk_widget_set_margin_top(hdr, 6);
    gtk_widget_set_margin_bottom(hdr, 6);
    g->dot = gtk_label_new(NULL); set_dot(g->dot, DOT_GREY);
    /* One label carries the whole connection line and takes the slack in the
     * middle, ellipsizing — so id / node counts changing length never resize
     * the window. Only fixed-width things (lock badge, clock) sit on the right. */
    g->conn_label = gtk_label_new("Starting…");
    gtk_label_set_xalign(GTK_LABEL(g->conn_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(g->conn_label), PANGO_ELLIPSIZE_END);
    g->lock_label = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(hdr), g->dot, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr), g->conn_label, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hdr), g->lock_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), hdr, FALSE, FALSE, 0);

    /* ---- banner ---- */
    g->info_bar = gtk_info_bar_new();
    gtk_info_bar_set_message_type(GTK_INFO_BAR(g->info_bar), GTK_MESSAGE_WARNING);
    gtk_info_bar_set_show_close_button(GTK_INFO_BAR(g->info_bar), TRUE);
    g->info_bar_label = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(g->info_bar_label), TRUE);
    gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(g->info_bar))),
                      g->info_bar_label);
    g_signal_connect(g->info_bar, "response", G_CALLBACK(on_banner_response), g);
    gtk_box_pack_start(GTK_BOX(root), g->info_bar, FALSE, FALSE, 0);
    gtk_widget_set_no_show_all(g->info_bar, TRUE);   /* shown only when there is a banner */

    /* ---- body: a 2-column grid, left minimum width, right fills ---- */
    GtkWidget *body = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(body), 16);
    gtk_widget_set_margin_start(body, 8);
    gtk_widget_set_margin_end(body, 8);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);

    /* left column (grid col 0): talkgroups + audio, minimum width, top-aligned */
    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_valign(left, GTK_ALIGN_START);
    gtk_widget_set_hexpand(left, FALSE);
    gtk_widget_set_size_request(left, 210, -1);

    g->tg_listbox = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g->tg_listbox), GTK_SELECTION_NONE);
    g_signal_connect(g->tg_listbox, "row-activated", G_CALLBACK(on_tg_row_activated), g);
    /* The talkgroup set is small and fixed, so show it in full rather than in a
     * stretched-open scroll box — a short list should be a short box. */
    gtk_box_pack_start(GTK_BOX(left), titled_frame("Talkgroups", g->tg_listbox), FALSE, FALSE, 0);

    /* meters */
    GtkWidget *meters = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(meters), 4);
    gtk_grid_set_column_spacing(GTK_GRID(meters), 6);
    g->mic_level = gtk_drawing_area_new();
    g->spk_level = gtk_drawing_area_new();
    gtk_widget_set_size_request(g->mic_level, -1, 14);
    gtk_widget_set_size_request(g->spk_level, -1, 14);
    g_signal_connect(g->mic_level, "draw", G_CALLBACK(meter_draw), &g->mic_vu);
    g_signal_connect(g->spk_level, "draw", G_CALLBACK(meter_draw), &g->spk_vu);
    g->vol_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(g->vol_scale), TRUE);
    gtk_scale_set_value_pos(GTK_SCALE(g->vol_scale), GTK_POS_RIGHT);
    gtk_widget_set_hexpand(g->mic_level, TRUE);
    gtk_widget_set_hexpand(g->spk_level, TRUE);
    gtk_widget_set_hexpand(g->vol_scale, TRUE);
    g_signal_connect(g->vol_scale, "value-changed", G_CALLBACK(on_vol_changed), g);
    gtk_grid_attach(GTK_GRID(meters), gtk_label_new("MIC"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(meters), g->mic_level,         1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(meters), gtk_label_new("SPK"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(meters), g->spk_level,         1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(meters), gtk_label_new("VOL"), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(meters), g->vol_scale,         1, 2, 1, 1);
    gtk_box_pack_start(GTK_BOX(left), titled_frame("Audio", meters), FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(body), left, 0, 0, 1, 1);

    /* right column (grid col 1): activity, fills the rest, left-aligned rows */
    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_valign(right, GTK_ALIGN_START);
    gtk_widget_set_hexpand(right, TRUE);
    gtk_widget_set_halign(right, GTK_ALIGN_FILL);
    /* Both activity panes live in fixed-height scroll boxes, so a talker keying
     * up adds a row that scrolls rather than growing the window. */
    g->active_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g->active_list), GTK_SELECTION_NONE);
    gtk_widget_set_hexpand(g->active_list, TRUE);
    GtkWidget *act_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(act_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(act_scroll, -1, 96);
    gtk_container_add(GTK_CONTAINER(act_scroll), g->active_list);

    g->recent_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g->recent_list), GTK_SELECTION_NONE);
    gtk_widget_set_hexpand(g->recent_list, TRUE);
    GtkWidget *rec_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(rec_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(rec_scroll, -1, 120);
    gtk_container_add(GTK_CONTAINER(rec_scroll), g->recent_list);

    gtk_box_pack_start(GTK_BOX(right), titled_frame("Active", act_scroll), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), titled_frame("Recent", rec_scroll), FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(body), right, 1, 0, 1, 1);

    /* ---- controls ---- */
    GtkWidget *ctl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(ctl, 8);
    gtk_widget_set_margin_end(ctl, 8);
    gtk_widget_set_margin_top(ctl, 6);
    gtk_widget_set_margin_bottom(ctl, 8);
    g->ptt_button = gtk_button_new_with_label("Transmit");
    gtk_widget_set_size_request(g->ptt_button, -1, 44);
    gtk_widget_set_hexpand(g->ptt_button, TRUE);
    /* hold-to-talk on the mouse button */
    gtk_widget_add_events(g->ptt_button, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    g_signal_connect(g->ptt_button, "button-press-event",   G_CALLBACK(on_ptt_pressed),  g);
    g_signal_connect(g->ptt_button, "button-release-event", G_CALLBACK(on_ptt_released), g);
    g->lock_button = gtk_toggle_button_new_with_label("Lock");
    g_signal_connect(g->lock_button, "toggled", G_CALLBACK(on_lock_toggled), g);
    GtkWidget *devs = gtk_button_new_with_label("Devices…");
    g_signal_connect(devs, "clicked", G_CALLBACK(on_devices_clicked), g);
    GtkWidget *rec = gtk_button_new_with_label("Reconnect");
    g_signal_connect(rec, "clicked", G_CALLBACK(on_reconnect), g);
    gtk_box_pack_start(GTK_BOX(ctl), g->ptt_button, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(ctl), g->lock_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ctl), devs, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ctl), rec, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ctl, FALSE, FALSE, 0);

    /* window-wide keys */
    gtk_widget_add_events(g->window, GDK_KEY_PRESS_MASK);
    g_signal_connect(g->window, "key-press-event", G_CALLBACK(on_key_press), g);

    build_tg_rows(g);
    gtk_widget_show_all(root);
    gtk_widget_hide(g->info_bar);
}

/* ------------------------------------------------------------------ meters */

/* A proper VU: jump to a new peak instantly, then ease back down. The raw
 * app_mic_level / app_spk_level are a single audio buffer's peak — jumpy while
 * live and frozen at the last value once the stream stops — so sampling them
 * straight looks broken. The mic only produces a level while transmitting;
 * otherwise it reads zero so the bar falls to the floor. */
void svx_gui_tick_meters(svx_gui *g) {
    svx_app *a = g->app;
    float mic = app_tx_active(a)     ? app_mic_level(a) : 0.0f;
    float spk = app_output_muted(a)  ? 0.0f            : app_spk_level(a);

    g->mic_vu = (mic > g->mic_vu) ? mic : g->mic_vu * 0.75f;
    g->spk_vu = (spk > g->spk_vu) ? spk : g->spk_vu * 0.75f;
    if (g->mic_vu < 0.001f) g->mic_vu = 0.0f;
    if (g->spk_vu < 0.001f) g->spk_vu = 0.0f;

    gtk_widget_queue_draw(g->mic_level);
    gtk_widget_queue_draw(g->spk_level);
}

/* ------------------------------------------------------------------ refresh */

void svx_gui_refresh(svx_gui *g) {
    svx_app *a = g->app;
    rc_client *rc = app_rc(a);
    rc_state st = rc_get_state(rc);

    /* header */
    const char *color = DOT_GREY;
    switch (st) {
    case RC_CONNECTED:  color = app_tx_active(a) ? DOT_RED : DOT_GREEN; break;
    case RC_CONNECTING: color = DOT_AMBER; break;
    case RC_BACKOFF:    color = DOT_AMBER; break;
    case RC_IDLE:       color = DOT_GREY;  break;
    }
    set_dot(g->dot, color);

    /* One flexible line: state · reflector · id · nodes. */
    char line[256];
    if (st == RC_CONNECTED)
        snprintf(line, sizeof(line), "%s  %s   id %u  nodes %d",
                 app_tx_active(a) ? "TRANSMITTING" : "connected",
                 rc_host(rc), rc_client_id(rc), rc_node_count(rc));
    else
        snprintf(line, sizeof(line), "%s  %s   %s",
                 rc_state_name(st), g->cfg->callsign, rc_host(rc));
    gtk_label_set_text(GTK_LABEL(g->conn_label), line);

    /* Lock badge — prominent, next to the clock. */
    if (tgm_locked(app_tgm(a))) {
        char lk[64];
        snprintf(lk, sizeof(lk), "<span foreground='%s'><b>🔒 LOCKED</b></span>", DOT_AMBER);
        gtk_label_set_markup(GTK_LABEL(g->lock_label), lk);
    } else {
        gtk_label_set_text(GTK_LABEL(g->lock_label), "");
    }

    /* banner */
    const char *banner = app_banner(a);
    if (banner) {
        gtk_label_set_text(GTK_LABEL(g->info_bar_label), banner);
        gtk_widget_show(g->info_bar);
    } else {
        gtk_widget_hide(g->info_bar);
    }

    /* talkgroups + activity */
    refresh_tg_rows(g);
    refresh_activity(g);

    /* meters (also driven faster by their own timer) */
    svx_gui_tick_meters(g);

    int locked = tgm_locked(app_tgm(a));
    g->syncing = 1;
    gtk_range_set_value(GTK_RANGE(g->vol_scale), app_volume(a));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g->lock_button), locked);
    g->syncing = 0;
    gtk_button_set_label(GTK_BUTTON(g->lock_button), locked ? "🔒 Locked" : "Lock");

    /* ptt button label */
    gtk_button_set_label(GTK_BUTTON(g->ptt_button),
        app_tx_active(a) ? "Transmitting…" :
        app_tx_available(a) ? "Transmit" : "Receive only");
    gtk_widget_set_sensitive(g->ptt_button, app_tx_available(a) || app_tx_active(a));
}
