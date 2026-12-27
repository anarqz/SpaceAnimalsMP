# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
# Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
# (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
"""Players with Infinity accounts on this mod's own server, all on this computer: a whole Infinity (infinity-sdk's
infinity-dev, ports 7461 to 7464), the server's seats and lobby on 127.0.0.1, and tests/test_plugin.c as each player with
Infinity's real library. The players are made up, and everything is in one temporary folder.

Run by build_plugin.py --test, which builds the parts.
"""
import http.server
import json
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import uuid
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools" / "dev"), str(ROOT / "infinity-sdk" / "parts")]
import fake_release  # noqa: E402
import signing  # noqa: E402

GAME = "starfoxmp"
SEAT = "http://sfmp.localhost:27470"   # a name, as Infinity lists no server at an address like 127.0.0.1
WAS = "http://was.localhost:27472"   # an address that the official server had before (native/src/own.c, SFMP_TESTING)
# Every name in these tests, also those where nobody answers: a name that isn't known fails in another way than that.
NAMES = tuple(f"{n}.localhost" for n in ("sfmp", "public", "was", "near", "gone", "left", "elsewhere"))


def answers(url, process, seconds=30):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if process.poll() is not None:
            raise RuntimeError(f"it ended with {process.returncode} before {url} answered")
        try:
            with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(url, timeout=2):
                return
        except urllib.error.HTTPError:
            return   # an answer too
        except OSError:
            time.sleep(0.2)
    raise RuntimeError(f"{url} never answered")


class Lists(http.server.BaseHTTPRequestHandler):
    """The network's Beholder, with servers in its list."""

    def log_message(self, *_):
        pass

    def do_GET(self):
        self.answer(None)

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("content-length") or 0))
        if self.path == "/test/listed":   # the server is in the list from now on, as a community server
            self.server.items = [("Down", False, "http://gone.localhost:9"), ("test", False, SEAT)]
        if self.path == "/test/official":   # there is a list from now on, and the server is an official one of it
            self.server.items = [("test", True, SEAT), ("Near", False, self.server.near)]
        if self.path == "/test/two":
            if self.server.old:   # and the official server's old address is given up
                self.server.old.up = False
            self.server.items = [("Down, and official", True, "http://gone.localhost:9"), ("Alive", True, SEAT)]
        if self.path == "/test/one":
            self.server.items = [("Alive", True, SEAT)]
        if self.path == "/test/back":   # the server that was restarting is there again, and in the list
            self.server.returning.up = True
            self.server.items = [("Alive", True, SEAT), ("Back", False, self.server.returning.url)]
        self.answer(body)

    do_PUT = do_POST
    do_DELETE = do_GET

    def answer(self, body):
        if self.path.split("?")[0].endswith("/listings") and self.server.items is None:
            status, said = 503, b"{}"
        elif self.path.split("?")[0].endswith("/listings"):
            status, said = 200, json.dumps({"kind": "server", "items": [
                {"id": f"S{n}", "name": name, "region": "test", "version": "1", "players": n, "capacity": 50, "endpoint": endpoint,
                 "official": official, "meta": {}} for n, (name, official, endpoint) in enumerate(self.server.items)]}).encode()
        elif self.path == "/test/pings":
            status, said = 200, json.dumps({"pings": Near.pings}).encode()
        elif self.path.startswith("/test/"):
            status, said = 200, b"{}"
        else:
            headers = {k: v for k, v in self.headers.items() if k.lower() not in ("host", "content-length", "connection")}
            ask = urllib.request.Request("http://127.0.0.1:7462" + self.path, body, headers, method=self.command)
            try:
                with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(ask, timeout=40) as r:
                    status, said = r.status, r.read()
            except urllib.error.HTTPError as e:
                status, said = e.code, e.read()
            except OSError:   # the network is gone
                status, said = 502, b"{}"
        self.send_response(status)
        self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(said)))
        self.end_headers()
        self.wfile.write(said)


class Near(http.server.BaseHTTPRequestHandler):
    """A community server, which counts who asks it for a ping."""
    pings = 0

    def log_message(self, *_):
        pass

    def do_GET(self):
        Near.pings += 1
        self.send_response(200)
        self.send_header("content-length", "2")
        self.end_headers()
        self.wfile.write(b"{}")


class Restarting(http.server.BaseHTTPRequestHandler):
    """Another server under a name of its own (server.to), which gives no answer unless it is up (server.up)."""
    protocol_version = "HTTP/1.0"

    def log_message(self, *_):
        pass

    def do_GET(self):
        body = self.rfile.read(int(self.headers.get("content-length") or 0)) or None
        self.close_connection = True
        if not self.server.up:
            return
        headers = {k: v for k, v in self.headers.items() if k.lower() not in ("host", "content-length", "connection")}
        q = urllib.request.Request(self.server.to + self.path, body, headers, method=self.command)
        try:
            with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(q, timeout=40) as r:
                status, said, kind = r.status, r.read(), r.headers.get("content-type")
        except urllib.error.HTTPError as e:
            status, said, kind = e.code, e.read(), e.headers.get("content-type")
        self.send_response(status)
        self.send_header("content-type", kind or "application/json")
        self.send_header("content-length", str(len(said)))
        self.end_headers()
        self.wfile.write(said)

    do_POST = do_PUT = do_DELETE = do_GET


def ask(url, body=None, bearer=None, method=None):
    """The status and the JSON of an answer."""
    headers = {"content-type": "application/json", **({"authorization": f"Bearer {bearer}"} if bearer else {})}
    q = urllib.request.Request(url, None if body is None else json.dumps(body).encode(), headers, method=method)
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(q, timeout=20) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"{}")


def passes():
    """What the server takes, as players of 0.3.5 and of other games send it."""
    who = {"name": "Dan", "pin": "246810"}
    status, me = ask("http://127.0.0.1:7461/identity/v1/presence", who)
    assert status == 200, (status, me)

    def seat(body):
        status, v = ask(SEAT + "/seat/v1/sessions", body)
        if status // 100 == 2:
            assert ask(f"{SEAT}/seat/v1/sessions/{v['sessionId']}", None, v["sessionKey"], "DELETE")[0] == 204
        return status, v.get("error", {}).get("code")

    def token(**game):
        status, v = ask("http://127.0.0.1:7461/identity/v1/tokens", {"aud": SEAT, **game}, me["token"])
        assert status == 200, (status, v)
        return {"identityToken": v["token"]}

    assert seat(who) == (201, None), "a name and a key"
    assert seat(token()) == (201, None), "an old token names no game"
    assert seat(token(game=GAME)) == (201, None)
    assert seat(token(game="spaceanimalsmp")) == (201, None), "0.3.5's name of this game"
    assert seat(token(game="another-game")) == (401, "TOKEN_INVALID"), "a pass for another game"
    print("passes: this game's and 0.3.5's are taken, another game's is not")


def release(folder, version):
    """A release of the mod's: a package with one file more, and its list."""
    out = folder / "releases" / f"v{version}"
    out.mkdir(parents=True)
    package = out / f"starfoxmp-mod-{version}.zip"
    with zipfile.ZipFile(package, "w") as z:
        z.writestr("starfoxmp/mod.json", json.dumps({"id": GAME, "version": version}))
        z.writestr("starfoxmp/the-new-file.txt", "new\n")
    signing.write_sums(GAME, version, None, [package])
    return folder / "releases"


def is_here(name):
    try:
        return socket.gethostbyname(name) == "127.0.0.1"
    except OSError:
        return False


def run(player_exe, library, server_exe, dev_exe, updater):
    """Raises when something isn't as it should be."""
    unknown = [name for name in NAMES if not is_here(name)]
    if unknown:
        raise RuntimeError("this system doesn't know these names as 127.0.0.1: add them to its hosts file: " + ", ".join(unknown))
    for port in (7461, 7462, 7464, 27470, 27472):
        with socket.socket() as s:
            if not s.connect_ex(("127.0.0.1", port)):
                raise RuntimeError(f"something else listens on 127.0.0.1:{port} (infinity-dev's ports are fixed)")
    started = []
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        tmp = pathlib.Path(tmp)
        env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", TEMP=str(tmp), TMP=str(tmp), TMPDIR=str(tmp))
        for name in [n for n in env if n.startswith(("SFMP_", "INFINITY_"))]:
            del env[name]
        env.update(INFINITY_NO_BROWSER="1", NPLN_NO_BROWSER="1")
        logs = tmp / "logs"
        logs.mkdir()

        def start(name, cmd, cwd=tmp, **more):
            log = open(logs / f"{name}.log", "wb")
            p = subprocess.Popen([str(c) for c in cmd], cwd=cwd, stdout=log, stderr=subprocess.STDOUT, **{"env": env, **more})
            started.append(p)
            return p

        def listing(*items):
            s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Lists)
            s.items, s.old, s.returning = items, None, None
            threading.Thread(target=s.serve_forever, daemon=True).start()
            return s

        def another(host, port, to, up):
            s = http.server.ThreadingHTTPServer(("127.0.0.1", port), Restarting)
            s.url, s.to, s.up = f"http://{host}:{s.server_port}", to, up
            threading.Thread(target=s.serve_forever, daemon=True).start()
            return s

        lists = listing(("Down, and official", True, "http://gone.localhost:9"), ("Alive", True, SEAT))
        unlisted = listing(("Down", False, "http://gone.localhost:9"))
        broken = listing()
        broken.items = None
        Near.pings = 0
        near = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Near)
        threading.Thread(target=near.serve_forever, daemon=True).start()
        broken.near = f"http://near.localhost:{near.server_port}"
        one = listing(("Alive", True, SEAT), ("Down", False, "http://gone.localhost:9"))
        alone = listing(("Alive", True, SEAT))
        alone.returning = another("public.localhost", 0, None, False)
        renamed = listing(("Alive", True, SEAT))
        renamed.old = another("was.localhost", int(WAS.rsplit(":", 1)[1]), SEAT, True)
        releases = fake_release.serve(release(tmp, "99.0.0"))
        try:
            network = start("network", [dev_exe, "servers", GAME], stdin=subprocess.PIPE)
            answers("http://127.0.0.1:7461/", network)

            def tell(line):
                network.stdin.write(line.encode() + b"\n")
                network.stdin.flush()

            tell("friends Ann Bob")
            tell("ban Cid")
            data = tmp / "server"
            subprocess.run([str(server_exe), "host", "--public-ip", "127.0.0.1", "--name", "test", "--seat-bind", "127.0.0.1:27470",
                            "--identity", "http://127.0.0.1:7461", "--endpoint", SEAT, "--data", str(data), "--init-only"],
                           check=True, env=env, cwd=tmp, stdout=subprocess.DEVNULL)
            toml = (data / "server.toml").read_text(encoding="utf-8").replace('"0.0.0.0', '"127.0.0.1')
            for port in ("8905", "8907", "3478"):   # a server of the player's own may have those
                toml = toml.replace(port, "2" + port)
            toml = toml.replace("[lobby]\n", "[lobby]\nnpln_port = 28905\ngamesync_port = 28906\nnat_port = 20025\n")
            assert "beholder_url" not in toml, "it would announce itself"
            assert toml.count("[identity]\n") == 1
            toml = toml.replace("[identity]\n", '[identity]\nalso_accept = ["http://127.0.0.1:27470", "%s"]\n' % WAS)   # addresses it had before
            (data / "test.toml").write_text(toml, encoding="utf-8")
            seat = start("seat", [server_exe, "seat", "test.toml"], cwd=data)
            lobby = start("lobby", [server_exe, "lobby", "test.toml"], cwd=data)
            answers(SEAT + "/seat/v1/status", seat)
            passes()

            # a server with accounts of its own
            here = pathlib.Path(__file__).resolve().parent
            port = tmp / "port-own"
            own = start("own", [sys.executable, "-I", here / "seat_with_ca.py", here.parents[1] / "npln" / "mod-core" / "tests" / "fake_seat.py", port])
            while not (port.exists() and port.read_text().strip()):
                if own.poll() is not None:
                    raise RuntimeError("the fake server ended")
                time.sleep(0.1)
            own_at = "http://127.0.0.1:" + port.read_text().strip()
            answers(own_at + "/seat/v1/status", own)
            alone.returning.to = own_at

            def play(player, role):
                folder = tmp / f"player-{role}"
                folder.mkdir()
                shutil.copy2(library, folder / library.name)
                me = [player_exe, "online", folder, role, own_at if role == "wrong" else SEAT]
                if role not in ("fresh", "guest", "stale", "unreachable", "unreadable", "later", "old", "moved", "typed", "given", "home", "back", "called", "renamed"):
                    return start(role, [dev_exe, "play", player, *me])
                accounts = tmp / "infinity-dev" / player.lower()
                if role == "unreadable":
                    accounts = tmp / "unreadable"
                    accounts.mkdir()
                    (accounts / "accounts.dat").write_bytes(b"not an account file")
                more = {"INFINITY_PLAY": "http://elsewhere.localhost:9"} if role == "stale" else {"INFINITY_LAUNCHER": "1"} if role == "given" else {}
                more |= {"back": {"SFMP_TEST_RESTARTING": alone.returning.url}, "renamed": {"SFMP_TEST_RESTARTING": WAS}, "called": {"INFINITY_PLAY": WAS}}.get(role, {})
                beholder = {"guest": unlisted, "later": broken, "back": alone, "called": one, "renamed": renamed}.get(role, lists)
                return start(role, me, env=dict(env, INFINITY_IDENTITY="http://127.0.0.1:7461", INFINITY_RECORDS="http://127.0.0.1:7464",
                             INFINITY_BEHOLDER=f"http://127.0.0.1:{beholder.server_port}",
                             INFINITY_ACCOUNTS_DIR=str(accounts), **more))

            def in_a_folder():
                game = tmp / "José ü"
                mod = game / "mods" / GAME
                (mod / "plugin").mkdir(parents=True)
                (mod / "mod.json").write_text(json.dumps({"id": GAME, "version": "0.0.1"}))
                (game / "recomp_run.log").write_text("a line of the game's\n")
                me = mod / "plugin" / player_exe.name
                shutil.copy2(player_exe, me)
                shutil.copy2(library, mod / library.name)
                shutil.copy2(updater, mod / updater.name)
                if updater.suffix != ".exe":
                    (mod / f"{updater.name}.sh").write_bytes((ROOT / "infinity-sdk" / "parts" / "updater" / "updater.sh").read_bytes().replace(b"\r\n", b"\n"))
                return start("folder", [me, "folder", mod, "99.0.0"], env=dict(env, INFINITY_IDENTITY="http://127.0.0.1:9", INFINITY_RECORDS="http://127.0.0.1:9",
                             INFINITY_BEHOLDER="http://127.0.0.1:9", INFINITY_ACCOUNTS_DIR=str(game / "accounts"), SFMP_DATA_DIR=str(game / "data"),
                             SFMP_REPORT_DIR=str(game / "reports"), SFMP_UPDATE_API=f"http://127.0.0.1:{releases.server_address[1]}")), game

            wrong = []
            for together in ([("Ann", "host"), ("Bob", "guest")], [("Cid", "banned"), ("new", "nobody"), ("Dan", "fresh"), ("Ann", "stale")],
                             [("Ann", "later"), ("Bob", "old"), ("Dan", "moved")],
                             [("Dan", "leaves"), ("new", "wrong"), ("", "unreadable"), ("Ann", "typed"), ("Bob", "given"), ("Cid", "home")],
                             [("Ann", "back"), ("Bob", "called")], [("Ann", "renamed")],
                             [("Bob", "refused")], [("Ann", "unreachable")]):
                if ("Ann", "unreachable") in together:
                    network.kill()
                    network.wait()
                if ("Bob", "refused") in together:   # this server's own ban
                    key = (data / "keys" / "lobby-tokens.txt").read_text(encoding="utf-8").split()[0]
                    assert ask(SEAT + "/seat/v1/lobby/bans", {"bans": [{"name": "Bob", "reason": "test"}]}, key)[0] // 100 == 2
                playing = [(role, play(player, role)) for player, role in together]
                for role, p in playing:
                    try:
                        if p.wait(timeout=180):
                            wrong.append(role)
                    except subprocess.TimeoutExpired:
                        wrong.append(role)
            p, game = in_a_folder()
            try:
                if p.wait(timeout=180):
                    wrong.append("folder")
            except subprocess.TimeoutExpired:
                wrong.append("folder")
            mod = game / "mods" / GAME
            if not ((mod / "the-new-file.txt").exists() and json.loads((mod / "mod.json").read_text())["version"] == "99.0.0" and
                    list((game / "data").iterdir()) and list((game / "reports").glob("*.zip"))):
                wrong.append("folder's files")
            for name, p in (("seat", seat), ("lobby", lobby)):
                if p.poll() is not None:
                    wrong.append(name)
            said = {f.stem: f.read_text(encoding="utf-8", errors="replace") for f in logs.glob("*.log")}
            for role in ("host", "guest", "banned", "nobody", "fresh", "leaves", "wrong", "refused", "stale", "later", "old", "moved", "typed", "given", "home", "back", "called", "renamed", "unreachable", "unreadable", "folder"):
                print("".join(line + "\n" for line in said[role].splitlines() if line.startswith(role + ": ")), end="")
            ids = [re.search(r"id ([0-9a-f]{16})", said[r]) for r in ("host", "guest")]
            # the first 8 bytes without the top bit, as online.c has had them since 0.1.0
            known = [uuid.uuid5(uuid.NAMESPACE_URL, f"starfoxmp-user/{n}").int >> 64 & (1 << 63) - 1 for n in ("ann", "bob")]
            if not all(ids) or [int(i[1], 16) for i in ids] != known:
                wrong.append("the players' ids")
            if wrong:
                raise RuntimeError("wrong: " + ", ".join(wrong))
        except Exception:
            for f in [*sorted(logs.glob("*.log")), *sorted(tmp.glob("player-*/starfoxmp.log")), *sorted(tmp.glob("Jos*/**/*.log"))]:
                print(f"---- {f.parent.name}/{f.name}\n{f.read_text(encoding='utf-8', errors='replace')[-6000:]}")
            raise
        finally:
            for s in (lists, unlisted, broken, one, alone, renamed, near, alone.returning, renamed.old, releases):
                s.shutdown()
                s.server_close()
            for p in reversed(started):
                if p.poll() is None:
                    p.kill()
                p.wait()
    print("starfoxmp online tests: ok")
