// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/InfinityMP/SpaceAnimalsMP
// Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
// (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
//! The SpaceAnimalsMP server, `server` (`server.exe` on Windows): NobodyPlaysLonelyNow's server program (`npln/rust/server`,
//! which says what its commands are) as SpaceAnimalsMP, with the game's rules.

use npln_server::Game;
use seat::roster::Words;

/// What the seat server calls a match that is being played: the words SpaceAnimalsMP's server has used since 0.1.0, which
/// the status pages that show it read.
const WORDS: Words = Words { playing: "racing", started_at: "raceStartedAt", ended_at: "raceEndedAt", map: "course" };

#[tokio::main]
async fn main() {
    let seats = seat::Options { words: WORDS, ..Default::default() };
    npln_server::run_game(starfox_rules::PRODUCT, Game::Npln(std::sync::Arc::new(starfox_rules::StarFoxRules)), seats).await
}

#[cfg(test)]
mod tests {
    use super::*;
    use seat::roster::{LobbyList, LobbyReport, Roster, Rules};

    /// The released mods work these ids out by themselves (native/src/online.c), and friends are known by them.
    #[test]
    fn a_player_s_id_never_changes() {
        product::install(starfox_rules::PRODUCT);
        assert_eq!(starfox_rules::user_id("Fox"), "d5c70584-abe7-56d4-a071-2be3");
        assert_eq!(starfox_rules::user_id("FoxMcCloud"), "3f1ae3c2-e9b4-5da0-af42-8745");
    }

    /// A status page that was made for an earlier version reads the same words.
    #[test]
    fn a_match_is_told_in_the_words_of_earlier_versions() {
        product::install(starfox_rules::PRODUCT);
        let issuer = ticket::Issuer::new("t", ticket::Issuer::generate());
        let mut roster = Roster::new(Rules { words: WORDS, ..Rules::default() }, issuer);
        let ann = roster.join("Ann", 1_000).unwrap().view.session_id;
        let playing = LobbyReport {
            kind: "matchmade".into(),
            state: "in_event".into(),
            capacity: 8,
            members: vec![(ann, 1)],
            names: vec![Some("Ann".into())],
            started_at: Some(1_500),
            ended_at: Some(1_200),
            ..Default::default()
        };
        roster.report_list(LobbyList { lobbies: vec![playing], ..Default::default() }, 2_000);
        let told = serde_json::to_value(roster.lobbies(2_000)).unwrap();
        let room = &told["lobbies"][0];
        assert_eq!(room["state"], "racing", "{told}");
        assert_eq!((&room["raceStartedAt"], &room["raceEndedAt"]), (&1_500.into(), &1_200.into()));
        let names: Vec<&str> = room.as_object().unwrap().keys().map(String::as_str).collect();
        assert!(names.contains(&"course") && !names.contains(&"map") && !names.contains(&"startedAt"), "{names:?}");
    }
}
