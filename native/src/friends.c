// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// The player's friends, one list for the drawer (ui_friends.c), the invitation picker (invite.c) and the toasts: Infinity's
// (net.c), or a server's own (own.c). One thread looks at them when something changed, and now and then. An action is one
// at a time; how it ended is the view's note until the next one.
//
// The setting friend_add (or SFMP_FRIEND_ADD): gamertags to befriend, comma-separated. Each is asked, or their request
// accepted, and leaves the setting once that worked; the others are asked again each minute.
#include "net.h"
#include "infinity_load.h"
#include "plat.h"
#include "ui_online.h"

#include <stdio.h>
#include <string.h>

void invite_friends_set(const SeatApiFriends *f);   // invite.c: the friends for the picker

static PlatLock g_lock = PLAT_LOCK_INIT;   // everything here but the thread's own
static FriendsView g_view;
static struct { int on, sent, action, asked_you; char name[32]; uint64_t at; } g_act;   // what the drawer asked for
static char g_wanted_said[300];            // the last word about friend_add: not said again each minute
static uint64_t g_viewed;                  // the drawer, the sidebar's entry or the picker was built then
static atomic_int g_fresh;                 // Infinity's list changed, or whose it is
static PlatThread *g_thread;
static PlatEvent *g_wake;
static atomic_int g_stop;

#ifdef SFMP_TESTING
atomic_int friends_test_asked;             // how often the library was asked for the list
#endif

static Infinity *hold(void) {
    static int loaded;
    Infinity *inf = net_hold();
    if (inf && !loaded && !(loaded = infinity_load(net_library(), plat_dl_sym))) {
        net_release();
        return NULL;
    }
    return inf;
}

static int same(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

// ---- the list
static void put(SeatApiFriend *to, const InfinityFriend *f) {
    memset(to, 0, sizeof *to);
    snprintf(to->name, sizeof to->name, "%.*s", SEATAPI_NAME_MAX, f->name);
    snprintf(to->state, sizeof to->state, "%s", f->state == INFINITY_FRIEND_PLAYING ? "playing" : f->state == INFINITY_FRIEND_ONLINE ? "online" : "offline");
    if (f->state == INFINITY_FRIEND_PLAYING) {
        // whom one can follow plays this game; "-" is no game's id: another one
        snprintf(to->game, sizeof to->game, "%s", f->joinable || !strcmp(f->game, INFINITY_PRODUCT_NAME) ? NPLN_PRODUCT_GAME : "-");
        snprintf(to->game_name, sizeof to->game_name, "%.*s", SEATAPI_GAME_NAME_MAX, f->game);
    }
    if (strlen(f->avatar_url) <= SEATAPI_AVATAR_URL_MAX) snprintf(to->avatar_url, sizeof to->avatar_url, "%.*s", SEATAPI_AVATAR_URL_MAX, f->avatar_url);
}

// Asking for the list makes the library ask the network every 4 seconds for a while: only when somebody looks at it, or when
// it said that there is another one. Otherwise the last one stands.
static void from_infinity(FriendsView *v) {
    enum { MOST = SEATAPI_FRIENDS_MAX + 2 * SEATAPI_REQUESTS_MAX };
    static InfinityFriend f[MOST];   // the thread's
    if (net_missing()) return;
    v->state = net_player(v->name, sizeof v->name) ? FRIENDS_ON : FRIENDS_NO_ACCOUNT;
    if (v->state != FRIENDS_ON) return;
    const int read = atomic_exchange(&g_fresh, 0) || friends_shown();
    plat_lock(&g_lock);
    const int keep = !read && g_view.loaded && g_view.infinity && !strcmp(v->name, g_view.name);
    if (keep) v->loaded = 1, v->infinity = 1, v->list = g_view.list, memcpy(v->join, g_view.join, sizeof v->join);
    plat_unlock(&g_lock);
    if (keep) return;
    Infinity *inf = hold();
    if (!inf) return;
    memset(f, 0, sizeof f);
    f[0].size = sizeof f[0];
#ifdef SFMP_TESTING
    atomic_fetch_add(&friends_test_asked, 1);
#endif
    int n = infinity_friends(inf, f, MOST);
    InfinityAccount me = {.size = sizeof me};
    if (infinity_account(inf, &me) == INFINITY_OK && strlen(me.avatar_url) <= SEATAPI_AVATAR_URL_MAX)
        snprintf(v->list.my_avatar_url, sizeof v->list.my_avatar_url, "%.*s", SEATAPI_AVATAR_URL_MAX, me.avatar_url);
    net_release();
    v->loaded = n >= 0, v->infinity = 1;
    SeatApiFriends *l = &v->list;
    for (int i = 0; i < n && i < MOST; i++) {
        if (f[i].state == INFINITY_FRIEND_ASKS_YOU) {
            if (l->nincoming < SEATAPI_REQUESTS_MAX) put(&l->incoming[l->nincoming], &f[i]), l->incoming[l->nincoming++].state[0] = 0;
        } else if (f[i].state == INFINITY_FRIEND_ASKED) {
            if (l->noutgoing < SEATAPI_REQUESTS_MAX) put(&l->outgoing[l->noutgoing], &f[i]), l->outgoing[l->noutgoing++].state[0] = 0;
        } else if (l->nfriends < SEATAPI_FRIENDS_MAX) {
            if (f[i].joinable) snprintf(v->join[l->nfriends], sizeof v->join[0], "%s", f[i].join);
            put(&l->friends[l->nfriends++], &f[i]);
        }
    }
}

static void from_server(FriendsView *v, const char *server) {
    OwnAccount a;
    int has = own_read(server, &a) && a.pin[0];
    snprintf(v->name, sizeof v->name, "%s", has ? a.name : "");
    v->state = !has ? FRIENDS_NO_ACCOUNT : a.consent ? FRIENDS_ON : FRIENDS_NO_CONSENT;
    memset(&a, 0, sizeof a);
    if (v->state != FRIENDS_ON) return;
    v->loaded = own_friends(server, &v->list, friends_shown());
}

// ---- the actions
static int note_of(const char *code, const char *name, const char *text, char *out, size_t cap) {
    static const struct { const char *code; SfmpText say; } kSay[] = {   // a server's own, in the player's language
        {"FRIEND_UNKNOWN", {K("sfmp.friends.e_unknown", "No player named {name} on this server.")}},
        {"FRIEND_SELF", {K("sfmp.friends.e_self", "That is your own gamertag.")}},
        {"FRIEND_EXISTS", {K("sfmp.friends.e_exists", "You and {name} are friends already.")}},
        {"FRIEND_PENDING", {K("sfmp.friends.e_pending", "You already sent {name} a request: they have not answered yet.")}},
        {"FRIEND_LIMIT", {K("sfmp.friends.e_limit", "The friends list is full, or too many requests are waiting.")}},
        {"REQUEST_NOT_FOUND", {K("sfmp.friends.e_gone", "That request is no longer there.")}},
        {"UNREACHABLE", {K("sfmp.own.offline", "The server doesn't answer. Check your connection.")}},
    };
    for (size_t i = 0; i < sizeof kSay / sizeof kSay[0]; i++)
        if (!strcmp(code, kSay[i].code)) return (int)sfmp_trf(NULL, out, cap, kSay[i].say.key, kSay[i].say.en, "name", name, NULL);
    if (text[0]) return snprintf(out, cap, "%s", text);
    return (int)sfmp_trf(NULL, out, cap, K("sfmp.profile.e_refused", "The server refused: {detail}"), "detail", code[0] ? code : "-", NULL);
}

static void done_words(int action, int asked_you, const char *name, char *out, size_t cap) {
    static const SfmpText kNow = {K("sfmp.friends.n_now", "You and {name} are friends now.")};
    static const SfmpText kSent = {K("sfmp.friends.n_sent", "Friend request sent to {name}.")};
    static const SfmpText kDeclined = {K("sfmp.friends.n_declined", "{name}'s request declined.")};
    static const SfmpText kCancelled = {K("sfmp.friends.n_cancelled", "Your request to {name} is cancelled.")};
    static const SfmpText kRemoved = {K("sfmp.friends.n_removed", "{name} is no longer your friend.")};
    const SfmpText *t = action == FRIENDS_ACCEPT || (action == FRIENDS_ADD && asked_you) ? &kNow : action == FRIENDS_ADD ? &kSent
                      : action == FRIENDS_DECLINE ? &kDeclined : action == FRIENDS_CANCEL ? &kCancelled : &kRemoved;
    sfmp_trf(NULL, out, cap, t->key, t->en, "name", name, NULL);
}

static void ended(int note, const char *name, const char *text) {   // g_lock held
    g_view.note = note;
    snprintf(g_view.note_name, sizeof g_view.note_name, "%s", name);
    snprintf(g_view.note_text, sizeof g_view.note_text, "%s", text);
    g_view.acted++;
}

// friend_add without this name
static void wanted_done(const char *name) {
    char list[512], next[512] = "";
    size_t n = 0;
    if (!own_setting("friend_add", NULL, list, sizeof list)) return;
    for (char *at = list; *at;) {
        at += strspn(at, ", ");
        size_t k = strcspn(at, ", ");
        int last = !at[k];
        at[k] = 0;
        if (k && !same(at, name)) n += (size_t)snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", at);
        at += k + !last;
    }
    own_setting_set("friend_add", next);
}

void friends_asked(const char *name, int ok, const char *code, const char *text) {
    char line[300];
    if (!ok) note_of(code, name, text, line, sizeof line);
    plat_lock(&g_lock);
    int mine = g_act.on && same(g_act.name, name), said = 0, friends_now = ok;
    if (mine) {
        if (ok) done_words(g_act.action, g_act.asked_you, g_act.name, line, sizeof line);
        friends_now = ok && (g_act.action == FRIENDS_ADD || g_act.action == FRIENDS_ACCEPT);
        ended(ok ? FRIENDS_NOTE_OK : FRIENDS_NOTE_FAILED, g_act.name, line);
        g_act.on = 0;
    } else if (!ok) {
        said = !strcmp(g_wanted_said, line);
        snprintf(g_wanted_said, sizeof g_wanted_said, "%s", line);
    }
    plat_unlock(&g_lock);
    if (friends_now) seat_friends_changed();
    if (!mine) {   // friend_add's
        if (ok) {
            wanted_done(name);
            sfmp_notice(6, K("sfmp.seat.friend_sent", "SpaceAnimalsMP: friend request to {name} sent (or theirs accepted)"), "name", name, NULL);
        } else if (!said) {
            sfmp_notice(6, K("sfmp.seat.friend_failed", "SpaceAnimalsMP: friend request to {name}: {detail}"), "name", name, "detail", line, NULL);
        }
    }
    friends_changed();
}

// Asks Infinity or the server. 0: not taken now.
static int put_question(const char *name, int remove) {
    if (seat_kind() == SEAT_KIND_OWN) {
        char server[256];
        seat_status(server, sizeof server, NULL, 0, NULL, 0);
        return own_friend(server, name, remove);
    }
    Infinity *inf = hold();
    if (!inf) return 0;
    int r = remove ? infinity_friend_remove(inf, name) : infinity_friend_add(inf, name);
    net_release();
    return r >= 0;
}

void friends_act(int action, const char *name) {
    if (!seatapi_name_ok(name)) return;
    plat_lock(&g_lock);
    int go = !g_act.on;
    if (go) {
        g_act.on = 1, g_act.action = action, g_act.at = plat_ms(), g_act.sent = g_act.asked_you = 0;
        snprintf(g_act.name, sizeof g_act.name, "%s", name);
        for (int i = 0; i < g_view.list.nincoming; i++) g_act.asked_you |= same(g_view.list.incoming[i].name, name);
        g_view.note = FRIENDS_NOTE_NONE;
    }
    plat_unlock(&g_lock);
    if (go) friends_wake();   // the thread asks
}

// What the drawer asked for goes out. 0: it waits (a server's own accounts are asked one question at a time).
static int act_step(void) {
    char name[32];
    plat_lock(&g_lock);
    int waits = g_act.on && !g_act.sent, action = g_act.action;
    snprintf(name, sizeof name, "%s", g_act.name);
    if (waits) g_act.sent = 1;   // before it goes out: the answer may be quick
    plat_unlock(&g_lock);
    if (!waits || put_question(name, action != FRIENDS_ADD && action != FRIENDS_ACCEPT)) return 1;
    plat_lock(&g_lock);
    if (g_act.on && same(g_act.name, name)) g_act.sent = 0;
    plat_unlock(&g_lock);
    return 0;
}

// friend_add's names are asked for. 0: not all of them were taken now (a server's own accounts are busy with another question).
static int wanted(void) {
    char list[512];
    if (!own_setting("friend_add", "SFMP_FRIEND_ADD", list, sizeof list)) return 1;
    static unsigned turn;   // a server's own accounts: one name at a time
    unsigned count = 0, own = seat_kind() == SEAT_KIND_OWN;
    char *names[32];
    for (char *at = list; *at && count < 32;) {
        at += strspn(at, ", ");
        size_t k = strcspn(at, ", ");
        int last = !at[k];
        at[k] = 0;
        if (seatapi_name_ok(at)) names[count++] = at;
        else if (k) sfmp_log("friends: \"%s\" is no gamertag", at);
        at += k + !last;
    }
    if (own && count) names[0] = names[turn % count], count = 1;
    int taken = 1;
    for (unsigned i = 0; i < count; i++) taken &= put_question(names[i], 0);
    turn += (unsigned)taken;
    return taken;
}

// ---- the thread
static void look(void) {
    static FriendsView v;       // the thread's
    static const SeatApiFriends none;
    char server[256];
    memset(&v, 0, sizeof v);
    seat_status(server, sizeof server, NULL, 0, NULL, 0);
    if (seat_kind() == SEAT_KIND_OWN) from_server(&v, server);
    else from_infinity(&v);

    plat_lock(&g_lock);
    if (g_act.on && plat_ms() - g_act.at > 30000) {   // no answer came
        char line[300];
        note_of("UNREACHABLE", g_act.name, "", line, sizeof line);
        ended(FRIENDS_NOTE_FAILED, g_act.name, line);
        g_act.on = 0;
    }
    static uint32_t acted;
    int same_account = !strcmp(v.name, g_view.name);
    if (!same_account) g_view.note = FRIENDS_NOTE_NONE, g_act.on = 0;
    int lists = v.loaded != g_view.loaded || !same_account || memcmp(&v.list, &g_view.list, sizeof v.list);
    int changed = lists || v.state != g_view.state || g_view.acted != acted || memcmp(v.join, g_view.join, sizeof v.join);
    acted = g_view.acted;
    v.note = g_view.note, v.acted = g_view.acted;
    memcpy(v.note_text, g_view.note_text, sizeof v.note_text);
    memcpy(v.note_name, g_view.note_name, sizeof v.note_name);
    g_view = v;
    plat_unlock(&g_lock);
    if (lists) invite_friends_set(v.loaded ? &v.list : &none);
    invite_friends_served(v.loaded);
    if (!changed) return;
    ui_friends_changed();       // what is worth a toast
    ui_nav_sync();              // the requests waiting: the badge
    ui_invalidate();
}

static void friends_thread(void *arg) {
    (void)arg;
    uint64_t wanted_at = 0;
    while (!atomic_load(&g_stop)) {
        look();
        int out = act_step();
        plat_lock(&g_lock);
        int on = g_view.state == FRIENDS_ON && g_view.loaded;
        plat_unlock(&g_lock);
        if (on && plat_ms() >= wanted_at) {
            int taken = wanted(), own = seat_kind() == SEAT_KIND_OWN;
            wanted_at = plat_ms() + (!own ? 60000 : taken ? 15000 : 1000);
        }
        plat_event_wait(g_wake, out ? 1000 : 100);
    }
}

void friends_start(void) {
    if (!g_wake) g_wake = plat_event_new(0);
    plat_lock(&g_lock);
    memset(&g_view, 0, sizeof g_view);
    memset(&g_act, 0, sizeof g_act);
    g_wanted_said[0] = 0, g_viewed = 0;
    atomic_store(&g_fresh, 1);
    plat_unlock(&g_lock);
    atomic_store(&g_stop, 0);
    g_thread = g_wake ? plat_thread_new(friends_thread, NULL) : NULL;
}

void friends_stop(void) {
    atomic_store(&g_stop, 1);
    if (!g_thread) return;
    plat_event_set(g_wake);
    plat_thread_join(g_thread);   // it never waits on the network
    g_thread = NULL;
}

void friends_wake(void) {
    if (g_wake) plat_event_set(g_wake);
}
void friends_changed(void) {
    atomic_store(&g_fresh, 1);
    friends_wake();
}

// ---- for the pages
void friends_view(FriendsView *out) {
    plat_lock(&g_lock);
    *out = g_view;
    out->busy = g_act.on;
    plat_unlock(&g_lock);
}
void friends_looked_at(void) {
    plat_lock(&g_lock);
    g_viewed = plat_ms();
    plat_unlock(&g_lock);
}
int friends_shown(void) {
    plat_lock(&g_lock);
    const int r = g_viewed && plat_ms() - g_viewed < 5000;
    plat_unlock(&g_lock);
    return r;
}

void friends_counts(int *online, int *requests) {
    int n = 0;
    plat_lock(&g_lock);
    for (int i = 0; i < g_view.list.nfriends; i++) n += strcmp(g_view.list.friends[i].state, "offline") != 0;
    if (online) *online = n;
    if (requests) *requests = g_view.list.nincoming;
    plat_unlock(&g_lock);
}

void friends_note_clear(void) {
    plat_lock(&g_lock);
    g_view.note = FRIENDS_NOTE_NONE;
    plat_unlock(&g_lock);
}

void friends_note(const char *text) {
    plat_lock(&g_lock);
    ended(FRIENDS_NOTE_FAILED, "", text);
    plat_unlock(&g_lock);
    friends_wake();
}

void friends_join(const char *id) {
    Infinity *inf = hold();
    if (!inf) return;
    if (infinity_join(inf, id) < 0) sfmp_log("friends: \"%s\" leads nowhere", id);
    net_release();   // INFINITY_EV_PLAY names the server (net.c)
}
