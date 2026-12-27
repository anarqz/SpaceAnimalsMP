// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/InfinityMP/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// SpaceAnimalsMP: game invitations between friends through the seat server.
//
// On a Switch, INVITE FRIENDS hands the system an invitation (nn::friends::StartFriendInvitation: the system picks
// the friends; StartSendingFriendInvitation: given friends) carrying 0x48 bytes of the game's app data (the sender's
// account and user id, its party lobby and sign-in session). The recipient's system raises the invitation
// notification event and the game pops the app data (TryPopFriendInvitationNotificationInfo), then asks the host to
// let it in over the game's own messaging. The recomp has no friend service, so the mod carries the app data and
// plays the system's two parts (invite_ui.c):
//   - sending: the invitation is held and the friends picker opens; it goes to the friends the player chose there. Closing
//     the picker without choosing sends nothing. Where the runtime cannot show the picker, every friend is invited;
//   - receiving: an invitation waits for the player's answer (the notification, held to accept) and only an accepted one
//     reaches the game: online.c raises the event and pops from the queue here.
// What carries it is the seat server's word between seated friends (PUT /seat/v1/sessions/<id>/presence): a player gives a
// short text, and gets the texts of their friends who are seated on the same server, each time they ask. The text here:
//     1                                    this player's mod reads invitations
//     1;<8 hex>;<data in hex>;Fox,Falco    and invites these friends ("*": all of them); the 8 hex are this invitation's own
// So an invitation reaches a friend who is in the game on the same server, with this version of the mod or a newer one: any
// other shows as not sent. It stands for five minutes.
// Only the game's private matches use this: matchmaking never comes through here.

#include "net.h"
#include "seatapi.h"
#include "plat.h"
#include "plat_http.h"
#include "product.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INVITE_POLL_MS 2000
#define INVITE_QUEUE 8
#define INVITE_LIVES_MS 300000
#define INVITE_TEXT_MAX 1024      // what the server takes
#define FRIENDS_SLOW_MS 8000      // the picker waited this long for a list

_Static_assert(INVITE_NAME_MAX == SEATAPI_NAME_MAX, "a gamertag's length");

typedef struct Incoming {
    char from[INVITE_NAME_MAX + 1];
    unsigned char data[INVITE_DATA_MAX];
    size_t len;
} Incoming;

static atomic_flag g_lock = ATOMIC_FLAG_INIT;
// sending: the game's invitation, and who gets it
static unsigned char g_out[INVITE_DATA_MAX];
static size_t g_out_len;
static int g_out_all;                              // to every friend (no picker)
static uint32_t g_out_id;                          // of the invitation that stands now; 0: none does
static uint64_t g_out_until;
static InviteFriend g_friends[SEATAPI_FRIENDS_MAX];
static int g_nfriends, g_friends_status;           // INVITE_FRIENDS_*
static uint64_t g_friends_wanted;                  // plat_ms of the picker's first build without a list (0: none)
// receiving: waiting for the player's answer, then accepted and waiting for the game
static Incoming g_ask[INVITE_QUEUE];
static int g_ask_n;
static unsigned char g_in[INVITE_QUEUE][INVITE_DATA_MAX];
static size_t g_in_len[INVITE_QUEUE];
static int g_in_n;
static atomic_int g_stop, g_wake;
static atomic_int g_running;   // the thread that sends runs
static struct { char from[INVITE_NAME_MAX + 1]; uint32_t id; } g_seen[32];   // the invitations told already (the thread's)
static int g_seen_at;
static PlatThread *g_thread;

static void lock(void) { while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) {} }
static void unlock(void) { atomic_flag_clear_explicit(&g_lock, memory_order_release); }

// ---- sending ------------------------------------------------------------------------------------------------------
void invite_begin(const void *data, size_t len) {
    if (!data || !len) return;
    if (len > INVITE_DATA_MAX) len = INVITE_DATA_MAX;
    lock();
    memcpy(g_out, data, len);
    g_out_len = len;
    g_out_all = 0;
    for (int i = 0; i < g_nfriends; i++) g_friends[i].sent = INVITE_NOT_SENT;   // a new invitation: nobody has it yet
    g_out_id = 0;
    unlock();
    if (invite_ui_pick()) {
        sfmp_log("invite: the game invites (%zu bytes): the friends picker is open", len);
    } else {
        lock();
        g_out_all = 1;
        unlock();
        sfmp_log("invite: the game invites its friends (%zu bytes); no picker on this runtime: every friend", len);
    }
    atomic_store(&g_wake, 1);
}

// This game, as friends.c and a server's own accounts name it: the mods up to 0.3.0 play under the product's own id.
static int this_game(const char *game) { return !strcmp(game, NPLN_PRODUCT_GAME) || !strcmp(game, NPLN_PRODUCT_ID); }
// A server with its own accounts says no game (""): its friends who play are in this one.
static int rank(const SeatApiFriend *f) {
    if (!strcmp(f->state, "playing")) return !f->game[0] || this_game(f->game) ? INVITE_FRIEND_PLAYING : INVITE_FRIEND_ELSEWHERE;
    return !strcmp(f->state, "online") ? INVITE_FRIEND_ONLINE : INVITE_FRIEND_OFFLINE;
}
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int name_cmp(const char *a, const char *b) {
    for (; *a && lower((unsigned char)*a) == lower((unsigned char)*b); a++, b++) {}
    return lower((unsigned char)*a) - lower((unsigned char)*b);
}
static int friend_before(const InviteFriend *a, const InviteFriend *b) {
    return a->state != b->state ? a->state < b->state : name_cmp(a->name, b->name) < 0;
}

// The seat server's friends as the picker lists them: those in the game first, then online, then offline, each group
// by name. Who was already sent this invitation keeps that mark.
void invite_friends_set(const SeatApiFriends *f) {
    static InviteFriend next[SEATAPI_FRIENDS_MAX];
    static atomic_flag one = ATOMIC_FLAG_INIT;       // the friends service's thread, the tests
    while (atomic_flag_test_and_set_explicit(&one, memory_order_acquire)) {}
    int n = 0;
    for (int i = 0; i < f->nfriends && n < SEATAPI_FRIENDS_MAX; i++) {
        InviteFriend x = {.state = (uint8_t)rank(&f->friends[i])};
        if (!strcmp(f->friends[i].state, "playing")) snprintf(x.game, sizeof x.game, "%s", f->friends[i].game_name);
        snprintf(x.name, sizeof x.name, "%s", f->friends[i].name);
        int at = n++;
        for (; at > 0 && friend_before(&x, &next[at - 1]); at--) next[at] = next[at - 1];
        next[at] = x;
    }
    lock();
    for (int i = 0; i < n; i++)
        for (int j = 0; j < g_nfriends; j++)
            if (!strcmp(next[i].name, g_friends[j].name)) next[i].sent = g_friends[j].sent;
    memcpy(g_friends, next, sizeof next[0] * (size_t)n);
    g_nfriends = n;
    g_friends_status = INVITE_FRIENDS_READY;
    unlock();
    atomic_flag_clear_explicit(&one, memory_order_release);
}

// friends.c, each time it looked: there is a list, or not (then the picker says so after a while).
void invite_friends_served(int on) {
    lock();
    if (on) g_friends_wanted = 0;
    else if (g_friends_status == INVITE_FRIENDS_LOADING && g_friends_wanted && plat_ms() - g_friends_wanted > FRIENDS_SLOW_MS)
        g_friends_status = INVITE_FRIENDS_FAILED;
    unlock();
}

// The friends drawer's Invite: an invitation of the game is held (INVITE FRIENDS, in a private match's lobby) and the
// thread that sends it runs.
int invite_held(void) {
    lock();
    int held = g_out_len != 0;
    unlock();
    return held && atomic_load(&g_running);
}

int invite_friends(InviteFriend *out, int cap, int *status) {
    lock();
    int n = g_nfriends < cap ? g_nfriends : cap;
    memcpy(out, g_friends, sizeof out[0] * (size_t)n);
    if (g_friends_status == INVITE_FRIENDS_NONE) g_friends_status = INVITE_FRIENDS_LOADING, g_friends_wanted = plat_ms();
    if (status) *status = g_friends_status;
    unlock();
    return n;
}

int invite_send_to(const char *name) {
    int found = 0;
    lock();
    for (int i = 0; i < g_nfriends && g_out_len; i++)
        if (!strcmp(g_friends[i].name, name)) {
            if (g_friends[i].sent == INVITE_NOT_SENT || g_friends[i].sent == INVITE_FAILED) g_friends[i].sent = INVITE_SENDING;
            found = 1;
        }
    unlock();
    if (found) atomic_store(&g_wake, 1);
    return found;
}

// The text the server shows this player's friends now (see the top). all of a new invitation's friends are in it as long as it
// stands: the server keeps only the last text.
size_t invite_text(char *out, size_t cap, uint64_t now) {
    size_t o = (size_t)snprintf(out, cap, "1");
    lock();
    int wants = g_out_all;
    for (int i = 0; i < g_nfriends; i++) wants |= g_friends[i].sent == INVITE_SENDING;
    if (g_out_len && wants) {   // somebody new is invited: it stands from now on
        if (!g_out_id) {
            plat_random(&g_out_id, sizeof g_out_id);
            g_out_id |= 1;
        }
        g_out_until = now + INVITE_LIVES_MS;
        if (g_out_all == 1) g_out_all = 2;   // 2: on its way, while it stands
    }
    if (g_out_id && now >= g_out_until) {    // over: the same friends can be invited again
        for (int i = 0; i < g_nfriends; i++) g_friends[i].sent = INVITE_NOT_SENT;
        g_out_id = 0, g_out_all = 0;
    }
    if (g_out_id && g_out_len && cap > 2 * g_out_len + 16) {
        o += (size_t)snprintf(out + o, cap - o, ";%08x;", (unsigned)g_out_id);
        for (size_t i = 0; i < g_out_len; i++) o += (size_t)snprintf(out + o, cap - o, "%02x", g_out[i]);
        o += (size_t)snprintf(out + o, cap - o, ";%s", g_out_all ? "*" : "");
        for (int i = 0, n = 0; i < g_nfriends && !g_out_all; i++) {
            InviteFriend *f = &g_friends[i];
            if (f->sent != INVITE_SENDING && f->sent != INVITE_POSTING && f->sent != INVITE_SENT) continue;
            if (o + strlen(f->name) + 2 > cap) {
                f->sent = INVITE_FAILED;
                continue;
            }
            if (f->sent == INVITE_SENDING) f->sent = INVITE_POSTING;
            o += (size_t)snprintf(out + o, cap - o, "%s%s", n++ ? "," : "", f->name);
        }
    }
    unlock();
    return o;
}

// How the exchange went: 1, and present says who of the friends is there to read it; 0: refused; -1: to be tried again.
void invite_exchanged(int ok, int (*present)(const char *name)) {
    lock();
    for (int i = 0; i < g_nfriends; i++)
        if (g_friends[i].sent == INVITE_POSTING)
            g_friends[i].sent = ok < 0 ? INVITE_SENDING : ok && present(g_friends[i].name) ? INVITE_SENT : INVITE_FAILED;
    unlock();
}

void invite_deliver(const char *from, const unsigned char *data, size_t len);

// ---- receiving ----------------------------------------------------------------------------------------------------
int invite_pending(void) {
    lock();
    int n = g_in_n;
    unlock();
    return n > 0;
}

size_t invite_pop(void *out, size_t cap) {
    size_t len = 0;
    lock();
    if (g_in_n > 0) {
        len = g_in_len[0] < cap ? g_in_len[0] : cap;
        memcpy(out, g_in[0], len);
        memmove(g_in[0], g_in[1], sizeof g_in[0] * (size_t)(g_in_n - 1));
        memmove(&g_in_len[0], &g_in_len[1], sizeof g_in_len[0] * (size_t)(g_in_n - 1));
        g_in_n--;
    }
    unlock();
    return len;
}

int invite_incoming(char *from, size_t cap) {
    lock();
    int has = g_ask_n > 0;
    if (has && cap) snprintf(from, cap, "%s", g_ask[0].from);
    unlock();
    return has;
}

void invite_answer(int accept) {
    char from[INVITE_NAME_MAX + 1] = "";
    int had = 0;
    lock();
    if (g_ask_n > 0) {
        had = 1;
        snprintf(from, sizeof from, "%s", g_ask[0].from);
        if (accept && g_in_n < INVITE_QUEUE) {
            memcpy(g_in[g_in_n], g_ask[0].data, g_ask[0].len);
            g_in_len[g_in_n++] = g_ask[0].len;
        }
        memmove(&g_ask[0], &g_ask[1], sizeof g_ask[0] * (size_t)(g_ask_n - 1));
        g_ask_n--;
    }
    unlock();
    if (had) sfmp_log("invite: %s's invitation %s", from[0] ? from : "a friend", accept ? "accepted: the game gets it" : "not accepted");
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// The value of "key" inside [obj, end): a quoted string's span.
static int field_span(const char *obj, const char *end, const char *key, const char **b, const char **e) {
    char pat[24];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    size_t n = strlen(pat);
    for (const char *p = obj; p + n < end; p++) {
        if (memcmp(p, pat, n)) continue;
        const char *q = p + n;
        while (q < end && (*q == ' ' || *q == ':')) q++;
        if (q >= end || *q != '"') return 0;
        const char *z = memchr(q + 1, '"', (size_t)(end - q - 1));
        if (!z) return 0;
        *b = q + 1;
        *e = z;
        return 1;
    }
    return 0;
}

// The next friend in the server's answer, {"friends":[{"name":"..","data":".."},...]}: NULL after the last one.
static const char *next_friend(const char *p, char *name, size_t ncap, char *data, size_t dcap) {
    while ((p = strchr(p, '{')) != NULL) {
        const char *end = strchr(p, '}'), *b, *e;
        if (!end) return NULL;
        name[0] = data[0] = 0;
        if (field_span(p, end, "name", &b, &e) && (size_t)(e - b) < ncap) memcpy(name, b, (size_t)(e - b)), name[e - b] = 0;
        if (field_span(p, end, "data", &b, &e) && (size_t)(e - b) < dcap) memcpy(data, b, (size_t)(e - b)), data[e - b] = 0;
        p = end + 1;
        if (name[0]) return p;
    }
    return NULL;
}
static const char *friends_of(const char *body) {
    const char *p = strstr(body, "\"friends\"");
    return p ? strchr(p, '[') : NULL;
}

// The friends' texts in the server's answer: an invitation that names me, and that was not told yet, is delivered.
// Returns how many were.
int invite_read(const char *body, const char *me) {
    char name[INVITE_NAME_MAX + 1], data[INVITE_TEXT_MAX + 1];
    int told = 0;
    for (const char *p = friends_of(body); p && (p = next_friend(p, name, sizeof name, data, sizeof data)) != NULL;) {
        if (strncmp(data, "1;", 2)) continue;
        char *id = data + 2, *hex = strchr(id, ';'), *to = hex ? strchr(hex + 1, ';') : NULL;
        if (!to) continue;
        *hex++ = 0, *to++ = 0;
        int mine = !strcmp(to, "*");
        for (char *n = to; !mine && *n;) {
            size_t k = strcspn(n, ",");
            int last = !n[k];
            n[k] = 0;
            mine = !name_cmp(n, me);
            n += k + !last;
        }
        unsigned long number = strtoul(id, NULL, 16);
        if (!mine || strlen(id) != 8 || !number) continue;
        int seen = 0;
        for (size_t i = 0; i < sizeof g_seen / sizeof g_seen[0]; i++) seen |= g_seen[i].id == (uint32_t)number && !name_cmp(g_seen[i].from, name);
        if (seen) continue;
        unsigned char raw[INVITE_DATA_MAX];
        size_t len = 0, digits = strlen(hex);
        if (!digits || digits % 2 || digits / 2 > sizeof raw) continue;
        for (; hex[2 * len] && hexval(hex[2 * len]) >= 0 && hexval(hex[2 * len + 1]) >= 0; len++)
            raw[len] = (unsigned char)(hexval(hex[2 * len]) << 4 | hexval(hex[2 * len + 1]));
        if (len != digits / 2) continue;
        g_seen[g_seen_at].id = (uint32_t)number;
        snprintf(g_seen[g_seen_at].from, sizeof g_seen[0].from, "%s", name);
        g_seen_at = (g_seen_at + 1) % (int)(sizeof g_seen / sizeof g_seen[0]);
        invite_deliver(name, raw, len);
        told++;
    }
    return told;
}

// An invitation arrived: it waits for the player's answer (a newer one of the same friend takes the older one's
// place). Where nothing can ask the player, it goes to the game at once, as before the notification existed.
void invite_deliver(const char *from, const unsigned char *data, size_t len) {
    if (!len || len > INVITE_DATA_MAX) return;
    lock();
    int at = g_ask_n;
    for (int i = 0; i < g_ask_n; i++)
        if (from[0] && !strcmp(g_ask[i].from, from)) at = i;
    if (at < INVITE_QUEUE) {
        snprintf(g_ask[at].from, sizeof g_ask[at].from, "%s", from);
        memcpy(g_ask[at].data, data, len);
        g_ask[at].len = len;
        if (at == g_ask_n) g_ask_n++;
    }
    unlock();
    sfmp_log("invite: %s invites you (%zu bytes)", from[0] ? from : "a friend", len);
    if (!invite_ui_can_ask()) invite_answer(1);
}

// ---- the thread ---------------------------------------------------------------------------------------------------
static void sleep_unless_stopped(uint32_t ms) {
    for (uint32_t t = 0; t < ms && !atomic_load(&g_stop) && !atomic_load(&g_wake); t += 100) {
        plat_sleep_ms(100);
        invite_ui_tick(plat_ms());
    }
}

static const char *g_answer;   // the thread's: the server's last one
static int present(const char *who) {   // a friend who is seated here, with a mod that reads invitations
    char name[INVITE_NAME_MAX + 1], data[INVITE_TEXT_MAX + 1];
    for (const char *p = friends_of(g_answer); p && (p = next_friend(p, name, sizeof name, data, sizeof data)) != NULL;)
        if (!name_cmp(name, who)) return data[0] == '1' && (!data[1] || data[1] == ';');
    return 0;
}
int invite_present(const char *answer, const char *who) {
    g_answer = answer;
    return present(who);
}

static void invite_thread(void *arg) {
    (void)arg;
    static char body[SEATAPI_FRIENDS_MAX * (INVITE_TEXT_MAX + 64) + 64];
    char base[256], id[80], key[160], without[80] = "", me[SEATAPI_NAME_MAX + 1];
    while (!atomic_load(&g_stop)) {
        atomic_store(&g_wake, 0);
        if (!seat_session(base, sizeof base, id, sizeof id, key, sizeof key) || !strcmp(id, without) || !seat_gamertag(me, sizeof me)) {
            invite_exchanged(0, present);   // no seat, or a server that has none of this: a friend chosen now is not invited
            char text[INVITE_TEXT_MAX + 1];
            invite_text(text, sizeof text, plat_ms());
            invite_exchanged(0, present);
            sleep_unless_stopped(1000);
            continue;
        }
        char path[128], url[400], json[INVITE_TEXT_MAX + 32] = "{\"data\":\"";
        size_t n = strlen(json);
        n += invite_text(json + n, INVITE_TEXT_MAX + 1, plat_ms());
        snprintf(json + n, sizeof json - n, "\"}");
        snprintf(path, sizeof path, "/seat/v1/sessions/%s/presence", id);
        PlatHttpResult h = {0};
        if (seatapi_url(base, path, url, sizeof url)) h = plat_http("PUT", url, key, json, body, sizeof body, 5000);
        memset(key, 0, sizeof key);
        if (h.status == 200) {
            g_answer = body;
            invite_exchanged(1, present);
            invite_read(body, me);
        } else if (h.status == 404 && !strstr(body, "SESSION_NOT_FOUND")) {
            sfmp_log("invite: this server carries no invitations between players in the game");
            snprintf(without, sizeof without, "%s", id);
            continue;
        } else if (h.status != 404) {
            sfmp_log("invite: the server did not answer (HTTP %d)", h.status);
        }
        if (h.status != 200) invite_exchanged(h.status == 429 ? -1 : 0, present);
        for (int t = h.status == 200 ? 0 : 8000; t > 0 && !atomic_load(&g_stop); t -= 100) sleep_unless_stopped(100);
        sleep_unless_stopped(INVITE_POLL_MS);
    }
}

int invite_start(void) {
    atomic_store(&g_stop, 0);
    memset(g_seen, 0, sizeof g_seen);
    g_thread = plat_thread_new(invite_thread, NULL);
    atomic_store(&g_running, g_thread != NULL);
    return g_thread != NULL;
}

void invite_stop(void) {
    atomic_store(&g_stop, 1);
    if (g_thread) { plat_thread_join(g_thread); g_thread = NULL; }
    atomic_store(&g_running, 0);
}

// The tests': everything forgotten.
void invite_reset(void) {
    lock();
    g_out_len = 0;
    g_out_all = g_nfriends = g_ask_n = g_in_n = 0;
    g_out_id = 0;
    memset(g_seen, 0, sizeof g_seen);
    g_friends_status = INVITE_FRIENDS_NONE;
    g_friends_wanted = 0;
    unlock();
}
