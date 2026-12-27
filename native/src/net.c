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
#include <ctype.h>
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
static uint64_t g_listed_at;               // when the list came, 0 never
static char g_follow[256];                 // a friend's server, while the list is asked about it, until
static uint64_t g_follow_until;
static char g_given[256];                  // the server that Infinity's Launcher wrote into the settings for this start
static atomic_int g_measuring, g_none_answers;
static atomic_ullong g_looked_at;          // when a page last showed the list, 0 never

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

static void measure(void *arg);
static int looked_at(void);
void net_look(void) {
    const int news = !looked_at();
    atomic_store(&g_looked_at, plat_ms());
    Infinity *inf = net_hold();
    if (!inf) return;
    infinity_browse(inf);
    net_release();
    plat_lock(&g_lock);
    const int there = g_nservers > 0;
    plat_unlock(&g_lock);
    if (news && there && !atomic_exchange(&g_measuring, 1) && !plat_thread_start(measure, NULL)) atomic_store(&g_measuring, 0);
}

int net_none_answers(void) { return atomic_load(&g_none_answers); }

static void choose_first(void *address);
static void choose_instead(void *address);

// 1 while nobody has chosen where to play: no server in the settings, and none of the developer's.
static int no_server_yet(void) {
    char seat[256];
    return !g_cfg.server_set && !g_cfg.ticket[0] && !own_seat(seat, sizeof seat);
}

static int listed(const char *address) {   // g_lock held
    for (int i = 0; i < g_nservers; i++)
        if (!strcmp(g_servers[i].address, address)) return 1;
    return 0;
}

static int private_v4(unsigned a, unsigned b) {   // its first two numbers. 100.64.0.0/10: a provider's or a VPN's own network
    return a == 127 || a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) || (a == 169 && b == 254) || (a == 100 && b >= 64 && b <= 127);
}
int net_private(const char *address) {
    char host[256];
    unsigned a, b, c, d;
    const char *p = strstr(address, "://");
    p = p ? p + 3 : address;
    if (*p == '[') {
        size_t n = 0;
        for (p++; *p && *p != ']' && n + 1 < sizeof host; p++) host[n++] = (char)tolower((unsigned char)*p);
        host[n] = 0;
        if (!strcmp(host, "::1")) return 1;
        const char *v4 = !strncmp(host, "::ffff:", 7) ? host + 7 : !strncmp(host, "0:0:0:0:0:ffff:", 15) ? host + 15 : NULL;
        if (v4) {   // an IPv4 address in IPv6's clothes, with dots or as two numbers
            int end = 0;
            if (sscanf(v4, "%x:%x%n", &a, &b, &end) == 2 && end && !v4[end]) return private_v4(a >> 8 & 255, a & 255);
            return sscanf(v4, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 && private_v4(a, b);
        }
        return strcspn(host, ":") == 4 && (!strncmp(host, "fc", 2) || !strncmp(host, "fd", 2) || (!strncmp(host, "fe", 2) && strchr("89ab", host[2])));
    }
    size_t n = 0;
    for (; *p && !strchr(":/?#", *p) && n + 1 < sizeof host; p++) host[n++] = (char)tolower((unsigned char)*p);
    while (n && host[n - 1] == '.') n--;
    host[n] = 0;
    if (host[strspn(host, "0123456789.")] == 0 && sscanf(host, "%u.%u.%u.%u", &a, &b, &c, &d) == 4)
        return private_v4(a, b);
    if (!strchr(host, '.')) return 1;
#ifdef SFMP_TESTING
    if (!strcmp(host, "public.localhost") || !strcmp(host, "was.localhost")) return 0;   // servers out there, for the tests
#endif
    static const char *const kHome[] = {".local", ".localhost", ".lan", ".home.arpa", ".internal"};
    n = strlen(host);
    for (int i = 0; i < (int)(sizeof kHome / sizeof kHome[0]); i++) {
        const size_t k = strlen(kHome[i]);
        if (n > k && !strcmp(host + n - k, kHome[i])) return 1;
    }
    return 0;
}

// 1 when the server in use doesn't answer, and it is not one that has to stay: the developer's, the one Infinity's Launcher
// wrote, the one the player typed, or one at home (0.4.0 didn't note who typed it). Whether it is in the list is another
// question: gone() asks both.
static int silent(char *base, size_t cap) {
    char v[256], typed[256];
    if (g_cfg.server_set || own_setting(NULL, "SFMP_SEAT", v, sizeof v) || own_stood_in_for(v, sizeof v) || !seat_silent()) return 0;
    if (!own_setting("seat", NULL, v, sizeof v) || !seatapi_base(v, base, cap) || !strcmp(base, g_given) || net_private(base)) return 0;
    return !(own_setting("seat_typed", NULL, v, sizeof v) && seatapi_base(v, typed, sizeof typed) && !strcmp(typed, base));
}
static int gone(char *base, size_t cap) {
    if (!silent(base, cap)) return 0;
    plat_lock(&g_lock);
    const int r = g_listed_at && !g_list_failed && plat_ms() - g_listed_at < 60000 && !listed(base);
    plat_unlock(&g_lock);
    return r;
}

static int looked_at(void) {
    const uint64_t at = atomic_load(&g_looked_at);
    return at && plat_ms() - at < 15000;
}

// How far the servers are; and a player who has none yet gets the nearest official one. It also stands in for a server that
// is gone: maybe that is only starting again, so it stays the player's and is asked first at the next start. But an address
// that the official server had before is given up for its new one.
static void measure(void *arg) {
    (void)arg;
    static NetServer s[NET_SERVERS];
    int n = net_servers(s, NET_SERVERS, NULL);
    for (int i = 0; i < n && i < 20 && !atomic_load(&g_stop); i++) {
        if (!s[i].official && !looked_at()) continue;   // the community's only for a player who looks at the list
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
    char old[256];
    const int none = no_server_yet();
    if ((none || gone(old, sizeof old)) && !atomic_load(&g_stop)) {
        const char *best = NULL;
        n = net_servers(s, NET_SERVERS, NULL);
        for (int i = 0; i < n && !best; i++)
            if (s[i].official && s[i].ms >= 0) best = s[i].address;   // one that answers
        if (best) net_post_text(none ? choose_first : choose_instead, best);
        atomic_store(&g_none_answers, !best);
    }
    atomic_store(&g_measuring, 0);
    ui_invalidate();
}

// ---- to a friend's server
// Infinity tells what the friend's game says of itself: any address. The player's server changes for one that is in the
// server list and for no other; whoever trusts another one types its address.
static void follow_job(void *address);
static void here_job(void *address);

// Friends with an older version name an address that the official server had before. It is the list's official one now, if
// that has just one.
static const char *now_called(const char *base) {   // g_lock held
    const char *official = NULL;
    if (listed(base) || !own_was_official(base)) return base;
    for (int i = 0; i < g_nservers; i++) {
        if (!g_servers[i].official) continue;
        if (official) return base;
        official = g_servers[i].address;
    }
    return official ? official : base;
}
int net_same(const char *address, const char *other) {
    plat_lock(&g_lock);
    const int r = !strcmp(now_called(address), now_called(other));
    plat_unlock(&g_lock);
    return r;
}

static void say_here(void) {
    friends_note(sfmp_tr(NULL, K("sfmp.server.here", "You are on that server already. Look for your friend in the game.")));
}
static void not_followed(const char *key, const char *en, const char *server) {
    char text[480];
    if (!friends_shown()) {
        sfmp_notice(15, key, en, "server", server, NULL);
        return;
    }
    sfmp_trf(NULL, text, sizeof text, key, en, "server", server, NULL);
    friends_note(text);
}

// The list came (failed: it can't be read), or no answer did.
static void follow_go_on(int came, int failed) {
    char base[256], to[256], seat[256], mine[256] = "", at[256];
    if (own_seat(seat, sizeof seat)) seatapi_base(seat, mine, sizeof mine);
    plat_lock(&g_lock);
    const int late = plat_ms() >= g_follow_until;
    snprintf(base, sizeof base, "%s", came || late ? g_follow : "");
    snprintf(to, sizeof to, "%s", now_called(base));
    const int there = listed(to), here = !strcmp(to, now_called(mine));
    if (base[0]) g_follow[0] = 0;
    plat_unlock(&g_lock);
    if (!base[0]) return;
    if (here || (came && !failed && there)) {
        const int state = seat_status(at, sizeof at, NULL, 0, NULL, 0);
        if (!here) net_post_text(follow_job, to);
        else if (strcmp(at, mine)) net_post_text(follow_job, mine);   // chosen for the next start
        else if (state == SEAT_SEATED) say_here();
        else net_post_text(here_job, mine);
        return;
    }
    sfmp_log("server: a friend's, %s, is not taken: %s", base, came && !failed ? "it isn't in the server list" : "the server list can't be read");
    if (came && !failed)
        not_followed(K("sfmp.server.not_listed", "Your friend plays on {server}, which isn't in the server list. If you trust it, type its "
                                                 "address under Server on ONLINE > Account."), base);
    else
        not_followed(K("sfmp.server.not_checked", "Your friend plays on {server}, and the server list can't be read right now to look it up. "
                                                  "Try again in a moment."), base);
}

static void follow(Infinity *inf, const char *address) {
    char base[256], seat[256], mine[256] = "";
    if (!seatapi_base(address, base, sizeof base)) {
        sfmp_log("server: a friend's is not taken: no server address");
        not_followed(K("sfmp.server.bad", "That isn't a server address."), "");
        return;
    }
    if (own_seat(seat, sizeof seat)) seatapi_base(seat, mine, sizeof mine);
    plat_lock(&g_lock);
    const int fresh = !strcmp(mine, base) || (g_listed_at && plat_ms() - g_listed_at < 60000 && listed(now_called(base)));
    snprintf(g_follow, sizeof g_follow, "%s", base);
    g_follow_until = plat_ms() + 20000;
    plat_unlock(&g_lock);
    if (fresh) follow_go_on(1, 0);
    else infinity_browse(inf);   // on_listings goes on
}

// The list's official servers are remembered (own.h). A list without any forgets none: the server may be starting again.
static void remember_officials(const NetServer *s, int n) {
    char list[OWN_OFFICIALS_MAX] = "";
    size_t len = 0;
    for (int i = 0; i < n; i++) {
        const size_t more = strlen(s[i].address) + (len != 0);
        if (!s[i].official || strchr(s[i].address, ',') || len + more >= sizeof list) continue;
        len += (size_t)snprintf(list + len, sizeof list - len, "%s%s", len ? "," : "", s[i].address);
    }
    if (!len) {
        for (int i = 0; i < n && !len; i++) len = own_official(s[i].address);   // but not one that is none any more
        if (!len) return;
    }
    if (own_officials(list)) net_apply();   // an account that is kept for the server in use may be found now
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
        g_listed_at = plat_ms();
    }
    plat_unlock(&g_lock);
    if (!e->error) remember_officials(fresh, k);
    follow_go_on(1, e->error != 0);
    if (e->error) sfmp_log("infinity: the server list can't be read: %s", e->text);
    if (!e->error && !k) atomic_store(&g_none_answers, 1);
    if (k && !atomic_exchange(&g_measuring, 1) && !plat_thread_start(measure, NULL)) atomic_store(&g_measuring, 0);
}

// What came of it: on the Account page, and where the player followed a friend from.
static void chosen(int followed, const char *text) {
    net_note_set(text);
    if (!followed) return;
    if (friends_shown()) friends_note(text);
    else if (g_api->notice) g_api->notice(text, 10);
}

// On the page; typed there; to a friend; for one that is gone, until the game ends; the same one at its new address.
enum { CHOSEN, TYPED, FOLLOWED, STANDS_IN, MOVED };
static void choose(const char *address, int how) {
    char base[256], seat[256], before[256] = "";
    const int followed = how == FOLLOWED;
    SeatApiStatus st;
    memset(&st, 0, sizeof st);
    if (!seatapi_base(address, base, sizeof base)) {
        chosen(followed, sfmp_tr(NULL, K("sfmp.server.bad", "That isn't a server address.")));
        return;
    }
    SeatApiResult r = seatapi_status(base, &st);
    free(st.lobby_ca);
    if (r.status != 200 || !st.lobby[0]) {
        sfmp_log("server: %s is not taken (%d %s)", base, r.status, r.code);
        if (how == STANDS_IN || how == MOVED) return;
        chosen(followed, r.status ? sfmp_tr(NULL, K("sfmp.server.not_ours", "That server isn't one for this game."))
                                  : sfmp_tr(NULL, K("sfmp.server.offline", "No server answers there.")));
        return;
    }
    char named[340];
    snprintf(named, sizeof named, "%s%s%s%s", st.name, st.name[0] ? " (" : "", base, st.name[0] ? ")" : "");
    if (own_seat(seat, sizeof seat)) seatapi_base(seat, before, sizeof before);
    if (how == STANDS_IN) {
        own_stand_in(base);
        if (seat_apply() < 0) {   // the game went online meanwhile
            own_stand_in(NULL);
            return;
        }
        sfmp_log("server: %s (%s) stands in for %s until the game ends", base, st.name, before);
        sfmp_notice(15, K("sfmp.server.stands_in_now", "SpaceAnimalsMP: {old} doesn't answer right now. You play on {server} for now. The next start of the game asks {old} first."),
                    "old", before, "server", named, NULL);
        ui_invalidate();
        return;
    }
    net_note_set(NULL);
    if (how == MOVED) own_moved(base, st.identity);
    else own_select(base, st.identity);
    own_stand_in(NULL);
    const int typed = how == TYPED || (followed && !strcmp(before, base) && own_setting("seat_typed", NULL, seat, sizeof seat) && !strcmp(seat, base));
    if (own_setting("seat_typed", NULL, seat, sizeof seat) ? !typed || strcmp(seat, base) : typed)
        own_setting_set("seat_typed", typed ? base : NULL);
    atomic_store(&g_none_answers, 0);
    sfmp_log("server: %s (%s) is chosen", base, st.name);
    if (seat_status(seat, sizeof seat, NULL, 0, NULL, 0) == SEAT_SEATED && !strcmp(seat, base) && followed) say_here();
    if (seat_apply() < 0)
        sfmp_notice(10, K("sfmp.server.next_start", "SpaceAnimalsMP: you are online already. The next start of the game uses {server}."),
                     "server", st.name[0] ? st.name : base, NULL);
    else if ((followed || how == MOVED) && strcmp(before, base))
        sfmp_notice(10, K("sfmp.server.now", "SpaceAnimalsMP: you play on {server} now."), "server", named, NULL);
    ui_invalidate();
}

static void choose_job(void *address) {
    choose(address, CHOSEN);
    free(address);
}
static void typed_job(void *address) {
    choose(address, TYPED);
    free(address);
}
static void follow_job(void *address) {
    choose(address, FOLLOWED);
    free(address);
}
static void here_job(void *address) {   // the server in use, which nobody is seated on: does it answer?
    SeatApiStatus st;
    memset(&st, 0, sizeof st);
    if (!seatapi_status(address, &st).status) chosen(1, sfmp_tr(NULL, K("sfmp.server.offline", "No server answers there.")));
    free(st.lobby_ca);
    free(address);
}
static void choose_first(void *address) {
    if (no_server_yet()) choose(address, CHOSEN);   // else the player was quicker
    free(address);
}
static void choose_instead(void *address) {
    char old[256];
    if (gone(old, sizeof old)) {   // still
        sfmp_log("server: %s doesn't answer and isn't in the server list", old);
        plat_lock(&g_lock);
        const int moved = !strcmp(now_called(old), address);
        plat_unlock(&g_lock);
        choose(address, moved ? MOVED : STANDS_IN);
    }
    free(address);
}

void net_choose(const char *address, int typed) { net_post_text(typed ? typed_job : choose_job, address); }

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
        if (e->text[0]) follow(inf, e->text);
        else sfmp_log("infinity: asked to play in a room, which this game has none of");
        break;
    case INFINITY_EV_ASKED:
        friends_asked(e->name, e->error == INFINITY_OK, "", e->text);
        break;
    default: break;
    }
    ui_invalidate();
}

// While there is no server to play on, the list is asked for again: after 15 s, and twice as long each time up to 2 minutes.
// Up to a quarter less by chance, or all the players would ask at once when a server comes back.
uint32_t net_again_ms(uint32_t *wait) {
    uint32_t r = 0;
    *wait = !*wait ? 15000 : *wait >= 60000 ? 120000 : *wait * 2;
    if (!plat_random(&r, sizeof r)) r = (uint32_t)plat_ms();
    return *wait - r % (*wait / 4);
}

static void events(void *arg) {
    Infinity *inf = arg;
    uint64_t from = plat_ms(), again = 0, checked = 0;
    uint32_t wait = 0;
    char old[256];
    while (!atomic_load(&g_stop)) {
        if (!atomic_load(&g_known) && plat_ms() - from > 2000) {   // nothing to tell: nobody is signed in
            atomic_store(&g_known, 1);
            ui_nav_sync();
        }
        if (plat_ms() - checked > 500) {
            checked = plat_ms();
            const int gone_quiet = silent(old, sizeof old);
            if (!gone_quiet && !no_server_yet()) {
                wait = 0, again = 0;
            } else if (!again || checked >= again) {
                if (again || gone_quiet) infinity_browse(inf);   // (without a server, net_start has just asked)
                again = checked + net_again_ms(&wait);
            }
        }
        follow_go_on(0, 0);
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
    g_njobs = 0, g_nservers = 0, g_list_failed = 0, g_listed_at = 0;
    g_follow[0] = 0, g_unreadable[0] = 0;
    atomic_store(&g_none_answers, 0);
    atomic_store(&g_looked_at, 0);
    own_stand_in(NULL);
    net_note_set(NULL);
    // What Infinity's Launcher wrote is where the player goes: it is asked for the server on its own pages
    char seat[256], by[8];
    g_given[0] = 0;
    if (plat_getenv("INFINITY_LAUNCHER", by, sizeof by) && by[0] && own_setting("seat", NULL, seat, sizeof seat)) seatapi_base(seat, g_given, sizeof g_given);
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
