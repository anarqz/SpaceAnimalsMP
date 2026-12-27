// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// Infinity: the player's account, friends, invitations and the list of servers (infinity-sdk). Its library,
// infinity.dll or libinfinity.so in the mod's folder, is loaded while the game runs. Two threads: one hands out what
// Infinity tells, one does what waits on a server.
#include "net.h"
#include "infinity_load.h"
#include "plat.h"
#include "ui_online.h"
#include "seatapi.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SFMP_APP_ID
#error "native/build_plugin.py gives the App ID"
#endif

static void *g_library;
static Infinity *_Atomic g_inf;
static atomic_int g_users, g_stop, g_missing, g_known;
static PlatThread *g_events;

// ---- the worker
#ifdef SFMP_TESTING
enum { STOP_MS = 30000 };   // the tests start it again in the same process
#else
enum { STOP_MS = 1500 };
#endif
enum { JOBS = 32 };
typedef struct Job { void (*run)(void *); void *arg; } Job;
static Job g_jobs[JOBS];
static int g_njobs;
static PlatLock g_jobs_lock = PLAT_LOCK_INIT;
static PlatEvent *g_jobs_there;
static atomic_int g_working;

static void worker(void *arg) {
    (void)arg;
    while (!atomic_load(&g_stop)) {
        Job j = {0};
        plat_lock(&g_jobs_lock);
        if (g_njobs) {
            j = g_jobs[0];
            memmove(g_jobs, g_jobs + 1, (size_t)--g_njobs * sizeof g_jobs[0]);
        }
        plat_unlock(&g_jobs_lock);
        if (!j.run) {
            plat_event_wait(g_jobs_there, 500);
            continue;
        }
        j.run(j.arg);
    }
    atomic_store(&g_working, 0);
}

int net_post(void (*job)(void *), void *arg) {
    plat_lock(&g_jobs_lock);
    int ok = g_jobs_there && !atomic_load(&g_stop) && g_njobs < JOBS;
    if (ok) g_jobs[g_njobs++] = (Job){job, arg};
    plat_unlock(&g_jobs_lock);
    if (ok) plat_event_set(g_jobs_there);
    return ok;
}

int net_post_text(void (*job)(void *), const char *text) {
    size_t n = strlen(text) + 1;
    char *copy = malloc(n);
    if (!copy) return 0;
    memcpy(copy, text, n);
    if (net_post(job, copy)) return 1;
    free(copy);
    return 0;
}

// ---- what there is to say
static PlatLock g_lock = PLAT_LOCK_INIT;   // everything below
static char g_note[256], g_pass_why[256];
static char g_unreadable[200];             // why the account file cannot be read; "": it can
static NetServer g_servers[NET_SERVERS];
static int g_nservers, g_list_failed;
static atomic_int g_measuring;

int net_note(char *text, size_t cap) {
    plat_lock(&g_lock);
    snprintf(text, cap, "%s", g_note);
    plat_unlock(&g_lock);
    return text[0] != 0;
}
void net_note_set(const char *text) {
    plat_lock(&g_lock);
    snprintf(g_note, sizeof g_note, "%s", text ? text : "");
    plat_unlock(&g_lock);
    ui_invalidate();
}

// ---- the library
void *net_library(void) { return g_library; }
int net_missing(void) { return atomic_load(&g_missing); }
int net_known(void) { return atomic_load(&g_known) || net_missing(); }

Infinity *net_hold(void) {
    atomic_fetch_add(&g_users, 1);
    Infinity *inf = atomic_load(&g_inf);
    if (!inf) atomic_fetch_sub(&g_users, 1);
    return inf;
}
void net_release(void) { atomic_fetch_sub(&g_users, 1); }

// The library looks at an account file that it cannot read every few seconds, and says each time that it can't: said once.
static void on_log(void *user, const char *line) {
    static const char kUnreadable[] = "the Infinity account cannot be read: ";
    (void)user;
    if (!strncmp(line, kUnreadable, sizeof kUnreadable - 1)) {
        const char *why = line + sizeof kUnreadable - 1;
        plat_lock(&g_lock);
        const int again = !strncmp(g_unreadable, why, sizeof g_unreadable - 1);
        snprintf(g_unreadable, sizeof g_unreadable, "%s", why);
        plat_unlock(&g_lock);
        if (again) return;
        ui_invalidate();
    }
    sfmp_log("infinity: %s", line);
}

int net_unreadable(char *why, size_t cap) {
    plat_lock(&g_lock);
    snprintf(why, cap, "%s", g_unreadable);
    plat_unlock(&g_lock);
    return why[0] != 0;
}

int net_player(char *name, size_t cap) {
    Infinity *inf = net_hold();
    if (name && cap) name[0] = 0;
    if (!inf) return 0;
    InfinityAccount a = {.size = sizeof a};
    int in = infinity_account(inf, &a) == INFINITY_OK && a.state == INFINITY_SIGNED_IN && a.name[0];
    net_release();
    if (in && name && cap) snprintf(name, cap, "%s", a.name);
    return in;
}

int net_pass(const char *server, char *out, size_t cap, const atomic_int *stop, char *why, size_t why_cap) {
    int r = INFINITY_WAIT;
    plat_lock(&g_lock);
    g_pass_why[0] = 0;
    plat_unlock(&g_lock);
    for (uint64_t from = plat_ms(); r == INFINITY_WAIT && plat_ms() - from < 30000 && !atomic_load(stop);) {
        Infinity *inf = net_hold();
        if (!inf) return INFINITY_E_SIGNED_OUT;
        r = infinity_server_pass(inf, server, out, (uint32_t)cap);
        net_release();
        // Just after a sign-in it knows the player a moment before it has passes for them
        if (r == INFINITY_E_SIGNED_OUT && plat_ms() - from < 3000 && net_player(NULL, 0)) r = INFINITY_WAIT;
        if (r == INFINITY_WAIT) plat_sleep_ms(50);
    }
    if (r == INFINITY_WAIT) r = INFINITY_E_OFFLINE;
    if (r != INFINITY_OK) {
        plat_sleep_ms(100);   // the event with the words for it
        plat_lock(&g_lock);
        snprintf(why, why_cap, "%s", g_pass_why);
        plat_unlock(&g_lock);
    }
    return r;
}

void net_playing_on(const char *server) {
    Infinity *inf = net_hold();
    if (!inf) return;
    infinity_playing_on(inf, server);
    net_release();
}

// ---- the servers
static int nearer(const void *x, const void *y) {
    const NetServer *a = x, *b = y;
    if (a->official != b->official) return a->official ? -1 : 1;
    unsigned da = (unsigned)a->ms, db = (unsigned)b->ms;   // -1, not known, is the farthest
    return da != db ? (da < db ? -1 : 1) : strcmp(a->name, b->name);
}

int net_servers(NetServer *out, int cap, int *failed) {
    plat_lock(&g_lock);
    int n = g_nservers < cap ? g_nservers : cap;
    memcpy(out, g_servers, (size_t)n * sizeof *out);
    if (failed) *failed = g_list_failed;
    plat_unlock(&g_lock);
    return n;
}

void net_look(void) {
    Infinity *inf = net_hold();
    if (!inf) return;
    infinity_browse(inf);
    net_release();
}

static void choose_job(void *address);

// 1 while nobody has chosen where to play: no server in the settings, and none of the developer's.
static int no_server_yet(void) {
    char seat[256];
    return !g_cfg.server_set && !g_cfg.ticket[0] && !own_setting("seat", "SFMP_SEAT", seat, sizeof seat);
}

// How far the servers are; and a player who has none yet gets the nearest official one.
static void measure(void *arg) {
    (void)arg;
    static NetServer s[NET_SERVERS];
    int n = net_servers(s, NET_SERVERS, NULL);
    for (int i = 0; i < n && i < 20 && !atomic_load(&g_stop); i++) {
        int ms = -1;
        for (int k = 0; k < 2; k++)   // the first one connects
            if (seatapi_ping(s[i].address, 1500, &ms).status / 100 != 2) {
                ms = -1;
                break;
            }
        plat_lock(&g_lock);
        for (int k = 0; k < g_nservers; k++)
            if (!strcmp(g_servers[k].address, s[i].address)) g_servers[k].ms = ms;
        qsort(g_servers, (size_t)g_nservers, sizeof g_servers[0], nearer);
        plat_unlock(&g_lock);
    }
    if (no_server_yet() && !atomic_load(&g_stop)) {
        const char *best = NULL;
        n = net_servers(s, NET_SERVERS, NULL);
        for (int i = 0; i < n && !best; i++)
            if (s[i].official && s[i].ms >= 0) best = s[i].address;   // one that answers
        // The list can't be read: Infinity's players still find the official server. On another network it is not theirs.
        if (!best && !plat_getenv("INFINITY_BEHOLDER", NULL, 0) && !plat_getenv("INFINITY_IDENTITY", NULL, 0)) best = SEATAPI_DEFAULT_SERVER;
        if (best && best[0]) net_post_text(choose_job, best);
    }
    atomic_store(&g_measuring, 0);
    ui_invalidate();
}

static void on_listings(Infinity *inf, const InfinityEvent *e) {
    static InfinityListing all[NET_SERVERS];
    memset(all, 0, sizeof all);
    all[0].size = sizeof all[0];
    int n = e->error ? 0 : infinity_listings(inf, all, NET_SERVERS), k = 0;
    static NetServer fresh[NET_SERVERS];
    for (int i = 0; i < n && i < NET_SERVERS; i++) {
        NetServer *s = &fresh[k];
        if (all[i].kind != INFINITY_LISTING_SERVER || !seatapi_base(all[i].address, s->address, sizeof s->address)) continue;
        snprintf(s->name, sizeof s->name, "%s", all[i].name);
        snprintf(s->region, sizeof s->region, "%s", all[i].region);
        s->players = all[i].players, s->max_players = all[i].max_players, s->official = all[i].official;
        s->ms = -1;
        k++;
    }
    plat_lock(&g_lock);
    g_list_failed = e->error != 0;
    if (!e->error) {
        for (int i = 0; i < k; i++)
            for (int j = 0; j < g_nservers; j++)
                if (!strcmp(fresh[i].address, g_servers[j].address)) fresh[i].ms = g_servers[j].ms;
        memcpy(g_servers, fresh, (size_t)k * sizeof fresh[0]);
        g_nservers = k;
        qsort(g_servers, (size_t)k, sizeof g_servers[0], nearer);
    }
    plat_unlock(&g_lock);
    if (e->error) sfmp_log("infinity: the server list can't be read: %s", e->text);
    if ((k || no_server_yet()) && !atomic_exchange(&g_measuring, 1) && !plat_thread_start(measure, NULL)) atomic_store(&g_measuring, 0);
}

static void choose(const char *address) {
    char base[256];
    SeatApiStatus st;
    memset(&st, 0, sizeof st);
    if (!seatapi_base(address, base, sizeof base)) {
        net_note_set(sfmp_tr(NULL, K("sfmp.server.bad", "That isn't a server address.")));
        return;
    }
    SeatApiResult r = seatapi_status(base, &st);
    free(st.lobby_ca);
    if (r.status != 200 || !st.lobby[0]) {
        sfmp_log("server: %s is not taken (%d %s)", base, r.status, r.code);
        net_note_set(r.status ? sfmp_tr(NULL, K("sfmp.server.not_ours", "That server isn't one for this game."))
                              : sfmp_tr(NULL, K("sfmp.server.offline", "No server answers there.")));
        return;
    }
    net_note_set(NULL);
    own_select(base, st.identity);
    sfmp_log("server: %s (%s) is chosen", base, st.name);
    char here[256];
    if (seat_status(here, sizeof here, NULL, 0, NULL, 0) == SEAT_SEATED && !strcmp(here, base))
        friends_note(sfmp_tr(NULL, K("sfmp.server.here", "You are on that server already. Look for your friend in the game.")));
    if (seat_apply() < 0)
        sfmp_notice(10, K("sfmp.server.next_start", "SpaceAnimalsMP: you are online already. The next start of the game uses {server}."),
                     "server", st.name[0] ? st.name : base, NULL);
    ui_invalidate();
}

static void choose_job(void *address) {
    choose(address);
    free(address);
}

void net_choose(const char *address) { net_post_text(choose_job, address); }

// ---- what Infinity tells
static void apply_job(void *arg) {
    (void)arg;
    static char told[33];   // whom the game's next start is for, as the player knows already
    if (seat_apply() >= 0) {
        told[0] = 0;
        return;
    }
    char base[256], seated[32], now[32] = "-";
    seat_status(base, sizeof base, seated, sizeof seated, NULL, 0);
    if (seat_kind() == SEAT_KIND_OWN) {
        OwnAccount own;
        if (own_read(base, &own)) snprintf(now, sizeof now, "%s", own.name);
        memset(&own, 0, sizeof own);
    } else {
        char name[32];
        if (net_player(name, sizeof name)) snprintf(now, sizeof now, "%s", name);
    }
    if (!strcmp(now, seated) || !strcmp(now, told)) return;   // it is the server that changed: choose_job says so
    snprintf(told, sizeof told, "%s", now);
    sfmp_notice(10, K("sfmp.account.next_start", "SpaceAnimalsMP: you are online already. The change to your account counts from the next start of the game."), NULL);
}

void net_apply(void) { net_post(apply_job, NULL); }

// friend_add names that Infinity was asked for by itself, and anything the drawer asked: friends.c knows which it was
static void on_event(Infinity *inf, const InfinityEvent *e) {
    static uint32_t was = ~0u;
    switch (e->kind) {
    case INFINITY_EV_ACCOUNT: {
        InfinityAccount a = {.size = sizeof a};
        infinity_account(inf, &a);
        if (a.state != was) sfmp_log("infinity: account state %u%s%s", (unsigned)a.state, a.message[0] ? ": " : "", a.message);
        was = a.state;
        if (a.state == INFINITY_SIGNED_IN || a.state == INFINITY_SIGNED_OUT) {
            plat_lock(&g_lock);
            g_unreadable[0] = 0;
            plat_unlock(&g_lock);
        }
        atomic_store(&g_known, 1);
        net_apply();
        friends_changed();
        ui_nav_sync();
        break;
    }
    case INFINITY_EV_FRIENDS: friends_changed(); break;
    case INFINITY_EV_INVITE: ui_friends_invited(e->name, e->text); break;
    case INFINITY_EV_LISTINGS: on_listings(inf, e); break;
    case INFINITY_EV_PASS:
        if (e->error && !strstr(e->text, "://")) {   // the reason, or only which server it is about
            plat_lock(&g_lock);
            snprintf(g_pass_why, sizeof g_pass_why, "%s", e->text);
            plat_unlock(&g_lock);
        }
        break;
    case INFINITY_EV_PLAY:
        if (e->text[0]) net_choose(e->text);
        else sfmp_log("infinity: asked to play in a room, which this game has none of");
        break;
    case INFINITY_EV_ASKED:
        friends_asked(e->name, e->error == INFINITY_OK, "", e->text);
        break;
    default: break;
    }
    ui_invalidate();
}

static void events(void *arg) {
    Infinity *inf = arg;
    uint64_t from = plat_ms(), again = from + 30000;
    while (!atomic_load(&g_stop)) {
        if (!atomic_load(&g_known) && plat_ms() - from > 2000) {   // nothing to tell: nobody is signed in
            atomic_store(&g_known, 1);
            ui_nav_sync();
        }
        if (plat_ms() >= again) {   // still no server to play on: the list may be there now
            if (no_server_yet()) infinity_browse(inf);
            again = plat_ms() + 30000;
        }
        InfinityEvent e = {.size = sizeof e};
        while (infinity_poll(inf, &e)) {
            on_event(inf, &e);
            e.size = sizeof e;
        }
        plat_sleep_ms(50);
    }
}

void net_start(void) {
    atomic_store(&g_stop, 0);
    atomic_store(&g_missing, 0);
    atomic_store(&g_known, 0);
    g_njobs = 0, g_nservers = 0, g_list_failed = 0;
    net_note_set(NULL);
    if (!g_jobs_there) g_jobs_there = plat_event_new(0);
    atomic_store(&g_working, 1);
    if (!g_jobs_there || !plat_thread_start(worker, NULL)) {
        atomic_store(&g_working, 0);
        sfmp_log("net: no worker thread");
    }

    char path[SFMP_PATH + 20], folder[SFMP_PATH], version[64];
#ifdef _WIN32
    snprintf(path, sizeof path, "%s/infinity.dll", sfmp_folder());
#else
    snprintf(path, sizeof path, "%s/libinfinity.so", sfmp_folder());
#endif
    g_library = sfmp_dl_open(path);
    if (!infinity_load(g_library, plat_dl_sym)) {
        sfmp_log("infinity: %s is missing or too old (%lu): no Infinity account, friends or server list", path, plat_last_error());
        atomic_store(&g_missing, 1);
        if (!atomic_exchange(&g_measuring, 1) && !plat_thread_start(measure, NULL)) atomic_store(&g_measuring, 0);
        return;
    }
    // The game's own key: with the mod's data. A second copy of the game on this computer is another player's.
    if (!sfmp_data_folder(folder, sizeof folder)) {   // no HOME: with the mod itself
        snprintf(folder, sizeof folder, "%s", sfmp_folder());
        sfmp_log("infinity: this computer names no folder for the mod's data: its own is taken");
    }
    if (g_cfg.slot > 1) {
        size_t n = strlen(folder);
        snprintf(folder + n, sizeof folder - n, "/player%d", g_cfg.slot);
        if (!plat_getenv("INFINITY_ACCOUNTS_DIR", NULL, 0)) sfmp_env_folder_set("INFINITY_ACCOUNTS_DIR", folder);
    }
    plat_mkdirs(folder);
    snprintf(version, sizeof version, "%s", SFMP_VERSION);
    InfinityConfig c = {.size = sizeof c, .app_key = SFMP_APP_ID, .version = version, .data_folder = folder, .log = on_log};
    Infinity *inf = NULL;
    int r = infinity_open(&c, &inf);
    if (r != INFINITY_OK) {
        sfmp_log("infinity: it could not start (%d)", r);
        atomic_store(&g_missing, 1);
        return;
    }
    atomic_store(&g_inf, inf);
    g_events = plat_thread_new(events, inf);
    infinity_browse(inf);
}

void net_stop(void) {
    atomic_store(&g_stop, 1);
    if (g_jobs_there) plat_event_set(g_jobs_there);
    Infinity *inf = atomic_exchange(&g_inf, NULL);
    // A request on its way ends with its own timeout: the game does not wait for all of it.
    for (int t = 0; (atomic_load(&g_working) || atomic_load(&g_measuring)) && t < STOP_MS; t += 10) plat_sleep_ms(10);
    if (!inf) return;
    if (g_events) plat_thread_join(g_events);
    g_events = NULL;
    for (int t = 0; atomic_load(&g_users) && t < 500; t += 10) plat_sleep_ms(10);
    if (atomic_load(&g_users)) return;   // somebody is still in a call: the process ends without the goodbye
    infinity_playing_on(inf, NULL);
    infinity_close(inf);
}
