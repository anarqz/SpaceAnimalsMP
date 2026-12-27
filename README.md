# SpaceAnimalsMP

**SpaceAnimalsMP is the online mod for [SpaceAnimalsRecomp](https://github.com/SerenityG4K/SpaceAnimalsRecomp).** It takes
the game's online modes to community SpaceAnimalsMP servers. This repository holds both halves, the mod and the server:
what is this game's own of each, on the shared engine of
[NobodyPlaysLonelyNow](https://github.com/InfinityMP/NobodyPlaysLonelyNow) (NPLN), which is the git submodule
[`npln/`](npln), with [Infinity's SDK](https://github.com/InfinityMP/infinity-sdk) for accounts and friends
([`infinity-sdk/`](infinity-sdk)). The project was called StarFoxMP until December 2026; its mod id, file names and settings still say
`starfoxmp`.

> [!WARNING]
> **Early development.** Two games can meet in an online match on a local development server
> (`tools/dev/loopback.ps1`). The mod's ONLINE tab in SpaceAnimalsRecomp's menu opens on **Account**: who plays, and the
> nearest official server, taken for you. Started from the Infinity Launcher you are signed in already; without it, sign
> in once with Discord there. Then friends, debug mode, bug report, updates and the community invitation. Releases are on the
> [Releases](https://github.com/anarqz/SpaceAnimalsMP/releases) page.

> [!IMPORTANT]
> **Use [the latest SpaceAnimalsRecomp from our fork](https://github.com/InfinityMP/SpaceAnimalsRecomp/releases/latest).**
> That build carries the plugin and menu features SpaceAnimalsMP needs (hold to accept, the friends shortcut, two-column
> pages) until they are part of the official SpaceAnimalsRecomp. Coming from the official one, or from an older
> version of our fork, install it once by hand: those launchers won't offer it.

> [!NOTE]
> SpaceAnimalsMP is an independent community project, **not affiliated with or endorsed by the game's publisher**, and it
> never connects to the official servers: the mod refuses every name of the console maker's and the studio's
> servers. It needs SpaceAnimalsRecomp, set up and working. Our mods contain no game files; don't ask for or share ROMs
> or keys.

## How it works

The game runs the online client several games share (the NPLN services over gRPC and TLS), with ICE (libjuice) for its
peer-to-peer traffic. The mod, loaded by SpaceAnimalsRecomp through its plugin API, sends the game's NPLN names to a
SpaceAnimalsMP server, hands the game that server's certificate as the one it trusts, and answers the account checks.
The server ([`rust/`](rust), on NPLN's seat server and [npln-protocol](https://github.com/anarqz/npln-protocol)) is one program: seats over HTTP, the game's lobby (NPLN), and a
TURN relay for players the peer-to-peer traffic cannot connect directly.

Players sign in with their Infinity account: one gamertag and one friends list for every game on Infinity. The mod does
that with [Infinity's SDK](https://github.com/InfinityMP/infinity-sdk) and gives the game server a short-lived signed
pass, never a password. A community server can use Infinity's accounts too, or keep gamertags and PINs of its own; such a
PIN is only ever sent to that server. The mod's server list comes from
**[Beholder](https://github.com/InfinityMP/beholder)**, the directory at `beholder.infinitymp.dev`. The mod has no game server's address
built in: which servers there are, and which of them are official, is that list's to say. The one that a player is on is
remembered in the mod's settings (`seat`), and only the player changes it: while it is gone from the list and doesn't answer,
an official server stands in until the game ends. The one exception is an address that the official server itself had before:
it is replaced by the new one.

## Modes

| `mode` | What the mod does |
| --- | --- |
| `off` | nothing |
| `trace` (today's default) | the debug hook: every network call of the game is logged to `mods/starfoxmp/starfoxmp.log` and passed on unchanged. `net=1` also turns the mod's network on (the host's sockets) |
| `online` | the game's online services go to the server in `server` (host or `host:port`, default `127.0.0.1:8905`), trusting `ca` (default `mods/starfoxmp/lobby-ca.pem`), as player `name` |

Settings live in SpaceAnimalsRecomp's `mod-settings/starfoxmp.ini`. For development, `SFMP_MODE`, `SFMP_NET`,
`SFMP_VERBOSE`, `SFMP_SERVER`, `SFMP_NAME`, `SFMP_TICKET` and `SFMP_CA` override them.

## Get the sources

```sh
git clone --recurse-submodules https://github.com/anarqz/SpaceAnimalsMP.git
git submodule update --init          # in a checkout made without --recurse-submodules, and after a pull that moves one
```

Both builds below read `npln/`, and the mod's reads `infinity-sdk/`: without them they stop.

## Build the mod

Needs [Zig](https://ziglang.org) 0.15, Python 3 and [Rust](https://rustup.rs) 1.89 or newer, which builds Infinity's
library. For the Linux one also `rustup target add x86_64-unknown-linux-gnu` and `cargo install cargo-zigbuild`.

```sh
python native/build_plugin.py --test                       # the plugin's tests; then made-up players meet on this
                                                           # repository's server, with a whole Infinity on this computer
python npln/mod-core/modcore.py --test                     # the mod core's own tests (the seat server's client)
python native/build_plugin.py --target all --package       # -> native/build/starfoxmp-mod-<version>.zip
python native/build_plugin.py --install "<SpaceAnimalsRecomp folder>"
```

## Build and run the server

Needs [Rust](https://rustup.rs) 1.89 or newer. The binary is `rust/target/release/server` (`server.exe` on Windows).

```sh
cargo build --release --manifest-path rust/Cargo.toml -p starfoxmp-server
cargo test --release --manifest-path rust/Cargo.toml          # the game's rules on the engine
cargo test --release --manifest-path npln/rust/Cargo.toml     # the seat server's own tests
rust/target/release/server host --public-ip <IPv4 players reach you at> --name "My server" --data <data folder>
```

`server host` runs everything in one process and creates its keys, certificate, config and registry in the data
folder on the first start (`server host --help`; `STARFOXMP_PUBLIC_IP`, `STARFOXMP_NAME`, `STARFOXMP_CAPACITY`,
`STARFOXMP_SEAT_BIND`, `STARFOXMP_TURN_PORT` and `STARFOXMP_DATA` set the same things). It listens on TCP 7000 (the
seat API players add in the mod's server browser), TCP 8905 and 8906 (the game), and UDP 3478 (TURN), 8907 and
10025. On a Linux host, `docker compose up -d --build` does the same from [`compose.yaml`](compose.yaml) and
[`.env.example`](.env.example). A server is listed nowhere unless its `[announce] beholder_url` names a directory;
the public one is `https://beholder.infinitymp.dev`.

A server keeps its own gamertags, PINs and friends, unless `[identity] url` names an Identity Provider: players then
use their account there, and the server keeps only its own bans. Infinity's, `https://id.infinitymp.dev`, is open to
community servers. `[announce] endpoint` is then required: the server's public address, exactly as players reach it.
`server host --identity https://id.infinitymp.dev` sets both up and remembers them (Docker: `STARFOXMP_IDENTITY` in
`.env`); behind a domain, add `--endpoint https://<domain>` (`STARFOXMP_ENDPOINT`). `server host` writes `server.toml`
again on every start: for anything else, use a config of your own, from [`config/server.toml`](config/server.toml),
with `server seat <config>` and `server lobby <config>`. [The Identity Provider](https://github.com/InfinityMP/identity/blob/main/docs/identity-provider.md) says how it works.

For development, `tools/dev/loopback.ps1` builds the server and the mod and starts a server on 127.0.0.1 (seat
7000, lobby 8905, TURN 3478; data in `scratch/dev-server`) with two game instances on it.

## Repository layout

| Path | What's there |
| --- | --- |
| [`npln/`](npln) | the shared engine (a git submodule): the protocol's contracts, the server crates, the mod core |
| [`infinity-sdk/`](infinity-sdk) | Infinity's SDK (a git submodule): the player's account, friends, invitations and server list, the updater, the bug report |
| [`native/`](native) | the mod: `src/` (plugin, debug hook, online redirect, the game's hooks, the UI), `tests/`, `build_plugin.py`, `hooks.txt`; it links `npln/mod-core` as SpaceAnimalsMP |
| [`rust/`](rust) | the server, a Cargo workspace on `npln/rust` and [npln-protocol](https://github.com/anarqz/npln-protocol): `rules` (SpaceAnimalsMP's identity and the game's rules: its tenant, 28-character user ids, the party lobby beside the matchmaking lobby, 8 players, public matches that fill up before another opens) and `server` (the program: `host`, `seat`, `lobby`, `admin`) |
| [`config/`](config) | an example server config |
| [`deploy/docker`](deploy/docker), `compose.yaml`, `.env.example` | the server in a container |
| [`infinity.json`](infinity.json), `infinity-texts.json` | the game in the Infinity Launcher's library; the Release workflow puts both into each release |
| [`tools/dev`](tools/dev) | the development loop: a local server and two game instances on it |
| [`tools/host`](tools/host) | run the seat server from a checkout (macOS, Linux) |
| [`tools/release`](tools/release) | `release.py`: the release's package and its `SHA256SUMS`, as [the Release workflow](.github/workflows/release.yml) builds them for a tag; notes come from [`CHANGELOG.md`](CHANGELOG.md) |

## Credits and license

- Built on **SpaceAnimalsRecomp** by SerenityG4K (GPL-3.0), through its plugin API.
- The server engine and the mod core are **[NobodyPlaysLonelyNow](https://github.com/InfinityMP/NobodyPlaysLonelyNow)**'s
  (AGPL-3.0-or-later with [additional terms](npln/ADDITIONAL-TERMS.md)), adapted from MKWMP. [`NOTICE.md`](NOTICE.md)
  says what was taken from where.

Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow

SpaceAnimalsMP is free software under the **GNU Affero General Public License, version 3 or later**, with
NobodyPlaysLonelyNow's additional terms ([`npln/ADDITIONAL-TERMS.md`](npln/ADDITIONAL-TERMS.md)). Releases up to 0.3.4
were GPL-3.0-or-later and keep that license.
