/* SPDX-License-Identifier: MIT
 * SVXConnect-PIOS — Copyright (c) 2026 Joeri Van Dooren
 *
 * A GSource that services the SVXConnect core inside the GLib main loop.
 *
 * app.c is written around poll(): app_poll_fds() hands out the descriptors,
 * app_next_timeout_ms() the deadline, and app_service() must run every time
 * round the loop — on an fd event *or* a timeout — because it also drives the
 * timers (heartbeats, reconnect backoff, jitter buffer, tx pacing). This wraps
 * exactly that contract in a GSource so GLib's poll does the waiting:
 *
 *   prepare  — reconcile our unix fds with app_poll_fds(), set the timeout
 *   check    — always ready: we want app_service() run every wake
 *   dispatch — app_service(); quit the loop when the core asks to
 */
#include "gui.h"

#include "common/util.h"

#include <poll.h>

typedef struct {
    GSource       source;
    svx_app      *app;
    struct pollfd pfds[16];    /* the fd/events set we last registered */
    gpointer      tags[16];    /* matching g_source_add_unix_fd tags   */
    int           n;
    uint64_t      deadline;    /* absolute ms at which we must service next */
} AppSource;

static GIOCondition to_gio(short events) {
    GIOCondition c = G_IO_ERR | G_IO_HUP;
    if (events & POLLIN)  c |= G_IO_IN;
    if (events & POLLOUT) c |= G_IO_OUT;
    return c;
}

/* The connect worker opens and closes sockets, so the fd set changes over the
 * life of the connection. Re-register only when it actually differs — cheap,
 * and it keeps GLib's internal poll array stable while idle. */
static void reconcile_fds(AppSource *as) {
    struct pollfd np[16];
    int nn = app_poll_fds(as->app, np, 16);

    int same = (nn == as->n);
    for (int i = 0; same && i < nn; i++)
        if (np[i].fd != as->pfds[i].fd || np[i].events != as->pfds[i].events)
            same = 0;
    if (same) return;

    for (int i = 0; i < as->n; i++)
        g_source_remove_unix_fd(&as->source, as->tags[i]);
    for (int i = 0; i < nn; i++) {
        as->tags[i]  = g_source_add_unix_fd(&as->source, np[i].fd, to_gio(np[i].events));
        as->pfds[i]  = np[i];
    }
    as->n = nn;
}

static gboolean as_prepare(GSource *s, gint *timeout) {
    AppSource *as = (AppSource *)s;
    reconcile_fds(as);
    int to = app_next_timeout_ms(as->app, now_ms());
    *timeout = (to < 0) ? -1 : to;
    /* Remember WHEN this timeout expires. check() must fire once it has
     * actually elapsed — not merely re-ask "how long until the next work",
     * which never reaches 0 while transmitting (the core keeps asking for a
     * 5 ms poll to drain the mic ring). Getting this wrong means app_service()
     * is only ever run on an incoming fd event: receive works because packets
     * arrive, but transmit — which has no inbound fd — never gets serviced and
     * nothing is ever sent. */
    as->deadline = (to < 0) ? G_MAXUINT64 : now_ms() + (uint64_t)to;
    return to <= 0;               /* a due timer means dispatch now */
}

/* Ready when one of our descriptors fired, or the deadline set in prepare() has
 * passed. This is NOT "always TRUE": a perpetually-ready default-priority
 * source starves GTK's idle-priority frame/redraw and the window never maps. */
static gboolean as_check(GSource *s) {
    AppSource *as = (AppSource *)s;
    for (int i = 0; i < as->n; i++) {
        GIOCondition c = g_source_query_unix_fd(s, as->tags[i]);
        if (c & (G_IO_IN | G_IO_OUT | G_IO_ERR | G_IO_HUP)) return TRUE;
    }
    return now_ms() >= as->deadline;
}

static gboolean as_dispatch(GSource *s, GSourceFunc cb, gpointer user) {
    (void)cb; (void)user;
    AppSource *as = (AppSource *)s;
    app_service(as->app, now_ms());
    if (app_should_quit(as->app)) {
        gtk_main_quit();
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static GSourceFuncs FUNCS = {
    .prepare  = as_prepare,
    .check    = as_check,
    .dispatch = as_dispatch,
    .finalize = NULL,
};

GSource *app_source_new(svx_app *app) {
    GSource *s = g_source_new(&FUNCS, sizeof(AppSource));
    AppSource *as = (AppSource *)s;
    as->app = app;
    as->n   = 0;
    reconcile_fds(as);
    return s;
}
