# Changelog

What changed for players in each SpaceAnimalsMP release, newest first. The Release workflow takes a release's notes from
its entry here: a `## <version>` heading, then the entry, with no other `## ` heading inside it.

## 0.4.1 - 2026-12-27

- **The server comes from the server list.** The mod no longer has a game server's address built in. A new player gets the nearest official server in Infinity's server list, and the mod remembers it. When the official server gets a new address, the mod finds it there: once the old one in your settings doesn't answer any more, it's replaced by the new one, with your account.
- **You stay where you are.** The server in your settings changes only when you choose another one. If it doesn't answer and isn't in the server list, for example because it's restarting, you play on an official server until you close the game, and a message names both. The next start asks your own server first, and your account there is as you left it. To stay on the official server, choose it on ONLINE > Account. A server you typed in yourself, picked in the Infinity Launcher, or run at home keeps its place even then.
- **Your account stays with the server.** Gamertags and PINs saved by earlier versions are found again, also when the official server has a new address, and also if you go back to 0.4.0.
- **Signing out is signing out.** When you sign out or delete your gamertag, its PIN is erased everywhere the mod kept it for that server, also where earlier versions put it. Your accounts on other servers stay.
- **Your PIN goes only to the server it was made for.** For servers with their own gamertags and PINs: when the Infinity Launcher put another server into the settings, the PIN of the server before could be sent to it. It no longer is.
- **No server yet?** Account says why (the server list can't be read, no official server answers, or a part of the mod is missing), and the mod keeps trying by itself, less often the longer it takes.
- **Fewer questions to servers.** Community servers are only asked for their ping while you look at the list.
- **Join works with friends on older versions.** A friend on 0.4.0 or 0.3.5 may still use an older address of the official server. Join now takes you to the official server in the list, or tells you that you're on it already.
- **Changing account or server at the last moment.** When you change your account or server just as the game goes online, the game waits up to 30 seconds for the new one, instead of an attempt that the server turns down.
- **Delete my gamertag always answers.** If the mod was reading your friends at that moment, a deletion you confirmed was lost without a word; now it's done right after, and if you change your account or server first, nothing is deleted and a message says so.

## 0.4.0 - 2026-12-26

- **Your Infinity account, the same in every game.** You stay signed in: 0.4.0 finds the account that 0.3.5 and the Infinity Launcher keep on this computer. You only have to sign in once more, on ONLINE > Account, if you update from 0.3.4 or older or were signed out. You keep your gamertag, your friends and your place on the server.
- **Join friends where they play.** The Friends drawer (Y) shows who is on another server, with **Join**, and the invitations friends send you through Infinity. Join goes to servers in the server list and tells you which one you're on now. If a friend plays on any other server, you're told its address, and nothing changes unless you type it in yourself.
- **INVITE FRIENDS needs 0.4.0 on both sides.** An invitation to a private match now reaches friends who are in the game on the same server, with this version or a newer one. If you invite a player on 0.3.5, INVITE FRIENDS shows "Not sent" beside their name. An invitation from a player on 0.3.5 doesn't reach you, and neither of you is told. Everything else works together: you meet players on 0.3.5 in the same matches.
- **The nearest server, by itself.** A new player gets the nearest official server that answers. All servers are on the Account page, and changing one counts at once, or from the next start if you're online already.
- **Servers with gamertags of their own** still take a name and a PIN. A PIN is only ever sent to the server it's for.
- **Going back works.** Put 0.3.5 back and its account and settings are where they were. Also set `update = off` in `mod-settings/starfoxmp.ini`, or you're offered 0.4.0 again (with `update = install` it installs itself).
- **It says why you have no seat.** Account shows when Infinity or the server can't be reached, and what to do when your sign-in on this computer can't be read.
- **A bug report without addresses.** The zip only has logs of this version, without IP addresses and without the addresses of community servers. Gamertags of players you met can be in it.
- **Any folder will do.** The mod works in a folder with letters such as é or ü in its name.
- The mod's folder has a new file, `infinity.dll` (Linux: `libinfinity.so`): Infinity's library.

## 0.3.7 - 2026-12-26

- **Server only: built with the Infinity SDK.** The server checks your sign-in and keeps itself in the server list with the Infinity SDK, on the new versions of NobodyPlaysLonelyNow and npln-protocol. A sign-in made for another game no longer gets a seat. Nothing changes in the mod: 0.3.5 plays on it as before, with the same gamertag and friends.
- **For server hosts.** Your settings and your registry stay as they are. The folder of the `[announce]` key has to be writable: two new files go beside the key. `server beholder` is gone: the directory is a program of its own, https://github.com/InfinityMP/beholder. Building the server needs Rust 1.89 or newer.

## 0.3.6 - 2026-12-18

- **Server only: ready for the Identity Provider's new address.** Servers take sign-ins from https://id.infinitymp.dev as well as https://id.anarqz.dev, so Infinity accounts keep working when the Identity Provider moves. Nothing changes in the mod.

## 0.3.5 - 2026-12-17

- **The official server moves to infinitymp.dev.** The mod now uses https://spaceanimalsmp.infinitymp.dev and lists servers from beholder.infinitymp.dev. If your settings still name the server's old address, they're moved to the new one once, at start. You stay signed in, with the same gamertag.
- **One Account page.** The ONLINE tab now opens on Account, the same Infinity Account page as MKWRecompMP. It replaces Get connected, Connection, Servers and Profile. Press **Join with Discord**, finish in your browser (or scan the code on your phone), choose a gamertag, then turn on the switch to accept the rules. That's it: no PIN to write down.
- **The official server is picked for you.** Account connects to the nearest official server by itself. Other servers and an address of your own are under Advanced.
- **Straight into the game.** Choosing ONLINE BATTLE before you're set up opens Account over the game. Once you're ready, the game goes on online by itself.
- **Your gamertag stays.** If you already have a gamertag, you stay signed in. Account shows it with its server and seat.
- **Infinity launcher accounts.** If you signed in with Discord in the Infinity launcher, the mod uses that account with no PIN.
- **Discord avatars.** Your profile and your friends show their Discord avatars.
- **A new license.** SpaceAnimalsMP, the mod and its server, is now under the GNU AGPL, version 3 or later, with NobodyPlaysLonelyNow's additional terms. Account ends with an About section: what the mod is built on, its license and a link to its source code. Earlier releases keep the GPL-3.0-or-later.
- **On updated servers.** A short drop in your connection no longer costs you your place in the lobby, and a game that was running when the server restarted gets its session back. A player the server's Identity Provider no longer lets play loses their seat. The official server can also move to a new address without signing anyone out.

## 0.3.4 - 2026-12-12

These are changes to the server: they reach you when the server you play on is updated. The mod itself is the same as 0.3.3.

- **A safer lobby.** A malformed request can no longer bring the lobby down, and requests from players who haven't signed in are refused.
- **A stricter relay.** A public server's relay only carries game traffic between players.

## 0.3.3 - 2026-12-11

- **A changed privacy policy is asked about again.** When the server's privacy policy changes, the mod asks you to read and accept the new one at the next start. Until you do, friends and invitations are paused. If the server requires it before you play, accept it and the game connects without a restart.
- **A search keeps its place.** On updated servers, a search waiting for a seat in a match no longer moves to a match that opened in the meantime.
- **For server hosts.** The built-in privacy policy no longer names the mod. A server that uses it now serves a new version, so its players are asked to accept it once more.

## 0.3.2 - 2026-12-11

These are changes to the server: they reach you when the server you play on is updated. The mod itself is the same as 0.3.1.

- **Public matches fill up.** A search now joins a match that has a free seat, even one already being played, and a new match opens only when every other one is full. Before, a match took nobody after it started, so players ended up spread over several half-empty ones.
- **Matches start on busy servers.** Once 16 players had signed in to a server since it started, a match made only of later players had no host and never began.
- **The player who made the party leads it.** Before, a friend who had signed in to the server earlier could take the lead on joining.

## 0.3.1 - 2026-12-11

- **A new name.** StarFoxMP is now SpaceAnimalsMP, the online mod for SpaceAnimalsRecomp. Your gamertag, friends and settings stay as they are, and the mod still updates by itself. Its files are still called `starfoxmp`.
- **Friends on 0.3.0.** You still see and invite friends who haven't updated yet.
- **For server hosts.** One option, `--identity`, lets a server use the players' Infinity accounts.

## 0.3.0 - 2026-12-10

- **An official server.** The server list is filled in: open ONLINE and the mod finds SpaceAnimalsMP's servers by itself. You can still type the address of a friend's server.
- **One gamertag for every Infinity game.** On the official server, your gamertag, PIN and friends are kept by Infinity, the account service shared with MKWMP. If you already have a gamertag there, sign in with it and its PIN. Other servers can still keep their own accounts. The provider in the ONLINE tab is now called Infinity.
- **See what your friends play.** The friends list names the game each friend is in, this one or another Infinity game. Friends in another game aren't offered an invitation to this one.
- **ONLINE BATTLE takes you through the setup.** Without a gamertag, it opens the setup first and goes on by itself when you finish. An account made there works right away, without restarting the game.
- **Searching with friends.** A party now searches together and stays together. New and experienced players meet in the same search, each team gets at least one player, and a search can last up to an hour.
- **Invitations.** They now work from the main menu, after a match and after a search that failed.
- **Works on a fresh install.** The mod now gets the server's certificate from the server itself. Before, a copy without that file stayed offline.
- **Clearer updates.** If an update can't be installed, the mod says why at once and how to install it by hand.
- **Linux.** The mod now runs on older systems too, including Steam's own runtime.

**Known limit:** matches between players on two different home networks haven't been tested yet. If one doesn't connect, please send a report from ONLINE > Report a bug.

**Runtime:** use [the latest SpaceAnimalsRecomp](https://github.com/InfinityMP/SpaceAnimalsRecomp/releases/latest). If you have an older version, install this one by hand once: older launchers won't offer it.

## 0.2.0 - 2026-12-08

- **ONLINE tab.** The mod's tab is now called ONLINE. It walks you through getting connected in four steps: choose a provider, choose a server, register or sign in with a gamertag, and accept the server's privacy policy. Connection, Servers and Profile appear once you're set up.
- **Servers.** A server browser shows each server's ping, players, region and version. You can also type an address and check it before using it, and the directory address moves under Advanced.
- **Connection.** Shows which server you're on, its version and whether your mod is compatible, the ping, your privacy policy status, and buttons to switch server or disconnect.
- **Profile.** Your gamertag card. Your PIN stays hidden until you ask to see it. From here you can check your sign-in, use another gamertag, sign out, or delete your profile.
- **Friends drawer.** Open it with **Y** (F on a keyboard) while the overlay is open. It lists friends in the game first, then online, then offline, with invites, pending requests and Add friend.
- **Friend notices.** You get a notice when a friend comes online, sends you a request or accepts yours, and after each friends action you take.
- **Hold to accept.** Invitations and friend requests show a ring: hold A to accept, press B to dismiss. This needs [SpaceAnimalsRecomp 1.2.1 or newer](https://github.com/anarqz/SpaceAnimalsRecomp/releases/latest); older versions show a text bar instead.
- **Discord welcome.** It appears once, the first time you open the ONLINE tab, never at game start.
- **25 languages.** The menus follow the runtime's menu language.

**Runtime:** use [SpaceAnimalsRecomp 1.2.1 or newer](https://github.com/anarqz/SpaceAnimalsRecomp/releases/latest). Coming from the official 1.2.0, install it once by hand: a 1.2.0 launcher only checks the official repository for updates.

## 0.1.1 - 2026-12-08

- **Hitch report.** When a frame runs slow in online mode, the mod's log now says where the time went.

## 0.1.0 - 2026-12-08

- **First release.** The mod connects the game's online mode to community SpaceAnimalsMP servers.
- **The mod's page.** In the runtime's menu: Online, Debug mode, Report a bug, Updates and Community.
- **Servers.** A server browser, filled from a server directory you choose.
- **Friends.** Game invitations between friends.
- **Updates.** The mod finds its new versions and installs them with its own updater.
