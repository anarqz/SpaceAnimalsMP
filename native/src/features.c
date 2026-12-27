// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// The player-facing features. Each is driven by a setting in mod-settings/starfoxmp.ini and answers with a notice and a
// line in starfoxmp.log; where SpaceAnimalsRecomp offers extension("ui", 1), ui.c shows the same on a page.
//
//   debug = 1          debug mode: every traced call in the log (verbose), online or not
//   seat = URL         the server; none: the nearest official one is taken (net.c). seat.c plays there
//   update = check     (default) look for a newer release at start and say so; install: install it when the game
//                      closes; off: never look
//   update_channel = alpha   release candidates too
//   bug_report = 1     at the next close, save the bug report zip (logs, settings, no secrets) and log the issue link;
//                      the setting is cleared once done
//   Discord: the welcome is shown once, on the first visit to ONLINE > Account of a player who is set up (ui_welcome.c,
//   setting discord_shown).
#include "net.h"
#include "infinity_report.h"
#include "infinity_update.h"
#include "plat.h"
#include "ui_online.h"

#include <stdio.h>
#include <string.h>

// SpaceAnimalsMP's own Discord invitation (from INFINITY-INFRA); "" shows none
#define DISCORD_INVITE "https://discord.gg/CE4yubxBR4"

static int is(const char *key, const char *value) {
    char v[64];
    return own_setting(key, NULL, v, sizeof v) && !strcmp(v, value);
}

int features_debug_mode(void) { return is("debug", "1"); }
// The trace reads g_cfg.verbose at every call, so the page's toggle counts at once; off goes back to `verbose`.
void features_debug_set(int on) {
    own_setting_set("debug", on ? "1" : "0");
    g_cfg.verbose = on || is("verbose", "1");
    sfmp_log("debug mode %s", on ? "on" : "off");
}
const char *features_discord(void) { return DISCORD_INVITE; }

// ---- updates (infinity-sdk/parts)
#ifdef SFMP_TESTING
const char *features_test_version = SFMP_VERSION;
#define THIS_VERSION features_test_version
#else
#define THIS_VERSION SFMP_VERSION
#endif
static atomic_int g_tell;   // a newer version is told once: at a start that looks for one

static void update_changed(void *user) {
    (void)user;
    InfinityUpdate u = {.size = sizeof u};
    ui_invalidate();
    if (!infinity_update_state(&u) || u.state != INFINITY_UPDATE_AVAILABLE || !atomic_exchange(&g_tell, 0)) return;
    if (is("update", "install"))
        sfmp_notice(8, K("sfmp.update.found_install", "SpaceAnimalsMP {version} is available: it installs when the game closes."), "version",
                    u.latest, NULL);
    else
        sfmp_notice(8, K("sfmp.update.found", "SpaceAnimalsMP {version} is available (set update = install in mod-settings/starfoxmp.ini)."), "version", u.latest,
                    NULL);
}
static void update_quit(void *user) {
    (void)user;
    g_api->quit();
}
static const char *update_text(void *user, const char *key, const char *english) {
    (void)user;
    char full[64];
    return (size_t)snprintf(full, sizeof full, "sdk.%s", key) < sizeof full ? sfmp_sdk_tr(NULL, full, english) : english;
}

// ask: look for a release now and then by itself. closing: the player is closing the game, so there is nothing to quit,
// and the updater must not start it again: without a quit it installs at once and the next start loads the new files.
static void updates_open(int ask, int closing) {
    char data[SFMP_PATH];
    int elsewhere = sfmp_env_folder("SFMP_DATA_DIR", data, sizeof data);
    InfinityUpdateConfig c = {
        .size = sizeof c,
        .flags = (ask ? INFINITY_UPDATE_ASK : 0u) | (is("update_channel", "alpha") ? INFINITY_UPDATE_TRIALS : 0u),
        .version = THIS_VERSION, .mod_folder = sfmp_folder(), .data_folder = elsewhere ? data : NULL,
        .changed = closing ? NULL : update_changed, .log = sfmp_common_log, .quit = closing || !g_api->quit ? NULL : update_quit, .text = update_text,
    };
    if (infinity_update_open(&c) && !closing) update_changed(NULL);   // what it knew already
}
void features_updates_begin(void) { updates_open(0, 0); }   // (nothing when it is open)

static void updates_end(void) {
    InfinityUpdate u = {.size = sizeof u};
    if (!infinity_update_state(&u) || u.checking) return;   // a request on its way: the process ends without waiting for it
    int install = is("update", "install") && u.state == INFINITY_UPDATE_AVAILABLE && u.can_install;
    infinity_update_close();
    if (!install) return;
    updates_open(0, 1);
    sfmp_log("update: installing %s: %s", u.latest, infinity_update_install() ? "the updater runs" : "failed");
    infinity_update_close();
}

void features_start(void) {
    own_migrate();     // the official server's old address in the settings, rewritten once
    net_start();
    friends_start();
    atomic_store(&g_tell, !is("update", "off"));
    if (atomic_load(&g_tell)) updates_open(1, 0);
    // The Discord welcome is asked once the player is set up, on Account (ui_discord_first_visit), never at
    // the start: here only the log names the invitation.
    if (DISCORD_INVITE[0]) sfmp_log("community: SpaceAnimalsMP's Discord is %s", DISCORD_INVITE);
}

// ---- the bug report (infinity-sdk/parts)
// Players put it into a public issue: the logs go in as copies without addresses (clean.c), and the log of the run before this
// one only when this version wrote it.
void features_bug_report(InfinityReport *out) {
    enum { FILES = 5 };
    // one report at a time: the worker's, or the exit's after it
    static char dir[SFMP_PATH], logs[SFMP_PATH], path[FILES][SFMP_PATH + 40], data[SFMP_PATH], to[SFMP_PATH], copy[FILES][SFMP_PATH + 20];
    const char *game = g_api->cfg_get ? g_api->cfg_get("RECOMP_GAME_DIR") : NULL;
    const char *log = g_api->cfg_get ? g_api->cfg_get("RECOMP_LOG_PATH") : NULL;   // this run's: --log names another one
    char in_zip[200], server[256], cleaned[300], name[32], facts[700], ticket_or_key[SEATAPI_SECRET_MAX + 1];
    if (!(game && *game && sfmp_utf8(game, dir, sizeof dir))) {
        snprintf(dir, sizeof dir, "%s", sfmp_folder());
        sfmp_up(dir), sfmp_up(dir);   // mods/<mod> is two levels under the game folder
    }
    if (log && *log && sfmp_utf8(log, logs, sizeof logs)) {
        snprintf(path[0], sizeof path[0], "%s", logs);
        size_t n = sfmp_up(logs);
        snprintf(in_zip, sizeof in_zip, "SpaceAnimalsRecomp/%s", path[0] + n + (path[0][n] == '/' || path[0][n] == '\\'));
    } else {
        snprintf(path[0], sizeof path[0], "%s/recomp_run.log", dir);
        snprintf(logs, sizeof logs, "%s", dir);
        snprintf(in_zip, sizeof in_zip, "SpaceAnimalsRecomp/recomp_run.log");
    }
    snprintf(path[1], sizeof path[1], "%s/starfoxmp.log", sfmp_folder());
    snprintf(path[2], sizeof path[2], "%s/recomp.ini", dir);
    snprintf(path[3], sizeof path[3], "%s/recomp_run_precedent.log", logs);
    snprintf(path[4], sizeof path[4], "%s/preparation.log", logs);
    static const char *const kName[FILES] = {NULL, "starfoxmp.log", "SpaceAnimalsRecomp/recomp.ini", "SpaceAnimalsRecomp/recomp_run_precedent.log",
                                             "SpaceAnimalsRecomp/preparation.log"};
    InfinityReportFile files[FILES];
    uint32_t nfiles = 0;
    if (!sfmp_data_folder(data, sizeof data)) snprintf(data, sizeof data, "%s", sfmp_folder());
    plat_mkdirs(data);
    for (int i = 0; i < FILES; i++) {
        snprintf(copy[i], sizeof copy[i], "%s/bug-%d.log", data, i);
        if (sfmp_clean_copy(path[i], copy[i], i == 3 ? "SpaceAnimalsMP " SFMP_VERSION " on SpaceAnimalsRecomp " : NULL))
            files[nfiles++] = (InfinityReportFile){copy[i], i ? kName[i] : in_zip, i > 2 ? INFINITY_REPORT_IF_ROOM : 0};
    }
    seat_status(server, sizeof server, name, sizeof name, NULL, 0);
    sfmp_clean(server, cleaned, sizeof cleaned);
    snprintf(facts, sizeof facts, "SpaceAnimalsRecomp: %s\nServer: %s\nDebug mode: %s", g_api->port_version ? g_api->port_version : "?",
             server[0] ? cleaned : "none", features_debug_mode() ? "on" : "off");
    // the ticket, the PIN of the server's own account, and what an older version kept in its place
    OwnAccount own;
    own_read(server, &own);
    own_setting("pin", NULL, ticket_or_key, sizeof ticket_or_key);
    const char *secrets[3];
    uint32_t n = 0;
    if (g_cfg.ticket[0]) secrets[n++] = g_cfg.ticket;
    if (own.pin[0]) secrets[n++] = own.pin;
    if (ticket_or_key[0]) secrets[n++] = ticket_or_key;
    int elsewhere = sfmp_env_folder("SFMP_REPORT_DIR", to, sizeof to);   // the tests'
    const InfinityReportConfig c = {
        .size = sizeof c, .file_count = nfiles, .id = "starfoxmp", .name = "SpaceAnimalsMP", .version = SFMP_VERSION,
        .issues = "https://github.com/anarqz/SpaceAnimalsMP/issues/new?template=bug_report.yml&labels=bug", .facts = facts,
        .secrets = secrets, .secret_count = n, .files = files, .folder = elsewhere ? to : dir, .to_folder = elsewhere,
    };
    memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    if (infinity_report_make(&c, out)) sfmp_log("bug report: saved %s (%u files); open %s and attach it", out->zip, (unsigned)out->files, out->url);
    else sfmp_log("bug report: not saved (%s); open %s", out->error, out->url);
    for (uint32_t i = 0; i < nfiles; i++) sfmp_remove(files[i].path);
    memset(&own, 0, sizeof own), memset(ticket_or_key, 0, sizeof ticket_or_key);
}

void features_exit(void) {
    if (is("bug_report", "1")) {
        static InfinityReport out;
        features_bug_report(&out);
        own_setting_set("bug_report", "0");
    }
    updates_end();
    friends_stop();
    net_stop();
}
