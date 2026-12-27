// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// Account, the ONLINE tab's one entry for getting connected:
//   - who plays: Infinity's ready-made account page (infinity-sdk/parts), drawn with SpaceAnimalsRecomp's builder; or, on a
//     server with name-and-PIN accounts of its own, that account (own.c), the server's privacy policy, sign out, delete;
//   - the server: the nearest official one is taken without asking (net.c); here are the seat, the list, an address typed in.
// A sign-in that ONLINE BATTLE started is held while the page is over the game (online.c) and goes on on its own once the
// player is ready, so the last step only closes the window.
#include "net.h"
#include "infinity_load.h"
#include "infinity_page.h"
#include "plat.h"
#include "seatapi.h"
#include "ui_online.h"
#include "ui_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DOC_POLICY "sfmp.account.policy"

static const SfmpText kPlay = {K("sfmp.account.play", "Take me to the game")};
static const SfmpText kAsking = {K("sfmp.srv.asking", "Asking the server...")};

static uint32_t g_doc_rev;     // the policy the runtime has as a document; 0: none
static uint32_t g_qr;          // the QR code's texture, and what is in it
static uint32_t g_qr_hash;

// The table of infinity_load.h is each source file's own.
static Infinity *hold(void) {
    static int loaded;
    Infinity *inf = net_hold();
    if (inf && !loaded && !(loaded = infinity_load(net_library(), plat_dl_sym))) {
        net_release();
        return NULL;
    }
    return inf;
}

static void heading(const SarUiBuilder *b, const char *text) {
    if (SAR_UI_HAS(b, SarUiBuilder, heading) && b->heading) b->heading(b, text);
    else b->section(b, text);
}
static void name_field(const SarUiBuilder *b, const char *id, const char *label, const char *hint, char *text, int cap) {
    const SarUiTextRule rule = {.size = sizeof rule, .flags = SAR_INPUT_NAME, .min_chars = 3, .max_chars = SEATAPI_NAME_MAX};
    if (SAR_UI_HAS(b, SarUiBuilder, row_text2) && b->row_text2) b->row_text2(b, id, label, hint, text, cap, &rule);
    else b->row_text(b, id, label, hint, text, cap, rule.flags);
}
// 1 yes, -1 no, 0 not answered. A runtime without questions: the press that led here was the yes.
static int ask(const SarUiBuilder *b, const char *id, const char *title, const char *text, const char *yes, uint32_t style) {
    if (!SAR_UI_HAS(b, SarUiBuilder, ask) || !b->ask) return 1;
    const char *const answers[1] = {yes};
    int r = b->ask(b, id, title, text, answers, 1, style);
    return r > 0 ? 1 : r;
}
// A line with a person's picture, or a state's dot
static int item(const SarUiBuilder *b, const char *id, const char *title, const char *detail, uint32_t tone, SarUiIcon icon, const char *action) {
    const char *const actions[1] = {action};
    if (SAR_UI_HAS(b, SarUiBuilder, list_item2) && b->list_item2) {
        SarUiListItem it = {.size = sizeof it, .id = id, .title = title, .detail = detail, .icon = icon, .tone = tone,
                            .actions = action ? actions : NULL, .n_actions = action != NULL};
        return b->list_item2(b, &it);
    }
    return b->list_item(b, id, title, detail, NULL, SAR_UI_BADGE_NONE, action ? actions : NULL, action != NULL);
}

// ---- Infinity's account page
#define B ((const SarUiBuilder *)user)

static void p_heading(void *user, const char *text) { heading(B, text); }
static void p_text(void *user, uint32_t tone, const char *text) {
    static const uint32_t tones[] = {SAR_UI_TONE_NORMAL, SAR_UI_TONE_DIM, SAR_UI_TONE_OK, SAR_UI_TONE_WARN, SAR_UI_TONE_ERROR};
    B->text(B, tone < sizeof tones / sizeof tones[0] ? tones[tone] : SAR_UI_TONE_NORMAL, text);
}
static void p_busy(void *user, const char *text) { B->busy(B, text); }
static int p_button(void *user, const char *id, const char *label, uint32_t style, uint32_t enabled) {
    if (!enabled) B->disabled(B, 1);
    int hit = B->button(B, id, label, style == INFINITY_BUTTON_MAIN ? SAR_UI_BUTTON_PRIMARY : style == INFINITY_BUTTON_DANGER ? SAR_UI_BUTTON_DANGER : SAR_UI_BUTTON_NORMAL);
    if (!enabled) B->disabled(B, 0);
    return hit && enabled;
}
static void p_field(void *user, const char *id, const char *label, const char *hint, char *text, uint32_t cap) {
    name_field(B, id, label, hint, text, (int)cap);
}
static int p_ask(void *user, const char *id, const char *question, const char *yes, uint32_t style) {
    return ask(B, id, question, NULL, yes, style == INFINITY_BUTTON_DANGER ? SAR_UI_BUTTON_DANGER : SAR_UI_BUTTON_PRIMARY);
}
static void p_player(void *user, const char *name, const char *avatar_url, uint32_t tone, const char *state) {
    const SarUiIcon icon = {.kind = SAR_UI_ICON_AVATAR, .texture = ui_avatar_texture(avatar_url), .name = name};
    B->list_begin(B, "account.player", "");
    item(B, "account.me", name, NULL, SAR_UI_TONE_NORMAL, icon, NULL);
    B->list_end(B);
    if (state && state[0]) p_text(user, tone, state);
}
// Dark on white with four white squares around it, eight pixels each
static void p_qr(void *user, const uint8_t *squares, uint32_t size) {
    enum { EDGE = 4, SCALE = 8, MOST = 100 };
    const SarUiApi *ui = ui_api();
    if (!ui || !ui->texture_create || !size || size > MOST) return;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < size * size; i++) h = (h ^ squares[i]) * 16777619u;
    if (!g_qr || h != g_qr_hash) {
        const uint32_t side = (size + 2 * EDGE) * SCALE;
        uint8_t *rgba = malloc((size_t)side * side * 4);
        if (!rgba) return;
        memset(rgba, 255, (size_t)side * side * 4);
        for (uint32_t y = 0; y < size * SCALE; y++)
            for (uint32_t x = 0; x < size * SCALE; x++)
                if (squares[y / SCALE * size + x / SCALE]) memset(rgba + ((size_t)(y + EDGE * SCALE) * side + x + EDGE * SCALE) * 4, 0, 3);
        if (g_qr && ui->texture_destroy) ui->texture_destroy(ui->ctx, g_qr);
        g_qr = ui->texture_create(ui->ctx, (int)side, (int)side, rgba, (int)side * 4, 0);
        g_qr_hash = h;
        free(rgba);
    }
    if (g_qr) B->image(B, g_qr, 300, 300);
}
static int p_open_url(void *user, const char *url) {
    (void)user;
    return ui_open_url(url);
}
static void p_play(void *user) {
    (void)user;
    ui_close();   // the window over the game
}
static const char *p_translate(void *user, const char *key, const char *english) {
    if (!strcmp(key, "infinity.play")) return sfmp_tr(B, kPlay.key, kPlay.en);
    return sfmp_sdk_tr(B, key, english);
}
#undef B

#ifdef _WIN32
#define ACCOUNT_FILE "%APPDATA%\\Infinity\\accounts.dat"
#else
#define ACCOUNT_FILE "~/.config/infinity/accounts.dat"
#endif
// An account that can't play: the page has the reason and Sign out. What helps is said here.
static void held_part(const SarUiBuilder *b) {
    char why[200], file[SFMP_PATH + 20];
    if (!net_unreadable(why, sizeof why)) {
        b->text(b, SAR_UI_TONE_DIM, T(K("sfmp.infinity.held", "If this has been settled, sign out and sign in again: that often helps.")));
        return;
    }
    // Signing out or in doesn't help here: the library never writes over an account file that it can't read
    if (sfmp_env_folder("INFINITY_ACCOUNTS_DIR", file, sizeof file)) strcat(file, "/accounts.dat");
    else snprintf(file, sizeof file, "%s", ACCOUNT_FILE);
    SAY(SAR_UI_TONE_WARN, K("sfmp.infinity.unreadable", "The file with your sign-in can't be read, so no sign-in can be saved on this computer ({why})."), "why", why);
    SAY(SAR_UI_TONE_NORMAL, K("sfmp.infinity.unreadable_do", "Start the computer again. If it stays like this, close the game and the Infinity Launcher, rename "
                                                            "{file}, and sign in again."), "file", file);
}

static void infinity_part(const SarUiBuilder *b) {
    Infinity *inf = hold();
    if (!inf) {
        b->text(b, SAR_UI_TONE_WARN, T(K("sfmp.infinity.missing", "A part of the mod is missing (the Infinity library). Install the mod again to sign in with Infinity.")));
        return;
    }
    const SarUiApi *api = ui_api();
    InfinityPageUi ui = {
        .size = sizeof ui, .opened = (uint32_t)b->opened, .user = (void *)b,
        .heading = p_heading, .text = p_text, .busy = p_busy, .button = p_button, .field = p_field, .ask = p_ask,
        .player = p_player, .qr = api && api->texture_create ? p_qr : NULL, .open_url = p_open_url,
        .play = b->host == SAR_UI_HOST_GAME ? p_play : NULL,   // the start screen has no game to go to
        .translate = p_translate,
    };
    infinity_page(inf, &ui);
    InfinityAccount a = {.size = sizeof a};
    const int held = infinity_account(inf, &a) == INFINITY_OK && a.state == INFINITY_ACCOUNT_HELD;
    net_release();
    if (held) held_part(b);
}

// ---- a server with name-and-PIN accounts of its own
static void policy_part(const SarUiBuilder *b, const OwnView *v) {
    const SarUiApi *ui = ui_api();
    if (!v->policy) {
        b->busy(b, T(K("sfmp.account.policy_loading", "Reading the privacy policy...")));
        return;
    }
    if (!v->policy[0]) return;
    b->section(b, T(K("sfmp.account.policy", "Privacy policy")));
    if (!ui || !SAR_UI_HAS(ui, SarUiApi, document_set) || !ui->document_set || !SAR_UI_HAS(b, SarUiBuilder, document) || !b->document) {
        b->text(b, SAR_UI_TONE_DIM, v->policy);
        return;
    }
    if (g_doc_rev != v->policy_rev && ui->document_set(ui->ctx, DOC_POLICY, v->policy, strlen(v->policy))) g_doc_rev = v->policy_rev;
    if (g_doc_rev == v->policy_rev) b->document(b, DOC_POLICY);
}

static void own_part(const SarUiBuilder *b, const char *server) {
    static char name[SEATAPI_NAME_MAX + 1], pin[SEATAPI_PIN_LEN + 1], typed_for[256];
    static enum { ASKED_NOTHING, ASKED_OUT, ASKED_DELETE } asked;
    OwnAccount a;
    OwnView v;
    own_read(server, &a);
    own_view(server, &v);
    if (b->opened || strcmp(typed_for, server)) {   // what was typed for one server never goes to another
        name[0] = 0, asked = ASKED_NOTHING;
        memset(pin, 0, sizeof pin);
        snprintf(typed_for, sizeof typed_for, "%s", server);
    }
    heading(b, T(K("sfmp.own.title", "Your gamertag on this server")));
    if (!a.name[0] || !a.pin[0]) {
        b->text(b, SAR_UI_TONE_NORMAL, T(K("sfmp.own.about", "This server has accounts of its own. Don't use your Infinity PIN here.")));
        name_field(b, "own.name", T(K("sfmp.own.gamertag", "Gamertag")), T(K("sfmp.tag.hint", "3 to 16 letters, digits, _ or -")), name, (int)sizeof name);
        b->row_text(b, "own.pin", T(K("sfmp.own.pin", "PIN")), NULL, pin, (int)sizeof pin, SAR_INPUT_DIGITS | SAR_INPUT_PASSWORD);
        if (v.busy) {
            b->busy(b, sfmp_tr(b, kAsking.key, kAsking.en));
            return;
        }
        int in = b->button(b, "own.in", T(K("sfmp.own.sign_in", "Sign in")), SAR_UI_BUTTON_PRIMARY);
        int make = b->button(b, "own.new", T(K("sfmp.own.create", "Make a new gamertag")), SAR_UI_BUTTON_NORMAL);
        if (in || make) {
            own_sign_in(server, name, pin, make);
            memset(pin, 0, sizeof pin);
        }
        return;
    }
    b->text(b, SAR_UI_TONE_OK, a.name);
    if (v.new_pin[0]) {
        b->section(b, T(K("sfmp.own.your_pin", "Your PIN")));
        b->text(b, SAR_UI_TONE_NORMAL, v.new_pin);
        b->text(b, SAR_UI_TONE_WARN, T(K("sfmp.own.keep_pin", "Keep it: it signs you in on another PC.")));
    }
    if (!a.consent) {
        b->text(b, SAR_UI_TONE_NORMAL, T(K("sfmp.privacy.consent_prompt", "Accept the privacy policy to play online.")));
        policy_part(b, &v);
        // what SpaceAnimalsMP keeps, and for whom
        b->text(b, SAR_UI_TONE_NORMAL, T(K("sfmp.account.p1", "SpaceAnimalsMP's online play and friends are for adults: you must be 18 or older.")));
        b->text(b, SAR_UI_TONE_NORMAL,
                T(K("sfmp.account.p2", "The server keeps your gamertag, your friends and any report you file. Unused gamertags are deleted "
                                       "after a month; you can delete yours any time (ONLINE > Account).")));
        b->text(b, SAR_UI_TONE_DIM,
                T(K("sfmp.account.p3", "The mod keeps no history of your matches on this device. Its logs of the last two starts can have "
                                       "gamertags of players you met in them, and a bug report takes them along.")));
        if (!v.busy && v.policy && b->button(b, "own.accept", T(K("sfmp.privacy.accept_btn", "I'm 18 or older and I accept the privacy policy")), SAR_UI_BUTTON_PRIMARY))
            own_accept(server);
    } else if (b->host == SAR_UI_HOST_GAME && b->button(b, "own.play", sfmp_tr(b, kPlay.key, kPlay.en), SAR_UI_BUTTON_PRIMARY)) {
        ui_close();
    }
    if (v.busy) b->busy(b, sfmp_tr(b, kAsking.key, kAsking.en));
    if (b->button(b, "own.out", T(K("sfmp.own.sign_out", "Sign out")), SAR_UI_BUTTON_NORMAL)) asked = ASKED_OUT;
    if (b->button(b, "own.delete", T(K("sfmp.own.delete", "Delete my gamertag")), SAR_UI_BUTTON_DANGER)) asked = ASKED_DELETE;
    if (asked == ASKED_OUT) {
        int r = ask(b, "own.out_ask", T(K("sfmp.own.sign_out_q", "Sign out on this PC?")),
                    T(K("sfmp.own.sign_out_text", "Your gamertag stays on the server. Sign in again with its PIN.")),
                    T(K("sfmp.own.sign_out", "Sign out")), SAR_UI_BUTTON_DANGER);
        if (r) asked = ASKED_NOTHING;
        if (r == 1) {
            own_forget(server);
            net_apply();
            friends_wake();
            ui_nav_sync();
        }
    } else if (asked == ASKED_DELETE) {
        char title[120];
        sfmp_trf(b, title, sizeof title, K("sfmp.own.delete_q", "Delete {name}?"), "name", a.name, NULL);
        int r = ask(b, "own.delete_ask", title,
                    T(K("sfmp.own.delete_text", "Anyone can take this gamertag afterwards. This can't be undone.")),
                    T(K("sfmp.own.delete_yes", "Delete")), SAR_UI_BUTTON_DANGER);
        if (r) asked = ASKED_NOTHING;
        if (r == 1) own_delete(server, a.name);
    }
    memset(&a, 0, sizeof a);
}

// ---- the server
static void seat_part(const SarUiBuilder *b, const char *server, const char *why, int state) {
    const char *line = T(K("sfmp.account.seat_none", "No seat yet"));
    uint32_t tone = SAR_UI_TONE_DIM;
    if (server[0]) b->text(b, SAR_UI_TONE_NORMAL, server);
    if (b->host != SAR_UI_HOST_GAME) return;   // the start screen has no seat
    if (state == SEAT_SEATED) line = T(K("sfmp.account.seat_seated", "Seated: online play is ready")), tone = SAR_UI_TONE_OK;
    else if (state == SEAT_WAITING) line = T(K("sfmp.account.seat_waiting", "Taking a seat...")), tone = SAR_UI_TONE_WARN;
    else if (state == SEAT_REFUSED) line = T(K("sfmp.account.seat_refused", "The server refused this account")), tone = SAR_UI_TONE_ERROR;
    else if (state == SEAT_NO_PLAYER) line = T(K("sfmp.seat.sign_in", "Sign in to play online.")), tone = SAR_UI_TONE_WARN;
    b->list_begin(b, "mod.status", "");
    item(b, "mod.seat", T(K("sfmp.account.seat", "Seat")), line, tone, (SarUiIcon){0}, NULL);
    b->list_end(b);
    if ((state == SEAT_REFUSED || state == SEAT_WAITING) && why[0]) b->text(b, state == SEAT_REFUSED ? SAR_UI_TONE_ERROR : SAR_UI_TONE_WARN, why);
}

static void server_part(const SarUiBuilder *b, const char *server, const char *why, int state) {
    static NetServer list[NET_SERVERS];
    static char typed[256];
    char note[256], saved[256];
    const int stands_in = own_stood_in_for(saved, sizeof saved) && strcmp(saved, server) != 0;
    int failed, n = net_servers(list, NET_SERVERS, &failed), any = 0;
    b->section(b, T(K("sfmp.server.title", "Server")));
    seat_part(b, server, why, state);
    if (stands_in) {
        char text[700];
        sfmp_trf(b, text, sizeof text, K("sfmp.server.stands_in", "{old} doesn't answer right now. You play on {server} for now. The next start of the game asks {old} first."),
                 "old", saved, "server", server, NULL);
        b->text(b, SAR_UI_TONE_WARN, text);
    }
    if (net_note(note, sizeof note)) b->text(b, SAR_UI_TONE_WARN, note);
    if (!server[0] && net_missing())
        b->text(b, SAR_UI_TONE_WARN, T(K("sfmp.server.no_library", "There is no server to play on, because Infinity's library is missing from the mod. Install the "
                                                                   "mod again.")));
    else if (!server[0] && failed && !n)
        b->text(b, SAR_UI_TONE_WARN, T(K("sfmp.server.none", "There is no server to play on yet, because the server list can't be read. It is tried again by "
                                                             "itself. Check your connection.")));
    else if (!server[0] && net_none_answers())
        b->text(b, SAR_UI_TONE_WARN, T(K("sfmp.server.none_answers", "No official server answers right now. It is tried again by itself. You can also choose a "
                                                                     "server here.")));
    else if (!n) b->text(b, SAR_UI_TONE_DIM, failed || net_missing() ? T(K("sfmp.server.list_failed", "The server list can't be read right now."))
                                                                : T(K("sfmp.server.looking", "Looking for servers...")));
    for (int i = 0; i < n; i++) {   // the official ones come first
        if (!i || list[i].official != list[i - 1].official) {
            if (any++) b->list_end(b);
            b->section(b, list[i].official ? T(K("sfmp.server.official", "Official servers")) : T(K("sfmp.server.community", "Community servers")));
            b->list_begin(b, list[i].official ? "srv.official" : "srv.community", "");
        }
        char id[24], detail[96], ms[24] = "";
        unsigned h = 2166136261u;
        for (const char *p = list[i].address; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
        snprintf(id, sizeof id, "srv.%08x", h);
        if (list[i].ms >= 0) snprintf(ms, sizeof ms, ", %d ms", list[i].ms);
        snprintf(detail, sizeof detail, "%s%s%u/%u%s", list[i].region, list[i].region[0] ? ", " : "", (unsigned)list[i].players, (unsigned)list[i].max_players, ms);
        int used = !strcmp(list[i].address, server) && !stands_in;   // (one that stands in can be chosen for good)
        if (item(b, id, list[i].name, detail, used ? SAR_UI_TONE_OK : SAR_UI_TONE_NORMAL, (SarUiIcon){0},
                 used ? NULL : T(K("sfmp.account.choose", "Choose"))) && !used)
            net_choose(list[i].address, 0);
    }
    if (any) b->list_end(b);
    b->row_text(b, "srv.address", T(K("sfmp.server.address", "Another server's address")), "https://...", typed, (int)sizeof typed, 0);
    if (typed[0] && b->button(b, "srv.use", T(K("sfmp.server.use", "Use this server")), SAR_UI_BUTTON_NORMAL)) net_choose(typed, 1);
}

// ---- About: the attribution line NobodyPlaysLonelyNow's license asks for (npln/ADDITIONAL-TERMS.md sections 1 and 3),
// on every state of the page, as written and untranslated, its link one press away; beside it the license and where
// SpaceAnimalsMP's source is.
#define NPLN_URL "https://github.com/InfinityMP/NobodyPlaysLonelyNow"
#define SFMP_SOURCE_URL "https://github.com/anarqz/SpaceAnimalsMP"
static const char *const kAttribution = "Built on NobodyPlaysLonelyNow by anarqz, " NPLN_URL;
static const char *const kLicenseLine = "GNU AGPL-3.0-or-later + ADDITIONAL-TERMS.md";
static void about(const SarUiBuilder *b) {
    b->section(b, T(K("sfmp.account.about", "About")));
    b->text(b, SAR_UI_TONE_NORMAL, kAttribution);
    if (b->button(b, "about.npln", NPLN_URL, SAR_UI_BUTTON_NORMAL)) ui_open_url(NPLN_URL);
    b->text(b, SAR_UI_TONE_DIM, kLicenseLine);
    b->text(b, SAR_UI_TONE_DIM, T(K("sfmp.account.source", "SpaceAnimalsMP's source code:")));
    if (b->button(b, "about.source", SFMP_SOURCE_URL, SAR_UI_BUTTON_NORMAL)) ui_open_url(SFMP_SOURCE_URL);
}

void ui_account_build(const SarUiBuilder *b, void *user) {
    (void)user;
    char server[256], why[256];
    int state = seat_status(server, sizeof server, NULL, 0, why, sizeof why);
    ui_shown(UI_SEEN_PAGES);
    if (!server[0] && own_seat(why, sizeof why)) {   // (no seat was asked for in this run)
        seatapi_base(why, server, sizeof server);
        why[0] = 0;
    }
    // The Discord welcome, once, to a player who is set up: never over the setup, nor while ONLINE BATTLE waits (closing
    // the welcome would close the window the sign-in is held in)
    if (ui_online_step() == UI_STEP_DONE && !online_sign_in_held() && state != SEAT_WAITING && state != SEAT_REFUSED) ui_discord_first_visit();
    if (b->opened) net_note_set(NULL);
    net_look();
    if (seat_kind() == SEAT_KIND_OWN) own_part(b, server);
    else infinity_part(b);
    server_part(b, server, why, state);
    about(b);
}

void ui_account_start(void) { g_doc_rev = 0, g_qr = 0; }   // the runtime holds no document and no texture of ours
void ui_account_closed(void) { ui_account_start(); }
