/* SPDX-License-Identifier: MIT
 * SVXConnect-PIOS — GTK3 desktop client for SvxLink reflectors.
 * Copyright (c) 2026 Joeri Van Dooren
 *
 * The GTK front end. It drives the SVXConnect-CLI core (app.c) exactly as the
 * ncurses ui.c does — the same app_poll_fds / app_next_timeout_ms / app_service
 * loop, here folded into the GLib main loop by a GSource (appsource.c) — and
 * renders the same state through app.h / tgmanager.h / reflector accessors.
 */
#ifndef SVX_GUI_H
#define SVX_GUI_H

#include <gtk/gtk.h>

#include "app.h"
#include "common/config.h"

#define SVX_GUI_MAX_TG 64

typedef struct {
    uint32_t   tg;
    GtkWidget *row;       /* GtkListBoxRow */
    GtkWidget *marker;    /* ▸ on the selected talkgroup, blank otherwise */
    GtkWidget *status;    /* colored talker / age, updated every refresh */
} svx_tg_widget;

typedef struct {
    svx_app          *app;
    const svx_config *cfg;

    GtkWidget *window;
    char       cfg_path[1024];   /* the config file, for persisting device choices */

    /* header */
    GtkWidget *dot;          /* GtkLabel showing a coloured "●" */
    GtkWidget *conn_label;   /* the whole connection line (expands, ellipsizes) */
    GtkWidget *lock_label;    /* "🔒 LOCKED" badge when the talkgroup is locked */
    GtkWidget *clock_label;

    /* banner */
    GtkWidget *info_bar;
    GtkWidget *info_bar_label;

    /* talkgroups (left) */
    GtkWidget *tg_listbox;
    svx_tg_widget tgw[SVX_GUI_MAX_TG];
    int        n_tgw;

    /* meters (left) */
    GtkWidget *mic_level;     /* GtkLevelBar 0..1 */
    GtkWidget *spk_level;
    GtkWidget *vol_scale;     /* GtkScale 0..100 */
    float      mic_vu, spk_vu; /* VU ballistics: fast attack, gentle decay    */
    guint      meter_id;      /* fast timer that drives the meters            */

    /* activity (right) */
    GtkWidget *active_list;   /* GtkListBox, rebuilt each refresh */
    GtkWidget *recent_list;

    /* controls (bottom) */
    GtkWidget *ptt_button;
    GtkWidget *lock_button;   /* GtkToggleButton */

    /* cert summary, computed once */
    char       cert_note[64];

    guint      tick_id;       /* periodic meter/clock refresh */
    int        syncing;       /* guard: we are programmatically setting a widget */
    int        ptt_held;      /* mouse/keyboard hold-to-talk state */
} svx_gui;

/* appsource.c — fold app.c's poll model into the GLib main loop. */
GSource *app_source_new(svx_app *app);

/* window.c */
void svx_gui_build(svx_gui *g);        /* create widgets under g->window */
void svx_gui_refresh(svx_gui *g);      /* repaint from current app state */
void svx_gui_tick_meters(svx_gui *g);  /* fast path: just the VU meters */

#endif
