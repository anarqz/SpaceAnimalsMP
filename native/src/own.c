// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// Servers that keep name-and-PIN accounts of their own: signing in, the server's privacy policy, and friends there. Such
// an account is for that one server, and its PIN is never sent to another one.
//
// The settings are those of 0.3.x: what is in use as seat, identity, pin_name, pin and consent18, and pin_for, the place
// those three are for (Infinity's Launcher can write another seat beside them); and what is kept for
// each place that has accounts (a server, or an Identity service) as acct.<key>.server, .name, .pin, .consent and
// .discord, with the keys in acct.list. acct.<key>.out: the player signed out there, and until somebody
// signs in there, nothing that is kept is used for that server. acct.<key>.gone: the gamertags that signed out there.
#include "net.h"
#include "plat.h"
#include "seatapi.h"
#include "ui_online.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int own_setting(const char *key, const char *env, char *out, size_t cap) {
    out[0] = 0;
    if (env && plat_getenv(env, out, cap) && out[0]) return 1;
    if (key && g_api && g_api->setting_get && g_api->setting_get(key, out, cap) && out[0])
        return 1;
    out[0] = 0;
    return 0;
}

int own_setting_set(const char *key, const char *value) {
    if (g_api && g_api->setting_set && g_api->setting_set(key, value ? value : "")) return 1;   // "": the key is gone
    sfmp_log("settings: %s could not be written", key);
    return 0;
}

// The server in use. An official one can stand in for the player's while that doesn't answer: until the game ends, and the
// settings know nothing of it, so the player's own server and the account in use there are as they were at the next start.
static PlatLock g_standing = PLAT_LOCK_INIT;
static char g_stand_in[256];
int own_seat(char *out, size_t cap) {
    if (own_setting(NULL, "SFMP_SEAT", out, cap)) return 1;
    plat_lock(&g_standing);
    snprintf(out, cap, "%s", g_stand_in);
    plat_unlock(&g_standing);
    return out[0] ? 1 : own_setting("seat", NULL, out, cap);
}
void own_stand_in(const char *server) {
    plat_lock(&g_standing);
    snprintf(g_stand_in, sizeof g_stand_in, "%s", server ? server : "");
    plat_unlock(&g_standing);
}
int own_stood_in_for(char *base, size_t cap) {
    char seat[256];
    plat_lock(&g_standing);
    const int r = g_stand_in[0] != 0;
    plat_unlock(&g_standing);
    if (cap) base[0] = 0;
    return r && own_setting("seat", NULL, seat, sizeof seat) && seatapi_base(seat, base, cap);
}

// ---- what is kept
static PlatLock g_kept = PLAT_LOCK_INIT;   // one at a time: the pages, the worker and the seat's thread all come here
static int same(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

// Up to 0.4.0 the official server's account is under the key of the first address that server had, whatever it is now. Which
// server that is, only the server list says: the last official ones it named are in the settings (own_officials). So a
// server that got another name keeps its account, here and for a player who goes back to 0.4.0.
#define OFFICIAL_SLOT 0xb707213be6a388caull
#define OFFICIALS "seat_official"
static uint64_t own_key(const char *origin) {   // FNV-1a, as 0.3.x
    uint64_t h = 1469598103934665603ull;
    for (const char *p = origin; *p; p++) h = (h ^ (uint64_t)(unsigned char)tolower((unsigned char)*p)) * 1099511628211ull;
    return h;
}
int own_was_official(const char *origin) {   // one of the addresses that the official server had up to now, by its finished key
    static const uint64_t kWas[] = {
        OFFICIAL_SLOT, 0x1ae783e20c1ebb62ull, 0x49b7d06d51973af8ull,
#ifdef SFMP_TESTING
        0x7560e9aa0cdb5973ull,   // http://was.localhost:27472
#endif
    };
    for (int i = 0; i < (int)(sizeof kWas / sizeof kWas[0]); i++)
        if (own_key(origin) == kWas[i]) return 1;
    return 0;
}
static int in_officials(const char *origin) {
    char list[OWN_OFFICIALS_MAX];
    const size_t n = strlen(origin);
    own_setting(OFFICIALS, NULL, list, sizeof list);
    for (const char *p = list; *p; p += strspn(p, ","))
        if (strcspn(p, ",") == n && !strncmp(p, origin, n)) return 1;
        else p += strcspn(p, ",");
    return 0;
}
// Is that slot this server's? It says so itself, or the server is an official one and the slot isn't another official one's,
// or this is an older address of it.
static int has_official_slot(const char *origin) {
    char key[48], whose[300];
    if (own_was_official(origin)) return 1;
    snprintf(key, sizeof key, "acct.%016llx.server", (unsigned long long)OFFICIAL_SLOT);
    const int there = own_setting(key, NULL, whose, sizeof whose);
    if (there && !strcmp(whose, origin)) return 1;
    return in_officials(origin) && !(there && in_officials(whose));
}

static void field_key(uint64_t slot, const char *field, char *out, size_t cap) {
    snprintf(out, cap, "acct.%016llx.%s", (unsigned long long)slot, field);
}
static void slot_key(const char *origin, const char *field, char *out, size_t cap) {
    field_key(has_official_slot(origin) ? OFFICIAL_SLOT : own_key(origin), field, out, cap);
}
static void slot_get(const char *origin, const char *field, char *out, size_t cap) {
    char key[48];
    slot_key(origin, field, key, sizeof key);
    own_setting(key, NULL, out, cap);
}
static void slot_put(const char *origin, const char *field, const char *value) {
    char key[48];
    slot_key(origin, field, key, sizeof key);
    own_setting_set(key, value);
}

static int read_slot(uint64_t slot, OwnAccount *a) {
    char key[48], consent[8];
    memset(a, 0, sizeof *a);
    field_key(slot, "name", key, sizeof key), own_setting(key, NULL, a->name, sizeof a->name);
    field_key(slot, "pin", key, sizeof key), own_setting(key, NULL, a->pin, sizeof a->pin);
    field_key(slot, "consent", key, sizeof key), own_setting(key, NULL, consent, sizeof consent);
    a->consent = !strcmp(consent, "1");
    if (!seatapi_name_ok(a->name)) memset(a, 0, sizeof *a);
    if (!seatapi_pin_ok(a->pin)) a->pin[0] = 0;
    return a->name[0] != 0;
}
static int signed_out(const char *origin) {
    char key[48], v[8];
    field_key(own_key(origin), "out", key, sizeof key);
    return own_setting(key, NULL, v, sizeof v);
}
// "name,name,...", the last one that signed out first. The oldest go when there is no room.
enum { GONE_MAX = 160 };
static int is_gone(const char *origin, const char *name) {
    char key[48], list[GONE_MAX];
    field_key(own_key(origin), "gone", key, sizeof key);
    own_setting(key, NULL, list, sizeof list);
    for (char *t = list, *end; t && *t; t = end) {
        if ((end = strchr(t, ',')) != NULL) *end++ = 0;
        if (same(t, name)) return 1;
    }
    return 0;
}
static void gone_set(const char *origin, const char *name, int on) {
    char key[48], list[GONE_MAX], next[GONE_MAX] = "";
    if (!on && !is_gone(origin, name)) return;
    field_key(own_key(origin), "gone", key, sizeof key);
    own_setting(key, NULL, list, sizeof list);
    size_t n = on ? (size_t)snprintf(next, sizeof next, "%s", name) : 0;
    for (char *t = list, *end; t && *t; t = end) {
        if ((end = strchr(t, ',')) != NULL) *end++ = 0;
        if (same(t, name) || n + strlen(t) + 2 > sizeof next) continue;
        n += (size_t)snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", t);
    }
    own_setting_set(key, next);
}
static int slot_read(const char *origin, OwnAccount *a) {
    memset(a, 0, sizeof *a);
    if (signed_out(origin)) return 0;
    if (has_official_slot(origin) && read_slot(OFFICIAL_SLOT, a)) return 1;
    return read_slot(own_key(origin), a);   // (an official one's from before it was known as that)
}
// acct.list = "key,key,...": the settings can't be listed.
static int in_list(const char *origin) {
    char list[300], own[20], official[20];
    own_setting("acct.list", NULL, list, sizeof list);
    snprintf(own, sizeof own, "%016llx", (unsigned long long)own_key(origin));
    snprintf(official, sizeof official, "%016llx", (unsigned long long)OFFICIAL_SLOT);
    return strstr(list, own) || (has_official_slot(origin) && strstr(list, official));
}
static void list_set(uint64_t slot, int on) {
    enum { MOST = 16 };
    char mine[20], list[MOST * 17 + 1], next[sizeof list] = "";
    snprintf(mine, sizeof mine, "%016llx", (unsigned long long)slot);
    size_t n = 0;
    int count = 0;
    own_setting("acct.list", NULL, list, sizeof list);
    for (char *t = list, *end; t && *t; t = end) {
        end = strchr(t, ',');
        if (end) *end++ = 0;
        if (strlen(t) != 16 || !strcmp(t, mine) || count == MOST) continue;
        n += (size_t)snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", t);
        count++;
    }
    if (on && count < MOST) snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", mine);
    own_setting_set("acct.list", next);
}
static void slot_write(const char *origin, int identity, const OwnAccount *a) {
    char server[300], key[48];
    const uint64_t slot = has_official_slot(origin) ? OFFICIAL_SLOT : own_key(origin);
    list_set(slot, 1);
    snprintf(server, sizeof server, "%s%s", origin, identity ? SEATAPI_IDENTITY_TAG : "");
    field_key(slot, "server", key, sizeof key), own_setting_set(key, server);
    field_key(slot, "name", key, sizeof key), own_setting_set(key, a->name);
    field_key(slot, "pin", key, sizeof key), own_setting_set(key, a->pin);
    field_key(slot, "consent", key, sizeof key), own_setting_set(key, a->consent ? "1" : "0");
    if (signed_out(origin)) field_key(own_key(origin), "out", key, sizeof key), own_setting_set(key, NULL);
    gone_set(origin, a->name, 0);
}
// Nothing of that gamertag's stays in the slot. Another one's account does.
static void slot_erase(uint64_t slot, const char *name) {
    static const char *const all[] = {"server", "name", "pin", "consent", "discord", "privacy"};   // (privacy: 0.3.x's)
    OwnAccount a;
    const int other = read_slot(slot, &a) && !same(a.name, name);
    memset(&a, 0, sizeof a);
    if (other) return;
    list_set(slot, 0);
    for (int i = 0; i < (int)(sizeof all / sizeof all[0]); i++) {
        char key[48], v[300];
        field_key(slot, all[i], key, sizeof key);
        if (own_setting(key, NULL, v, sizeof v)) own_setting_set(key, NULL);
        memset(v, 0, sizeof v);
    }
}

// Where the account in use belongs to: 1, and its address. identity: it is no server's own.
static int in_use(char *origin, size_t cap, int *identity) {
    char v[256];
    *identity = own_setting("identity", NULL, v, sizeof v);
    if (!*identity && !own_setting("seat", NULL, v, sizeof v)) return 0;
    return seatapi_base(v, origin, cap);
}
static void in_use_read(OwnAccount *a) {
    char v[8];
    memset(a, 0, sizeof *a);
    own_setting("pin_name", NULL, a->name, sizeof a->name);
    own_setting("pin", NULL, a->pin, sizeof a->pin);
    a->consent = own_setting("consent18", NULL, v, sizeof v) && !strcmp(v, "1");
}
static void in_use_write(const OwnAccount *a, const char *origin, int identity) {
    char to[300];
    snprintf(to, sizeof to, "%s%s", origin, identity ? SEATAPI_IDENTITY_TAG : "");
    own_setting_set("pin_for", a->name[0] ? to : NULL);
    own_setting_set("pin_name", a->name);
    own_setting_set("pin", a->pin);
    own_setting_set("consent18", a->consent ? "1" : "0");
}

static int in_use_is(const char *base) {   // and has accounts of its own
    char origin[256];
    int identity;
    return in_use(origin, sizeof origin, &identity) && !identity && same(origin, base);
}
static int slot_has(uint64_t slot, const OwnAccount *a) {
    OwnAccount kept;
    const int r = read_slot(slot, &kept) && a->pin[0] && same(kept.name, a->name) && !strcmp(kept.pin, a->pin);
    memset(&kept, 0, sizeof kept);
    return r;
}
static int in_a_slot(const OwnAccount *a) {
    char list[300];
    if (slot_has(OFFICIAL_SLOT, a)) return 1;
    own_setting("acct.list", NULL, list, sizeof list);
    for (char *t = list, *end; t && *t; t = end) {
        if ((end = strchr(t, ',')) != NULL) *end++ = 0;
        if (strlen(t) == 16 && slot_has(strtoull(t, NULL, 16), a)) return 1;
    }
    return 0;
}
// Is the account in use this place's? What seat or identity says is not enough: Infinity's Launcher writes those alone, and
// a PIN goes to no server that it wasn't made for. Every version keeps what it uses in the slot of its place, too: that
// slot says it. For what is in none, pin_for does; and without that (0.4.0), it is for the server that is in the settings,
// unless the Launcher started the game and may have put it there.
static int in_use_for(const char *origin, int identity, const OwnAccount *a) {
    char to[300], mine[300], by[8];
    const int device_key = strlen(a->pin) > SEATAPI_PIN_LEN;   // only Infinity's Identity makes those
    if (device_key && !identity) return 0;
    if (slot_has(own_key(origin), a) || (!identity && has_official_slot(origin) && slot_has(OFFICIAL_SLOT, a))) return 1;
    if (in_a_slot(a)) return 0;
    snprintf(mine, sizeof mine, "%s%s", origin, identity ? SEATAPI_IDENTITY_TAG : "");
    if (own_setting("pin_for", NULL, to, sizeof to)) return same(to, mine);
    return device_key || !plat_getenv("INFINITY_LAUNCHER", by, sizeof by) || !by[0];
}
static void account_of(const char *base, OwnAccount *a) {
    memset(a, 0, sizeof *a);
    if (in_use_is(base)) {
        in_use_read(a);
        if (!seatapi_name_ok(a->name)) memset(a, 0, sizeof *a);
        if (!seatapi_pin_ok(a->pin)) a->pin[0] = 0;
        if (a->name[0] && in_use_for(base, 0, a)) return;
        const int none = !a->name[0];
        memset(a, 0, sizeof *a);
        if (none && !in_list(base)) return;
    }
    slot_read(base, a);
}
// Before something else is written over the account in use: it goes into the slot of its place, if it is in none.
static void in_use_keep(void) {
    char origin[300], to[300], discord[8];
    int identity;
    OwnAccount a, kept;
    in_use_read(&a);
    if (a.name[0] && !in_a_slot(&a)) {
        if (own_setting("pin_for", NULL, to, sizeof to)) {
            identity = seatapi_is_identity(to);
            seatapi_untag(to, origin, sizeof origin);
        } else if (!in_use(origin, sizeof origin, &identity) || !in_use_for(origin, identity, &a)) {
            origin[0] = 0;
        }
        if (origin[0] && !slot_read(origin, &kept)) {
            slot_write(origin, identity, &a);
            own_setting("pin_discord", NULL, discord, sizeof discord);
            slot_put(origin, "discord", discord);
        }
    }
    memset(&a, 0, sizeof a), memset(&kept, 0, sizeof kept);
}
// The slot's account for that place becomes the one in use, for an older version to read, or nobody's does.
static void in_use_take(const char *origin, int identity) {
    char discord[8];
    OwnAccount a;
    slot_read(origin, &a);
    in_use_write(&a, origin, identity);
    slot_get(origin, "discord", discord, sizeof discord);
    own_setting_set("pin_discord", discord);
    memset(&a, 0, sizeof a);
}
// At the start: whose the account in use is, is noted; one of another place's makes room, once it is safe where it belongs.
void own_start(void) {
    char origin[256], to[300], was[300];
    int identity;
    OwnAccount a;
    plat_lock(&g_kept);
    in_use_read(&a);
    if (a.name[0] && in_use(origin, sizeof origin, &identity)) {
        const int noted = own_setting("pin_for", NULL, was, sizeof was);
        if (in_use_for(origin, identity, &a)) {
            snprintf(to, sizeof to, "%s%s", origin, identity ? SEATAPI_IDENTITY_TAG : "");
            if (strcmp(was, to)) own_setting_set("pin_for", to);
        } else {
            sfmp_log("own account: the one in the settings isn't for %s", origin);
            if (!identity && (noted || in_a_slot(&a))) in_use_keep(), in_use_take(origin, 0);
        }
    }
    memset(&a, 0, sizeof a);
    plat_unlock(&g_kept);
}

static int kept_read(const char *server, OwnAccount *a) {
    char base[256], v[8];
    memset(a, 0, sizeof *a);
    if (!seatapi_base(server, base, sizeof base)) return 0;
    account_of(base, a);
    char name[64], pin[SEATAPI_SECRET_MAX + 1];   // a developer's
    if (own_setting(NULL, "SFMP_PIN_NAME", name, sizeof name) && seatapi_name_ok(name)) {
        if (!same(name, a->name)) memset(a, 0, sizeof *a);
        snprintf(a->name, sizeof a->name, "%s", name);
        if (own_setting(NULL, "SFMP_PIN", pin, sizeof pin) && seatapi_pin_ok(pin)) snprintf(a->pin, sizeof a->pin, "%s", pin);
    }
    if (plat_getenv("SFMP_CONSENT18", v, sizeof v) && !strcmp(v, "1")) a->consent = 1;
    return a->name[0] != 0;
}

int own_read(const char *server, OwnAccount *a) {
    plat_lock(&g_kept);
    int r = kept_read(server, a);
    plat_unlock(&g_kept);
    return r;
}

// Before the server that stands in changes the old slot: what the player's own has there moves to a slot of its own.
static void make_room(const char *base) {
    char own[256], key[48], whose[300];
    OwnAccount a;
    if (!own_stood_in_for(own, sizeof own) || !strcmp(own, base) || !has_official_slot(base) || own_was_official(own)) return;
    field_key(OFFICIAL_SLOT, "server", key, sizeof key);
    if (!own_setting(key, NULL, whose, sizeof whose) || strcmp(whose, own) || !read_slot(OFFICIAL_SLOT, &a)) return;
    const uint64_t slot = own_key(own);
    list_set(slot, 1);
    field_key(slot, "server", key, sizeof key), own_setting_set(key, own);
    field_key(slot, "name", key, sizeof key), own_setting_set(key, a.name);
    field_key(slot, "pin", key, sizeof key), own_setting_set(key, a.pin);
    field_key(slot, "consent", key, sizeof key), own_setting_set(key, a.consent ? "1" : "0");
    memset(&a, 0, sizeof a);
}

static void kept_write(const char *server, const OwnAccount *a) {
    char base[256];
    if (!seatapi_base(server, base, sizeof base)) return;
    make_room(base);
    slot_write(base, 0, a);
    if (in_use_is(base)) in_use_write(a, base, 0);
}

void own_keep(const char *server, const OwnAccount *a) {
    plat_lock(&g_kept);
    kept_write(server, a);
    plat_unlock(&g_kept);
}

int own_officials(const char *list) {
    char was[OWN_OFFICIALS_MAX];
    plat_lock(&g_kept);
    own_setting(OFFICIALS, NULL, was, sizeof was);
    const int news = strcmp(was, list) != 0;
    if (news) own_setting_set(OFFICIALS, list);
    char origin[256];
    OwnAccount a, kept;
    for (const char *p = list; news && *p; p += strcspn(p, ","), p += strspn(p, ",")) {
        snprintf(origin, sizeof origin, "%.*s", (int)strcspn(p, ","), p);
        if (!has_official_slot(origin)) continue;   // else it is known now whose the old slot is
        const int here = in_use_is(origin);
        memset(&a, 0, sizeof a);
        if (here) in_use_read(&a);
        // The player signed out there before that was known (and not in again with 0.4.0)
        if (read_slot(OFFICIAL_SLOT, &kept) && is_gone(origin, kept.name) && !same(a.name, kept.name)) slot_erase(OFFICIAL_SLOT, kept.name);
        if (here && !a.name[0] && in_list(origin)) in_use_take(origin, 0);
        memset(&a, 0, sizeof a), memset(&kept, 0, sizeof kept);
    }
    plat_unlock(&g_kept);
    return news;
}
int own_official(const char *server) {
    plat_lock(&g_kept);
    const int r = in_officials(server);
    plat_unlock(&g_kept);
    return r;
}

// Signed out, or the gamertag is deleted: it is erased wherever this version, or an older one, would find it.
void own_forget(const char *server) {
    static const OwnAccount none;
    OwnAccount a;
    char base[256], key[48];
    if (!seatapi_base(server, base, sizeof base)) return;
    plat_lock(&g_kept);
    memset(&a, 0, sizeof a);
    make_room(base);
    // the account in use is another place's: it is not the one that goes
    const int in_use_here = in_use_is(base);
    in_use_read(&a);
    if (in_use_here && a.name[0] && !in_use_for(base, 0, &a)) in_use_keep();
    // This server stands in for the player's own, and both are the official one, under two names: it is one account
    char own[256];
    const int shared = own_stood_in_for(own, sizeof own) && in_use_is(own) && own_was_official(own) && has_official_slot(base) && slot_has(OFFICIAL_SLOT, &a);
    account_of(base, &a);
    if (a.name[0]) field_key(own_key(base), "out", key, sizeof key), own_setting_set(key, "1"), gone_set(base, a.name, 1);
    if (has_official_slot(base)) slot_erase(OFFICIAL_SLOT, a.name);
    slot_erase(own_key(base), a.name);
    if (shared) slot_erase(own_key(own), a.name);
    if (in_use_here || shared) in_use_write(&none, base, 0);
    memset(&a, 0, sizeof a);
    plat_unlock(&g_kept);
}

static void kept_select(const char *server, const char *identity) {
    char was[256] = "", now[256], base[256];
    int was_identity = 0;
    if (!seatapi_base(server, base, sizeof base) || !seatapi_base(identity[0] ? identity : server, now, sizeof now)) return;
    int had = in_use(was, sizeof was, &was_identity);
    if (!had || !same(was, now) || was_identity != (identity[0] != 0)) {
        in_use_keep();
        in_use_take(now, identity[0] != 0);
        own_setting_set("identity", identity[0] ? now : NULL);
        own_setting_set("identity_name", NULL);
    }
    own_setting_set("seat", base);
}

void own_select(const char *server, const char *identity) {
    plat_lock(&g_kept);
    kept_select(server, identity);
    plat_unlock(&g_kept);
}

// The official server moved here from the address in the settings: it is one account, whatever was done here before that was known.
void own_moved(const char *server, const char *identity) {
    char seat[256], old[256], base[256];
    OwnAccount a, b;
    if (!own_setting("seat", NULL, seat, sizeof seat) || !seatapi_base(seat, old, sizeof old) || !seatapi_base(server, base, sizeof base)) return;
    plat_lock(&g_kept);
    account_of(old, &a);
    kept_select(base, identity);
    if (!identity[0] && a.pin[0]) kept_write(base, &a);
    account_of(base, &b);
    const int out = !a.name[0] && b.name[0] && signed_out(old) && is_gone(old, b.name);
    memset(&a, 0, sizeof a), memset(&b, 0, sizeof b);
    plat_unlock(&g_kept);
    if (out) own_forget(base);
}

void own_follow(const char *server, const char *identity) {
    char seat[256], base[256];
    plat_lock(&g_kept);
    if (own_setting("seat", NULL, seat, sizeof seat) && seatapi_base(seat, base, sizeof base) && !strcmp(base, server))
        kept_select(server, identity);
    plat_unlock(&g_kept);
}

// ---- signing in, on the worker
static PlatLock g_lock = PLAT_LOCK_INIT;
static atomic_int g_busy;
static char g_new_pin[8], g_new_pin_of[256];
static char g_policy[SEATAPI_PRIVACY_VERSION_MAX + 1], g_policy_of[256], *g_policy_text;   // what the page shows, of g_policy_of
static char g_new_policy[sizeof g_policy], g_new_policy_of[256], *g_new_policy_text;       // read since: own_view takes it
static uint32_t g_policy_rev;
static uint64_t g_policy_at;           // when it was last asked for
static SeatApiFriends g_friends;
static char g_friends_of[256];
static uint64_t g_friends_at;

typedef struct Ask {
    char server[256], name[17], pin[48];
    char in_use[256];   // ASK_DELETE: the server in use when the player confirmed it (not always `server`: one chosen for the next start)
    int act;
} Ask;
enum { ASK_SIGN_IN, ASK_CREATE, ASK_ACCEPT, ASK_POLICY, ASK_DELETE, ASK_FRIENDS, ASK_ADD, ASK_REMOVE };

static void say_refused(const SeatApiResult *r) {
    const char *text = r->message[0] ? r->message : r->code;
    if (!r->status) text = sfmp_tr(NULL, K("sfmp.own.offline", "The server doesn't answer. Check your connection."));
    else if (!strcmp(r->code, "PIN_WRONG")) text = sfmp_tr(NULL, K("sfmp.own.pin_wrong", "Wrong PIN."));
    else if (!strcmp(r->code, "PROFILE_NOT_FOUND")) text = sfmp_tr(NULL, K("sfmp.own.no_such", "No such gamertag here."));
    else if (!strcmp(r->code, "NAME_REGISTERED") || !strcmp(r->code, "NAME_RESERVED"))
        text = sfmp_tr(NULL, K("sfmp.own.taken", "That gamertag is taken. Pick another."));
    net_note_set(text);
    sfmp_log("own account: refused (%d %s)", r->status, r->code);
}

static void read_policy(const char *server) {
    enum { MOST = 128 * 1024 };
    char *text = calloc(1, MOST);
    SeatApiPrivacy p;
    memset(&p, 0, sizeof p);
    SeatApiResult r = {0};
    if (text) r = seatapi_privacy_get(server, text, MOST, &p);
    if (!text || (r.status != 200 && r.status != 404)) {   // asked again when the page is built again
        free(text);
        return;
    }
    if (r.status == 404) text[0] = 0;
    plat_lock(&g_lock);
    free(g_new_policy_text);
    g_new_policy_text = text;
    snprintf(g_new_policy, sizeof g_new_policy, "%s", p.version);
    snprintf(g_new_policy_of, sizeof g_new_policy_of, "%s", server);
    plat_unlock(&g_lock);
}

void own_policy_changed(const char *server) {
    OwnAccount a;
    plat_lock(&g_kept);
    if (kept_read(server, &a)) {
        a.consent = 0;
        kept_write(server, &a);
    }
    plat_unlock(&g_kept);
    memset(&a, 0, sizeof a);
    plat_lock(&g_lock);
    if (!strcmp(g_policy_of, server)) g_policy_of[0] = 0;   // read again; its text stays until own_view has another
    plat_unlock(&g_lock);
}

static void sign_in(const Ask *q) {
    char pin[SEATAPI_PIN_LEN + 1] = "";
    OwnAccount a, before;
    memset(&a, 0, sizeof a);
    own_read(q->server, &before);
    snprintf(a.name, sizeof a.name, "%s", q->name);
    snprintf(a.pin, sizeof a.pin, "%s", q->pin);
    if (q->act == ASK_CREATE) {
        SeatApiResult r = seatapi_register_with(q->server, q->name, q->pin[0] ? q->pin : NULL, pin);
        if (r.status / 100 != 2 || !seatapi_pin_ok(pin)) {
            say_refused(&r);
            return;
        }
        snprintf(a.pin, sizeof a.pin, "%s", pin);
        plat_lock(&g_lock);
        snprintf(g_new_pin, sizeof g_new_pin, "%s", pin);
        snprintf(g_new_pin_of, sizeof g_new_pin_of, "%s", q->server);
        plat_unlock(&g_lock);
    }
    SeatApiPresence p;
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status == 404 && !strcmp(r.code, "PROFILE_NOT_FOUND") && q->act != ASK_CREATE && same(before.name, a.name) && !strcmp(before.pin, a.pin)) {
        r = seatapi_restore(q->server, a.name, a.pin);   // it lapsed, and it is theirs
        if (r.status / 100 == 2) r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    }
    if (r.status / 100 != 2) {
        if (q->act == ASK_CREATE) own_keep(q->server, &a);   // it is made: never lose its PIN
        say_refused(&r);
        return;
    }
    if (p.name[0]) snprintf(a.name, sizeof a.name, "%s", p.name);
    a.consent = p.privacy_known ? p.privacy_accepted : (same(before.name, a.name) && before.consent);
    seatapi_presence_end(q->server, p.token);
    own_keep(q->server, &a);
    net_note_set(NULL);
    sfmp_log("own account: %s on %s", a.name, q->server);
    memset(&a, 0, sizeof a), memset(&before, 0, sizeof before), memset(&p, 0, sizeof p);
}

static void accept_policy(const Ask *q) {
    OwnAccount a;
    SeatApiPresence p;
    char version[sizeof g_policy];
    if (!own_read(q->server, &a) || !a.pin[0]) return;
    plat_lock(&g_lock);
    snprintf(version, sizeof version, "%s", !strcmp(g_policy_of, q->server) ? g_policy : "");
    plat_unlock(&g_lock);
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status / 100 == 2) {
        if (version[0]) r = seatapi_privacy_put(q->server, p.token, 1, version);
        if (r.status == 404) r.status = 204;   // a server that keeps no consent: it is kept here
        if (r.status == 409) read_policy(q->server);   // it changed: the player reads the new one first
        seatapi_presence_end(q->server, p.token);
    }
    if (r.status / 100 == 2) {
        a.consent = 1;
        own_keep(q->server, &a);
        net_note_set(NULL);
    } else {
        say_refused(&r);
    }
    memset(&a, 0, sizeof a), memset(&p, 0, sizeof p);
}

// A deletion the player confirmed while another question was on its way: it goes out after that one. Under g_lock.
static Ask g_delete;
static void not_deleted(const char *name) {
    sfmp_notice(10, K("sfmp.own.not_deleted", "SpaceAnimalsMP: {name} was not deleted, because you changed your account or server first."), "name", name, NULL);
}
static int ask_this(const Ask *what);
static void delete_next(void) {
    plat_lock(&g_lock);
    if (g_delete.server[0] && ask_this(&g_delete)) g_delete.server[0] = 0;
    plat_unlock(&g_lock);
}

static void delete_it(const Ask *q) {
    OwnAccount a;
    char in_use[256];
    own_seat(in_use, sizeof in_use);
    // The account and the server that were confirmed, or nothing is deleted
    if (strcmp(in_use, q->in_use) || !own_read(q->server, &a) || !a.pin[0] || !same(a.name, q->name)) {
        memset(&a, 0, sizeof a);
        not_deleted(q->name);
        return;
    }
    SeatApiResult r = seatapi_profile_delete(q->server, a.name, a.pin);
    if (r.status / 100 == 2 || r.status == 404) {   // 404: it lapsed already
        own_forget(q->server);
        plat_lock(&g_lock);
        if (!strcmp(g_delete.server, q->server) && same(g_delete.name, q->name)) g_delete.server[0] = 0;   // confirmed twice
        plat_unlock(&g_lock);
        net_note_set(NULL);
        sfmp_log("own account: %s is deleted on %s", a.name, q->server);
    } else {
        say_refused(&r);
    }
    memset(&a, 0, sizeof a);
}

static void do_friends(const Ask *q) {
    OwnAccount a;
    if (!own_read(q->server, &a) || !a.pin[0]) return;
    SeatApiPresence p;
    memset(&p, 0, sizeof p);
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status / 100 == 2 && p.privacy_known && !p.privacy_accepted && a.consent) {   // its policy is another one now
        own_policy_changed(q->server);
        ui_nav_sync();
    }
    if (r.status / 100 == 2 && q->act != ASK_FRIENDS) {
        r = q->act == ASK_ADD ? seatapi_friend_request(q->server, p.token, q->name) : seatapi_friend_remove(q->server, p.token, q->name);
    }
    if (q->act != ASK_FRIENDS)
        friends_asked(q->name, r.status / 100 == 2, r.status ? r.code : "UNREACHABLE", r.message[0] ? r.message : r.code);
    SeatApiFriends *f = p.token[0] ? calloc(1, sizeof *f) : NULL;
    if (f && seatapi_friends(q->server, p.token, f).status == 200) {
        plat_lock(&g_lock);
        g_friends = *f;
        snprintf(g_friends_of, sizeof g_friends_of, "%s", q->server);
        plat_unlock(&g_lock);
    }
    free(f);
    if (p.token[0]) seatapi_presence_end(q->server, p.token);
    memset(&a, 0, sizeof a), memset(&p, 0, sizeof p);
}

static void ask_job(void *arg) {
    Ask *q = arg;
    int act = q->act;
    if (act == ASK_POLICY) read_policy(q->server);
    else if (act == ASK_ACCEPT) accept_policy(q);
    else if (act == ASK_DELETE) delete_it(q);
    else if (act == ASK_SIGN_IN || act == ASK_CREATE) sign_in(q);
    else do_friends(q);
    memset(q, 0, sizeof *q);
    free(q);
    atomic_store(&g_busy, 0);
    delete_next();
    if (act == ASK_ACCEPT || act == ASK_SIGN_IN || act == ASK_CREATE || act == ASK_DELETE) net_apply(), ui_nav_sync();
    if (act != ASK_POLICY) friends_wake();
    ui_invalidate();
}

static int ask_this(const Ask *what) {
    if (atomic_exchange(&g_busy, 1)) return 0;
    Ask *q = malloc(sizeof *q);
    if (q) *q = *what;
    if (q && net_post(ask_job, q)) return 1;
    if (q) memset(q, 0, sizeof *q);
    free(q);
    atomic_store(&g_busy, 0);
    return 0;
}

static int ask(int act, const char *server, const char *name, const char *pin) {
    Ask q = {.act = act};
    snprintf(q.server, sizeof q.server, "%s", server);
    snprintf(q.name, sizeof q.name, "%s", name ? name : "");
    snprintf(q.pin, sizeof q.pin, "%s", pin ? pin : "");
    int r = ask_this(&q);
    memset(&q, 0, sizeof q);
    return r;
}

void own_sign_in(const char *server, const char *name, const char *pin, int create) {
    if (!seatapi_name_ok(name)) net_note_set(sfmp_tr(NULL, K("sfmp.tag.rule", "A gamertag is 3 to 16 letters, digits, _ or -.")));
    else if (pin[0] ? !seatapi_pin_ok(pin) : !create) net_note_set(sfmp_tr(NULL, K("sfmp.own.pin_rule", "A PIN is six digits.")));
    else ask(create ? ASK_CREATE : ASK_SIGN_IN, server, name, pin);
}

void own_accept(const char *server) { ask(ASK_ACCEPT, server, NULL, NULL); }
void own_delete(const char *server, const char *name) {
    Ask q = {.act = ASK_DELETE};
    snprintf(q.server, sizeof q.server, "%s", server);
    snprintf(q.name, sizeof q.name, "%s", name);
    own_seat(q.in_use, sizeof q.in_use);
    plat_lock(&g_lock);
    Ask before = g_delete;
    g_delete = q;
    plat_unlock(&g_lock);
    if (before.server[0] && (strcmp(before.server, q.server) || strcmp(before.in_use, q.in_use) || !same(before.name, q.name))) not_deleted(before.name);
    delete_next();
}

void own_view(const char *server, OwnView *v) {
    memset(v, 0, sizeof *v);
    plat_lock(&g_lock);
    if (g_new_policy_text) {
        free(g_policy_text);
        g_policy_text = g_new_policy_text, g_new_policy_text = NULL, g_policy_rev++;
        memcpy(g_policy, g_new_policy, sizeof g_policy);
        memcpy(g_policy_of, g_new_policy_of, sizeof g_policy_of);
    }
    if (!strcmp(g_policy_of, server)) v->policy = g_policy_text, v->policy_rev = g_policy_rev;
    if (!strcmp(g_new_pin_of, server)) snprintf(v->new_pin, sizeof v->new_pin, "%s", g_new_pin);
    v->busy = atomic_load(&g_busy);
    uint64_t now = plat_ms();
    int again = !v->policy && !v->busy && (!g_policy_at || now - g_policy_at > 5000);
    if (again) g_policy_at = now;
    plat_unlock(&g_lock);
    if (again) ask(ASK_POLICY, server, NULL, NULL);
}

int own_friends(const char *server, SeatApiFriends *out, int often) {
    uint64_t now = plat_ms();
    plat_lock(&g_lock);
    int here = !strcmp(g_friends_of, server);
    if (here) *out = g_friends;
    int again = !here || !g_friends_at || now - g_friends_at > (often ? 10000u : 60000u);
    plat_unlock(&g_lock);
    if (again && ask(ASK_FRIENDS, server, NULL, NULL)) {
        plat_lock(&g_lock);
        g_friends_at = now;
        plat_unlock(&g_lock);
    }
    return here;
}

int own_friend(const char *server, const char *name, int remove) { return ask(remove ? ASK_REMOVE : ASK_ADD, server, name, NULL); }
