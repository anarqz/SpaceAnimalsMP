// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/InfinityMP/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
// Where the player's setup stands, for the sidebar, the friends shortcut and the game's sign-in (online.c). The page that
// sets it up is Account (ui_account.c).
#include "net.h"
#include "ui_online.h"

#include <string.h>

// The first step that is not settled.
int ui_online_step(void) {
    char seat[256], base[256];
    if (!own_setting("seat", "SFMP_SEAT", seat, sizeof seat) || !seatapi_base(seat, base, sizeof base)) return UI_STEP_SERVER;   // (net.c takes the nearest official one)
    if (seat_kind() == SEAT_KIND_OWN) {
        OwnAccount a;
        int has = own_read(base, &a) && a.pin[0], accepted = a.consent;
        memset(&a, 0, sizeof a);
        return !has ? UI_STEP_ACCOUNT : accepted ? UI_STEP_DONE : UI_STEP_PRIVACY;
    }
    if (net_player(NULL, 0)) return UI_STEP_DONE;
    return net_known() ? UI_STEP_ACCOUNT : UI_STEP_UNKNOWN;
}
