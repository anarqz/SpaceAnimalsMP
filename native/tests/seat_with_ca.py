# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
# Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
# (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
"""The mod core's fake seat server (npln/mod-core/tests/fake_seat.py) with the lobbyCa a real server's status has, and with
POST /test/v1/hold {on, what?}: while it is on, nobody who gives a seat back is answered (for 8 s at most), or, with what
"friends", nobody who reads their friends, or, with "join", nobody who asks for a seat. It says how many wait. POST
/test/v1/lose {}: every seat's session is gone.

usage: python -I seat_with_ca.py <fake_seat.py> <port file>
"""
import base64
import importlib.util
import sys
import time

DER = bytes([0x30, 0x82, 0x01, 0x0B, 0xCA, 0xFE, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06])   # test_plugin.c kServerDer
PEM = "-----BEGIN CERTIFICATE-----\n" + base64.b64encode(DER).decode() + "\n-----END CERTIFICATE-----\n"

spec = importlib.util.spec_from_file_location("fake_seat", sys.argv[1])
fake = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fake)
send = fake.Handler.send


def send_with_ca(self, status, body=None, headers=None):
    if isinstance(body, dict) and "lobbyEndpoint" in body:
        body = dict(body, lobbyCa=PEM)
    send(self, status, body, headers)


fake.Handler.send = send_with_ca
get, post, delete = fake.Handler.do_GET, fake.Handler.do_POST, fake.Handler.do_DELETE
HELD = {"leave": ("DELETE", "/seat/v1/sessions/"), "friends": ("GET", "/seat/v1/friends"), "join": ("POST", "/seat/v1/sessions")}
hold = {"on": False, "what": HELD["leave"], "waiting": 0}


def post_or_hold(self):
    if self.path == "/test/v1/lose":
        with fake.LOCK:
            fake.SESSIONS.clear()
        return send(self, 200, {})
    if self.path != "/test/v1/hold":
        return later(post)(self)
    b = self.body()
    hold.update(on=b["on"], what=HELD[b.get("what", "leave")])
    send(self, 200, {"waiting": hold["waiting"]})


def later(answer):
    def held(self):
        if hold["on"] and self.command == hold["what"][0] and self.path.startswith(hold["what"][1]):
            hold["waiting"] += 1
            until = time.monotonic() + 8
            while hold["on"] and time.monotonic() < until:
                time.sleep(0.05)
            hold["waiting"] -= 1
        answer(self)
    return held


fake.Handler.do_GET, fake.Handler.do_POST, fake.Handler.do_DELETE = later(get), post_or_hold, later(delete)
sys.argv[1:] = sys.argv[2:]
fake.main()
