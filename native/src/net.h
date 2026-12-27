// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// The players' side of online play: Infinity (net.c, over infinity-sdk/include/infinity.h) and the servers that keep
// name-and-PIN accounts of their own (own.c, over the seat server's API). The seat itself is seat.c's.
#ifndef SFMP_NET_H
#define SFMP_NET_H

#include "sfmp.h"
#include "infinity.h"

#include "seatapi.h"

#include <stdatomic.h>

// ---- net.c: Infinity
void net_start(void);
void net_stop(void);                    // the game ends
// Infinity's library is loaded while the game runs, and is not there when the player deleted it. Between the two calls
// it stays open. NULL: online play with Infinity isn't possible; then don't release.
Infinity *net_hold(void);
void net_release(void);
void *net_library(void);                // for infinity_load, in each source file that calls it
int net_missing(void);                  // 1: the library is not there
// The player's gamertag, when they are signed in and may play. 0: they are not.
int net_player(char *name, size_t cap);
// A pass for this server, waited for until *stop. INFINITY_OK, or an INFINITY_E_* with why, for the player.
int net_pass(const char *server, char *out, size_t cap, const atomic_int *stop, char *why, size_t why_cap);
void net_playing_on(const char *server);   // friends see it and can follow; NULL: nowhere

// One worker for what waits on the network (or on a disk). arg stays the caller's. 0: not taken.
int net_post(void (*job)(void *arg), void *arg);
int net_post_text(void (*job)(void *text), const char *text);   // with a copy of its own of the text

// The servers of this game that Beholder lists.
typedef struct NetServer {
    char name[64], region[20], address[256];
    uint32_t players, max_players, official;
    int ms;                             // how far: -1 not known
} NetServer;
enum { NET_SERVERS = 60 };
uint32_t net_again_ms(uint32_t *wait);   // how long until the list is asked for again
int net_private(const char *address);   // 1: on this computer or in a home's network: somebody's own
int net_same(const char *address, const char *other);   // 1: one server, under these two addresses
void net_look(void);                    // a page shows the list: read it again now and then
int net_servers(NetServer *out, int cap, int *failed);   // official ones first, then the nearest
void net_choose(const char *address, int typed);   // the player chose it, or typed it: looks at the server, then takes it
int net_none_answers(void);             // 1: the list is there, and no official server of it answers
void net_apply(void);                   // seat_apply, on the worker

// What the last question to the network or a server came to, for the page that asked. 0: nothing to say.
int net_note(char *text, size_t cap);
void net_note_set(const char *text);    // NULL: gone
// 1 and the reason while the file with the player's sign-in cannot be read: then no sign-in can be kept either
int net_unreadable(char *why, size_t cap);
// 1 once it is known whether a player is signed in (or that Infinity is not there to say so)
int net_known(void);

// ---- own.c: a server's own accounts. They stay in the settings where 0.3.x kept them (acct.<key>.*, and pin_name, pin
// and consent18 for the server in use), so an older version finds them again.
typedef struct OwnAccount {
    char name[17], pin[48];
    int consent;                        // to the server's privacy policy, 18 or older
} OwnAccount;
// The official servers of the server list, "address,address": kept for when there is no list. 1: they are others than before.
enum { OWN_OFFICIALS_MAX = 480 };
int own_officials(const char *list);
void own_start(void);                   // once, before anything reads an account: whose the one in the settings is
int own_official(const char *server);   // 1: it is one of those
int own_setting(const char *key, const char *env, char *out, size_t cap);   // the environment, else the mod's settings
int own_setting_set(const char *key, const char *value);
int own_seat(char *out, size_t cap);    // the server in use, as own_setting: the setting `seat`, or what stands in for it
void own_stand_in(const char *server);  // instead of the player's own until the game ends; NULL: no more
int own_stood_in_for(char *base, size_t cap);   // 1: one stands in, and the player's own is base
int own_was_official(const char *origin);   // 1: an address that the official server had before
// The player's account on this server, never another server's or Infinity's. 1 with a name.
int own_read(const char *server, OwnAccount *out);
// server is the one in use from now on; identity: whose accounts it takes ("" its own).
void own_select(const char *server, const char *identity);
void own_moved(const char *server, const char *identity);   // the same: it is the server in the settings, at its new address
void own_follow(const char *server, const char *identity);   // the same, if server still is the one in use
void own_policy_changed(const char *server);   // what the player accepted is out of date: they are asked again
void own_keep(const char *server, const OwnAccount *account);
void own_forget(const char *server);

// For the pages: each starts a job, and own_view says how it goes.
void own_sign_in(const char *server, const char *name, const char *pin, int create);
void own_accept(const char *server);    // the privacy policy that own_view shows
void own_delete(const char *server, const char *name);   // the gamertag, from the server and from here; as soon as it can be asked,
                                        // unless another account or server is in use by then
typedef struct OwnView {
    int busy;
    char new_pin[8];                    // of an account that was made now: to be written down
    const char *policy;                 // the server's privacy policy, "" when it has none; NULL: not read yet. Good
                                        // until the next own_view, which only the pages' thread calls
    uint32_t policy_rev;
} OwnView;
void own_view(const char *server, OwnView *out);

// The friends of the account on this server, asked for again every minute while this is called (often: every 10 seconds).
// 1: *out is filled.
int own_friends(const char *server, SeatApiFriends *out, int often);
// remove 0: asks them, or accepts theirs; 1: ends it, declines or takes back. friends_asked says how it went.
int own_friend(const char *server, const char *name, int remove);

// ---- friends.c: one list of friends for the drawer, the invitation picker and the toasts, wherever the account is
enum { FRIENDS_OFF, FRIENDS_NO_ACCOUNT, FRIENDS_NO_CONSENT, FRIENDS_ON };
enum { FRIENDS_NOTE_NONE, FRIENDS_NOTE_OK, FRIENDS_NOTE_FAILED };
enum { FRIENDS_ADD, FRIENDS_ACCEPT, FRIENDS_DECLINE, FRIENDS_CANCEL, FRIENDS_REMOVE };
typedef struct FriendsView {
    int state, loaded, busy;            // FRIENDS_*; the list is there; an action is on its way
    int infinity;                       // the list is Infinity's
    int note;                           // FRIENDS_NOTE_*: how the last action ended, in note_text
    char note_text[480], note_name[32];
    uint32_t acted;                     // goes up with each action that ended
    char name[32];                      // whose list it is
    SeatApiFriends list;
    char join[SEATAPI_FRIENDS_MAX][64]; // for infinity_join, "": they are nowhere one can follow
} FriendsView;
void friends_start(void);
void friends_stop(void);
void friends_wake(void);                // something changed: look now
void friends_changed(void);             // and Infinity's list is another one
void friends_view(FriendsView *out);
void friends_looked_at(void);           // a page or the picker shows them: Infinity is asked every few seconds meanwhile
int friends_shown(void);                // 1 while one does
void friends_counts(int *online, int *requests);
void friends_act(int action, const char *name);
void friends_note_clear(void);
void friends_note(const char *text);    // a refusal for the drawer to show
void friends_join(const char *id);      // to where a friend plays, or to where an invitation leads
// How a question about name ended: ok, or why not in words; code is the server's own ("" none).
void friends_asked(const char *name, int ok, const char *code, const char *text);

#endif
