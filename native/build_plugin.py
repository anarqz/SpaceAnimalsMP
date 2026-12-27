#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 anarqz and contributors. Part of SpaceAnimalsMP: https://github.com/anarqz/SpaceAnimalsMP
# Free software under the GNU AGPL v3 or later (LICENSE) with NobodyPlaysLonelyNow's additional terms
# (npln/ADDITIONAL-TERMS.md). Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow
"""Build the SpaceAnimalsMP mod for SpaceAnimalsRecomp with zig cc.

    python native/build_plugin.py [--target windows|linux|all] [--package] [--install GAMEDIR] [--debug]
    python native/build_plugin.py --test

Writes native/build/mods/starfoxmp/ (mod.json, hooks.txt, plugin/starfoxmp.dll|.so, i18n/<lang>.json, assets/, the mod's updater:
starfoxmp-updater.exe, or starfoxmp-updater with starfoxmp-updater.sh on Linux, and Infinity's library) and, with --package,
native/build/starfoxmp-mod-<version>.zip, which extracts into SpaceAnimalsRecomp's mods folder and is the asset the
updater downloads. --install copies the mod folder into <GAMEDIR>/mods/. --test builds and runs the plugin's tests
against a fake runtime (tests/test_plugin.c) and a fake seat server on 127.0.0.1, and tests/online.py, where the same
program plays on this repository's own server with a whole Infinity on this computer.

Two git submodules (`git submodule update --init`): infinity-sdk, the player's account, friends, invitations, server
list, updater and bug report; and npln/mod-core, the client of the seat server. Each has its own tests.

SpaceAnimalsMP's releases are not signed: the mod and its updater are built without a release key, so a release is the
zip and SHA256SUMS, and the updater checks the zip's SHA-256 against that list (tools/release/release.py writes both;
.github/workflows/release.yml runs it for a tag).
Needs Zig 0.15 (--zig PATH, else zig on PATH, else ~/tools/zig-x86_64-windows-0.15.2/zig.exe) and Rust; for the Linux
library also cargo-zigbuild and `rustup target add x86_64-unknown-linux-gnu`.
"""
import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
SRC = HERE / "src"
BUILD = HERE / "build"
CORE_DIR = ROOT / "npln" / "mod-core"
if not (CORE_DIR / "modcore.py").exists():
    sys.exit("npln/mod-core is not here: git submodule update --init")
SDK = ROOT / "infinity-sdk"
if not (SDK / "parts" / "parts.py").exists():
    sys.exit("infinity-sdk is not here: git submodule update --init")
sys.dont_write_bytecode = True
sys.path[:0] = [str(CORE_DIR), str(SDK / "parts")]
import modcore  # noqa: E402
import parts  # noqa: E402

MOD_ID = "starfoxmp"
GAME_ID = "spaceanimalsmp"   # at the Beholder and the Identity Provider
# The App ID of the mod's app on Infinity's site: no secret
APP_ID = "app_starfoxmp_44c87e1b20bd45243dd04f7d"
MOD_NAME = "SpaceAnimalsMP"
MOD_REPO = "anarqz/SpaceAnimalsMP"   # the updater's
ENV = "SFMP"
JOBS = 4   # cargo's
# SpaceAnimalsMP's names in the mod core (npln/mod-core/src/product.h) and in Infinity's parts (infinity_product.h)
SDK_NAMES = parts.defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV)
# No server: which there are, and which are official, is Beholder's list to say (package() looks for addresses)
PRODUCT = modcore.product_defines(id=MOD_ID, game=GAME_ID)
PRODUCT += [*SDK_NAMES, f'-DSFMP_APP_ID="{APP_ID}"']
SOURCES = ["plugin.c", "config.c", "folder.c", "log.c", "clean.c", "prof.c", "hostmap.c", "nettrace.c", "online.c", "netsock.c", "sdkcrypto.c", "fiber.c", "features.c",
           "autopilot.c", "net.c", "own.c", "seat.c", "friends.c", "friendnews.c", "invite.c", "invite_ui.c", "chat.c", "ui.c", "ui_account.c", "ui_online.c", "ui_friends.c", "ui_avatar.c", "ui_welcome.c", "stbi.c", "i18n.c", "core_host.c"]
# Linux: glibc 2.31, the Steam Runtime 3 (sniper) level; the library asks for nothing newer than 2.30
TARGETS = {"windows": ("x86_64-windows-gnu", f"{MOD_ID}.dll"), "linux": ("x86_64-linux-gnu.2.31", f"lib{MOD_ID}.so")}
WARN = ["-Wall", "-Wextra", "-Werror", "-std=c11"]
INCLUDE = ["-I", str(SRC), "-I", str(modcore.SRC), "-I", str(SDK / "include"), "-I", str(SDK / "parts" / "include")]
# No folder of the computer that builds is in what players get (package() looks): a user's folder has their name
HOME = pathlib.Path.home()
NO_FOLDERS = [f"-ffile-prefix-map={HOME}=~", f"-ffile-prefix-map={ROOT}={MOD_ID}"]
A_USERS_FOLDER = re.compile(rb"(?i)[a-z]:[\\/]{1,2}users[\\/]{1,2}[\w.~-]+[\\/]|/(?:home|users)/[\w.-]+/")
# Nor a game server's address: of Infinity's own names only Identity's and Beholder's, and no raw address
INFINITY_NAMES = re.compile(rb"(?i)([a-z0-9-]+(?:\.[a-z0-9-]+)*)\.(?:infinitymp|anarqz)\.dev")
# "d": the last 16 bytes of Identity's name, which the compiler compares by themselves. In a Linux library they may stand right
# behind two constants of Rust's hash tables, "uespemos" and "arenegyl": one word to see
NAMES_TO_HAVE = (b"id", b"beholder", b"d", b"uespemosarenegyld")
# (1.1.1.1:80, a public DNS server: Infinity's library asks the system which way leads out, and sends nothing)
RAW_ADDRESS = re.compile(rb"(?i)https?://(?!127\.|0\.0\.0\.0)\d{1,3}(?:\.\d{1,3}){3}|(?<![\d.])(?!127\.|0\.0\.0\.0|1\.1\.1\.1:80(?!\d))\d{1,3}(?:\.\d{1,3}){3}:\d{2,5}(?!\d)")
# Infinity's library: Rust's target, and the file in the mod's folder. Not in plugin/: the runtime loads what is there
LIBRARY = {"windows": ("x86_64-pc-windows-msvc", "infinity.dll"), "linux": ("x86_64-unknown-linux-gnu.2.31", "libinfinity.so")}

VERSION_AS = None   # tools/dev/fake_release.py: the mod built as another version (with BUILD elsewhere)


def core_sources(target):
    """The seat server's client and Infinity's parts with their platform layers for a target, and what they link."""
    plat, libs = modcore.PLAT[target]
    system = parts.SYSTEM[target]
    theirs = [s for part in ("page", "update", "report") for s in parts.PARTS[part]] + system["sources"] + system["http"]
    sources = [modcore.SRC / s for s in modcore.SOURCES + plat] + [SDK / "parts" / s for s in theirs]
    link = libs + system["link"] + (["-lws2_32"] if target == "windows" else [])
    return [str(s) for s in sources], list(dict.fromkeys(link))


def library_licenses(out):
    """What Infinity's library is made of, with everybody's license texts: into one file beside it."""
    crates = {}
    for triple in ("x86_64-pc-windows-msvc", "x86_64-unknown-linux-gnu"):
        said = subprocess.run(["cargo", "metadata", "--locked", "--format-version", "1", "--filter-platform", triple],
                              check=True, cwd=SDK, stdout=subprocess.PIPE).stdout
        meta = json.loads(said)
        packages = {p["id"]: p for p in meta["packages"]}
        nodes = {n["id"]: n for n in meta["resolve"]["nodes"]}
        todo = [i for i, p in packages.items() if p["name"] == "infinity"]
        while todo:
            i = todo.pop()
            if i in crates:
                continue
            crates[i] = packages[i]
            todo += [d["pkg"] for d in nodes[i]["deps"] if any(k["kind"] is None for k in d["dep_kinds"])]
    lines, texts = [], {}
    for p in sorted(crates.values(), key=lambda p: (p["name"], p["version"])):
        folder = pathlib.Path(p["manifest_path"]).parent
        files = [f for f in sorted(folder.iterdir()) if f.is_file() and re.match(r"(?i)(licen[cs]e|copying|notice|unlicense)", f.name)]
        if not files and p["source"] is None or "git+" in (p["source"] or ""):   # one of a repository's: its license is at the top
            up = next((d for d in folder.parents if (d / "LICENSE").exists()), None)
            files = files or ([up / "LICENSE"] if up else [])
        named = f"{p['name']} {p['version']}"
        lines.append(f"{named}: {p['license'] or 'see its text'}" + (f", {p['repository']}" if p["repository"] else ""))
        for f in files:
            texts.setdefault(f.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").strip(), []).append(named)
    # and what the mod and its updater take of the SDK in C
    theirs = (SDK / "parts" / "src" / "qrcodegen.c").read_text(encoding="utf-8").replace("\r\n", "\n")
    notice = next(c for c in re.findall(r"/\*(.*?)\*/", theirs, re.S) if "Copyright" in c)
    notice = "\n".join(line.strip().removeprefix("*").strip() for line in notice.strip().splitlines())
    for named, text in (("Infinity SDK, parts", (SDK / "parts" / "LICENSE").read_text(encoding="utf-8").replace("\r\n", "\n").strip()),
                        ("QR Code generator library", notice)):
        texts.setdefault(text, []).append(named)
    said = [f"The mod and its updater have parts of the Infinity SDK (MIT, https://github.com/InfinityMP/infinity-sdk) in them, with the "
            "QR Code generator library (MIT, https://www.nayuki.io/page/qr-code-generator-library).", "",
            "Infinity's library (infinity.dll, libinfinity.so) is built from these:", "", *lines]
    for text, of in texts.items():
        said += ["", "=" * 100, ", ".join(dict.fromkeys(of)), "=" * 100, "", text]
    out.write_text("\n".join(said) + "\n", encoding="utf-8", newline="\n")
    print(f"licenses: {len(crates)} crates, {len(texts)} texts", flush=True)


def build_library(zig, target):
    """Infinity's library from the SDK's source, into rust/target with the server's build. Returns the file."""
    triple, name = LIBRARY[target]
    tool = ["cargo", "zigbuild"] if target == "linux" else ["cargo", "build"]
    env = dict(os.environ, CARGO_ZIGBUILD_ZIG_PATH=str(zig))
    # --config adds to the SDK's own flags; RUSTFLAGS would replace them. ROOT last: the last one that fits counts
    flags = json.dumps([f"--remap-path-prefix={HOME}=~", f"--remap-path-prefix={ROOT}={MOD_ID}"])
    cmd = [*tool, "--release", "--locked", "-j", str(JOBS), "-p", "infinity", "--target", triple, "--target-dir", str(ROOT / "rust" / "target"),
           "--config", f"target.{triple.removesuffix('.2.31')}.rustflags={flags}"]
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, cwd=SDK, env=env)   # in its own folder: .cargo/config.toml is there
    return ROOT / "rust" / "target" / triple.removesuffix(".2.31") / "release" / name


def zig_path(arg):
    return modcore.zig_path(arg)


def version():
    return VERSION_AS or (ROOT / "VERSION").read_text().strip()


def build_updater(zig, target):
    """The updater into the mod's folder, as it ships: without a release key (it asks for no signature)."""
    triple, ext, extra = parts.UPDATER_TARGETS[target]
    name = f"{MOD_ID}-updater{ext}"
    mod = BUILD / "mods" / MOD_ID
    mod.mkdir(parents=True, exist_ok=True)
    cmd = parts.updater_command(zig, mod / name, triple, extra, [*SDK_NAMES, *NO_FOLDERS])
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)
    for junk in mod.glob("*.pdb"):
        junk.unlink()
    if target == "linux":   # the script that starts it there
        (mod / f"{MOD_ID}-updater.sh").write_bytes((SDK / "parts" / "updater" / "updater.sh").read_bytes().replace(b"\r\n", b"\n"))
    print("built", mod / name, (mod / name).stat().st_size, "bytes")


def build(zig, target, debug):
    triple, name = TARGETS[target]
    out_dir = BUILD / "mods" / MOD_ID / "plugin"
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / name
    core, libs = core_sources(target)
    cmd = [zig, "cc", "-target", triple, "-shared", "-fvisibility=hidden", "-O0" if debug else "-O2", "-g" if debug else "-s",
           *WARN, *NO_FOLDERS, *INCLUDE, *PRODUCT, f'-DSFMP_VERSION="{version()}"', "-o", str(out), *[str(SRC / s) for s in SOURCES], *core]
    if target == "linux":
        # -D_GNU_SOURCE: -std=c11 hides POSIX (pthread rwlocks, clock_gettime, nanosleep...) that the mod core uses
        cmd += ["-fPIC", "-D_GNU_SOURCE=", "-Wl,--no-undefined"]
    cmd += libs
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)
    for junk in out_dir.glob("*.lib"):
        junk.unlink()
    for junk in out_dir.glob("*.pdb"):
        if not debug:
            junk.unlink()
    print("built", out, out.stat().st_size, "bytes")


# ---- the catalogs (sar_ui.h, "Languages") --------------------------------------------------------------------------
I18N = HERE / "package" / "i18n"
ASSETS = HERE / "package" / "assets"   # the pictures: mods/starfoxmp/assets/
# every menu language of the runtime: a catalog of another name is never read
LANGUAGES = ["en", "ja", "fr", "de", "it", "es", "nl", "pt", "pt-BR", "ru", "zh-Hans", "zh-Hant", "ko", "es-419", "ca", "gl",
             "eu", "pl", "tr", "uk", "th", "vi", "id", "ar", "hi"]
KEY_RULE = re.compile(r"[A-Za-z0-9._\-:/]{1,63}")
TEXT_MAX, FILE_MAX, ENTRIES_MAX = 4095, 1 << 20, 8192
C_STRING = r'"(?:[^"\\\n]|\\.)*"'
MOD_TEXT = re.compile(r'\bK(?:_EN)?\(\s*(%s)\s*,\s*((?:%s\s*)+)\)' % (C_STRING, C_STRING))
CORE_TEXT = re.compile(r'\btr\(\s*(%s)\s*,\s*((?:(?:%s|INFINITY_PRODUCT_[A-Z_]+|REPO)\s*)+)\)' % (C_STRING, C_STRING))
HOLE = re.compile(r"\{[A-Za-z_][A-Za-z0-9_]*\}")
CONVERSION = re.compile(r"%(?:%|[-+ #0-9.hlzjt]*[A-Za-z])")
# Arabic Presentation Forms-A and -B (letters in a joined form, the lam-alef ligatures), and the private use areas
PRESENTATION = re.compile("[ﭐ-﷿ﹰ-﻿]")
PRIVATE_USE = re.compile("[-\U000F0000-\U000FFFFD\U00100000-\U0010FFFD]")
# the catalogs that are in a script of their own: its name, a letter of it
SCRIPTS = {"ar": ("Arabic", re.compile("[ء-يٮ-ۓ]")), "hi": ("Devanagari", re.compile("[ऄ-हक़-ॡ]"))}
CORE_NAMES = {"INFINITY_PRODUCT_NAME": MOD_NAME, "INFINITY_PRODUCT_ID": MOD_ID, "REPO": MOD_REPO}


def c_text(literals, where):
    """The text of adjacent C string literals (and the name macros of Infinity's parts)."""
    out = []
    for part in re.findall(r"%s|INFINITY_PRODUCT_[A-Z_]+|REPO" % C_STRING, literals):
        if not part.startswith('"'):
            if part not in CORE_NAMES:
                sys.exit(f"{where}: {part} in a text: build_plugin.py does not know its value")
            out.append(CORE_NAMES[part])
            continue

        def escape(m):
            c = m.group(1)
            if c not in '"\\n\'':
                sys.exit(f"{where}: \\{c} in a text: write the character itself")
            return "\n" if c == "n" else c
        out.append(re.sub(r"\\(.)", escape, part[1:-1]))
    return "".join(out)


def source_texts():
    """({key: English}, the keys of the updater's texts, sdk.*): every text of the sources, as the catalogs name it. The
    account page's (infinity.*) come translated with the SDK: stage() adds them."""
    texts, core = {}, set()
    files = [(f, MOD_TEXT, "") for f in sorted(SRC.glob("*.[ch]"))]
    files.append((SDK / "parts" / "src" / "update.c", CORE_TEXT, "sdk."))
    for path, pattern, prefix in files:
        # without the lines that are comments (their examples), line for line
        source = re.sub(r"(?m)^[ \t]*//.*$", "", path.read_text(encoding="utf-8"))
        for m in pattern.finditer(source):
            where = f"{path.name}:{source.count(chr(10), 0, m.start()) + 1}"
            key, text = prefix + c_text(m.group(1), where), c_text(m.group(2), where)
            if not KEY_RULE.fullmatch(key) or not (prefix or key.startswith("sfmp.")):
                sys.exit(f"{where}: {key!r} is no key of the mod's catalogs (sfmp.*, at most 63 of letters, digits and . _ - : /)")
            if texts.setdefault(key, text) != text:
                sys.exit(f"{where}: {key} has two English texts: {texts[key]!r} and {text!r}")
            if prefix:
                core.add(key)
    return texts, core


def read_catalog(path):
    raw = path.read_bytes()
    if len(raw) > FILE_MAX:
        sys.exit(f"{path.name}: {len(raw)} bytes, over the runtime's {FILE_MAX}")
    if raw.startswith(b"\xef\xbb\xbf"):
        sys.exit(f"{path.name}: starts with a byte order mark")

    def pairs(items):
        seen = {}
        for k, v in items:
            if k in seen:
                sys.exit(f"{path.name}: {k} is there twice")
            seen[k] = v
        return seen
    try:
        data = json.loads(raw.decode("utf-8"), object_pairs_hook=pairs)
    except (UnicodeDecodeError, ValueError) as e:
        sys.exit(f"{path.name}: not UTF-8 JSON: {e}")
    if not isinstance(data, dict) or not all(isinstance(v, str) for v in data.values()):
        sys.exit(f"{path.name}: not one flat object of strings")
    if len(data) > ENTRIES_MAX:
        sys.exit(f"{path.name}: {len(data)} entries, over the runtime's {ENTRIES_MAX}")
    return data


def check_catalogs():
    """Every catalog against the sources and the runtime's rules; exits with every fault named. Returns the languages
    there are, in the runtime's order."""
    if parts.check_texts():
        sys.exit(1)
    texts, core = source_texts()
    faults = []
    names = sorted(p.name for p in I18N.glob("*")) if I18N.is_dir() else []
    for name in names:
        if not name.endswith(".json") or name[:-5] not in LANGUAGES:
            faults.append(f"{name}: not <lang>.json of a menu language of the runtime ({' '.join(LANGUAGES)})")
    if "en.json" not in names:
        sys.exit(f"{I18N}: no en.json")
    if faults:
        sys.exit("\n".join(faults))
    en = read_catalog(I18N / "en.json")
    for key in sorted(set(texts) - set(en)):
        faults.append(f"en.json: {key} is missing: {json.dumps(texts[key], ensure_ascii=False)}")
    for key in sorted(set(en) - set(texts)):
        faults.append(f"en.json: {key} is no text of the sources")
    for key, text in en.items():
        if key not in texts:
            continue
        if key not in core and text != texts[key]:
            faults.append(f"en.json: {key} is not the sources' text: {json.dumps(texts[key], ensure_ascii=False)}")
        if key in core and CONVERSION.findall(text) != CONVERSION.findall(texts[key]):
            faults.append(f"en.json: {key} does not have the conversions of the updater's text: {texts[key]!r}")
    languages = [lang for lang in LANGUAGES if f"{lang}.json" in names]
    theirs = json.loads((SDK / "parts" / "texts" / "en.json").read_text(encoding="utf-8"))   # a language may word those its own way
    for lang in languages:
        catalog = en if lang == "en" else read_catalog(I18N / f"{lang}.json")
        for key in sorted(set(en) - set(catalog)):
            faults.append(f"{lang}.json: {key} is missing (\"\" for a text not translated yet)")
        for key in sorted(set(catalog) & set(theirs)):
            if CONVERSION.findall(catalog[key]) != CONVERSION.findall(theirs[key]) or not catalog[key]:
                faults.append(f"{lang}.json: {key} does not have the conversions of the SDK's text: {theirs[key]!r}")
        for key in sorted(set(catalog) - set(en) - set(theirs)):
            faults.append(f"{lang}.json: {key} is not in en.json")
        for key, text in catalog.items():
            if not KEY_RULE.fullmatch(key):
                faults.append(f"{lang}.json: {key!r} is no key")
            if len(text.encode("utf-8")) > TEXT_MAX:
                faults.append(f"{lang}.json: {key} is over {TEXT_MAX} bytes")
            if key not in en or (not text and lang != "en"):
                continue
            if not text:
                faults.append(f"en.json: {key} is empty")
            if sorted(HOLE.findall(text)) != sorted(HOLE.findall(en[key])):
                faults.append(f"{lang}.json: {key} does not have the places of the English text: {' '.join(HOLE.findall(en[key])) or 'none'}")
            if key in core and CONVERSION.findall(text) != CONVERSION.findall(en[key]):
                faults.append(f"{lang}.json: {key} does not have the conversions of the English text, in its order: "
                              f"{' '.join(CONVERSION.findall(en[key])) or 'none'}")
            if key not in core and "\n" in text:
                faults.append(f"{lang}.json: {key} has a line break")
            # plain Unicode in the order it is read: what draws the text joins and orders the letters, so a catalog
            # has no letter in a joined form and no character of one font's own
            if PRESENTATION.search(text):
                faults.append(f"{lang}.json: {key} has Arabic Presentation Forms: write the plain letters (U+0600-06FF), in reading order")
            if PRIVATE_USE.search(text):
                faults.append(f"{lang}.json: {key} has private use characters: write plain Unicode")
        # an Arabic or Hindi catalog is in its script: a text in Latin letters only is a name, an address, or a mistake
        if lang in SCRIPTS:
            said = [key for key, text in catalog.items() if text]
            latin = [key for key in said if not SCRIPTS[lang][1].search(catalog[key])]
            if len(latin) * 10 > len(said):
                faults.append(f"{lang}.json: {len(latin)} of {len(said)} texts have no {SCRIPTS[lang][0]} letter "
                              f"({' '.join(latin[:5])}...)")
    if faults:
        sys.exit("\n".join(faults))
    return languages


def stage():
    mod = BUILD / "mods" / MOD_ID
    mod.mkdir(parents=True, exist_ok=True)
    manifest = {
        "id": MOD_ID,
        "name": "SpaceAnimalsMP",
        "version": version(),
        "api": 1,
        "game": ["2.0.0"],
        "has_plugin": True,
        "hooks": "hooks.txt",
        "description": "Online play on community SpaceAnimalsMP servers.",
        "homepage": "https://github.com/anarqz/SpaceAnimalsMP",
    }
    (mod / "mod.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    shutil.copy2(HERE / "hooks.txt", mod / "hooks.txt")
    for extra in ("README.txt",):
        p = HERE / "package" / extra
        if p.exists():
            shutil.copy2(p, mod / extra)
    # the license the mod is conveyed under, and NobodyPlaysLonelyNow's additional terms it carries
    for src, name in ((HERE.parent / "LICENSE", "LICENSE.txt"), (HERE.parent / "NOTICE.md", "NOTICE.md"),
                      (HERE.parent / "npln" / "ADDITIONAL-TERMS.md", "ADDITIONAL-TERMS.md")):
        shutil.copy2(src, mod / name)
    catalogs = check_catalogs()   # the texts in the runtime's menu languages: mods/starfoxmp/i18n/<lang>.json
    (mod / "i18n").mkdir(exist_ok=True)
    for lang in catalogs:
        texts = json.loads((SDK / "parts" / "texts" / f"{lang}.json").read_text(encoding="utf-8"))   # infinity.*
        texts.update(read_catalog(I18N / f"{lang}.json"))
        (mod / "i18n" / f"{lang}.json").write_text(json.dumps(texts, ensure_ascii=False, indent=1) + "\n", encoding="utf-8", newline="\n")
    print("catalogs", len(catalogs), "languages:", " ".join(catalogs))
    pictures = sorted(p for p in ASSETS.glob("*") if p.suffix in (".jpg", ".png"))   # the welcome's (ui_welcome.c)
    (mod / "assets").mkdir(exist_ok=True)
    for p in pictures:
        shutil.copy2(p, mod / "assets" / p.name)
    print("assets", " ".join(p.name for p in pictures) or "none")
    return mod


def server_address(data):
    """The first address of a game server in a file that players get, or None. Also as Windows has text, two bytes a letter."""
    for text in (data, data[::2], data[1::2]):
        for found in INFINITY_NAMES.finditer(text):
            if found[1].lower() not in NAMES_TO_HAVE:
                return found[0].decode()
        if raw := RAW_ADDRESS.search(text):
            return raw[0].decode()
    return None


def package(mod):
    """starfoxmp-mod-<version>.zip: the mod's folder under starfoxmp/, each file with a Unix mode (the updater on Linux
    keeps it: its program and its script can be run)."""
    for f in mod.rglob("*"):
        found = f.is_file() and A_USERS_FOLDER.search(f.read_bytes())
        if found:
            sys.exit(f"{f.relative_to(mod)} names a folder of this computer ({found[0].decode(errors='replace')}): no package")
        found = f.is_file() and server_address(f.read_bytes())
        if found:
            sys.exit(f"{f.relative_to(mod)} has a game server's address in it ({found}), which only Beholder's list may say: no package")
    zpath = BUILD / f"{MOD_ID}-mod-{version()}.zip"
    runs = {f"{MOD_ID}-updater", f"{MOD_ID}-updater.sh"}
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(mod.rglob("*")):
            if f.is_file():
                info = zipfile.ZipInfo.from_file(f, f"{MOD_ID}/{f.relative_to(mod).as_posix()}")
                info.compress_type = zipfile.ZIP_DEFLATED
                info.create_system = 3
                info.external_attr = (0o100000 | (0o755 if f.name in runs or f.suffix == ".so" else 0o644)) << 16
                z.writestr(info, f.read_bytes())
    print("packaged", zpath)
    return zpath


def make(zig, targets, debug=False):
    """The mod's folder for the targets: the plugin, the updater, Infinity's library, mod.json and hooks.txt. Returns it."""
    mod = BUILD / "mods" / MOD_ID
    if mod.exists():
        shutil.rmtree(mod)   # nothing of an earlier build (another target's library, another version's updater)
    for t in targets:
        build(zig, t, debug)
        build_updater(zig, t)
        shutil.copy2(build_library(zig, t), mod / LIBRARY[t][1])
    library_licenses(mod / "infinity-licenses.txt")
    return stage()


def check_reports(folder, data):
    """The bug reports of the plugin's tests: this version's logs only, and no address in any file."""
    reports = sorted(folder.rglob("*.zip"))
    inside = [{n: z.read(n).decode("utf-8", "replace") for n in z.namelist()} for z in map(zipfile.ZipFile, reports)]
    said = "".join(text for files in inside for text in files.values())
    wrong = [a for a in ("203.0.113", "2001:db8", "play.example", "127.0.0.1", "an old line") if a in said]
    if wrong or "this run: <address>:5000 and <address> at http://<address>/x" not in said or "Server: http://<address>" not in said:
        sys.exit(f"the bug reports ({len(reports)}: {[sorted(i) for i in inside]}) are not as they should be: {wrong}")
    if list(data.glob("bug-*")):
        sys.exit("the bug report's copies are still there")
    print(f"bug reports: OK ({len(reports)}, {sorted(inside[0])})", flush=True)


def check_addresses():
    """What server_address finds, and what it leaves."""
    for bad in ("https://play.infinitymp.dev", "a.b.ANARQZ.dev:7000", "http://203.0.113.5/x", "203.0.113.5:7001", "1.1.1.1:8080", "http://1.1.1.1", "arenegyld.infinitymp.dev"):
        for data in (bad.encode(), f"\0{bad}\0".encode("utf-16-le"), b"x" + bad.encode("utf-16-le")):
            assert server_address(data), (bad, data)
    for good in ("https://id.infinitymp.dev https://beholder.infinitymp.dev https://id.anarqz.dev", "https://infinitymp.dev/x", "http://127.0.0.1:7999",
                 "0.0.0.0:0", "relay1.1.1.1:80error", "version 1.2.3.4", "https://github.com/anarqz/SpaceAnimalsMP", "uespemosarenegyld.infinitymp.dev"):
        assert not server_address(good.encode()), good


def test(zig, online=True):
    check_addresses()
    catalogs = check_catalogs()
    print(f"catalogs: OK ({len(catalogs)} languages, {len(source_texts()[0])} keys)", flush=True)
    BUILD.mkdir(exist_ok=True)
    exe = BUILD / ("test_plugin.exe" if sys.platform == "win32" else "test_plugin")
    core, libs = core_sources(modcore.host())
    cmd = [zig, "cc", "-O1", "-g", *WARN, *INCLUDE, *PRODUCT, "-DSFMP_TESTING", "-o", str(exe), str(HERE / "tests" / "test_plugin.c"),
           *[str(SRC / s) for s in SOURCES], *core, *libs]
    if sys.platform != "win32":
        cmd += ["-D_GNU_SOURCE="]
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("SFMP_", "INFINITY_"))}
    with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as side:
        # the account's pages talk to a fake seat server on 127.0.0.1 (the mod core's tests/fake_seat.py)
        portfile = pathlib.Path(side) / "port-seat"
        seat = subprocess.Popen([sys.executable, "-I", str(HERE / "tests" / "seat_with_ca.py"), str(modcore.TESTS / "fake_seat.py"), str(portfile)])
        try:
            modcore.wait_portfile(portfile, seat, "fake_seat.py")
            # never the real Infinity, a browser, nor the accounts of whoever runs this
            env.update(NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", INFINITY_NO_BROWSER="1", NPLN_NO_BROWSER="1",
                       INFINITY_ACCOUNTS_DIR=str(pathlib.Path(side) / "accounts"), SFMP_DATA_DIR=str(pathlib.Path(side) / "data"),
                       INFINITY_IDENTITY="http://127.0.0.1:9", INFINITY_BEHOLDER="http://127.0.0.1:9", INFINITY_RECORDS="http://127.0.0.1:9")
            r = subprocess.run([str(exe), tmp, str(HERE / "hooks.txt"), str(portfile)], env=env)
            check_reports(pathlib.Path(tmp), pathlib.Path(side) / "data")
        finally:
            seat.kill()
            seat.wait()
    if r.returncode or not online:
        return r.returncode

    # the same program with the real library, on this repository's server and a whole Infinity on this computer
    library = build_library(zig, modcore.host())
    builds, end = ROOT / "rust" / "target", ".exe" if sys.platform == "win32" else ""
    for cwd, crate in ((SDK, "infinity-dev"), (ROOT / "rust", "starfoxmp-server")):
        cmd = ["cargo", "build", "--release", "--locked", "-j", str(JOBS), "-p", crate, "--target-dir", str(builds)]
        print("+", " ".join(cmd), flush=True)
        subprocess.run(cmd, check=True, cwd=cwd)
    updater = BUILD / f"{MOD_ID}-updater{end}"
    _, _, extra = parts.UPDATER_TARGETS[modcore.host()]
    subprocess.run([str(c) for c in parts.updater_command(zig, updater, None, extra, SDK_NAMES)], check=True)
    sys.path.insert(0, str(HERE / "tests"))
    import online as play
    play.run(exe, library, builds / "release" / f"server{end}", builds / "release" / f"infinity-dev{end}", updater)   # raises when something is wrong
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--zig")
    ap.add_argument("--target", default="windows", choices=["windows", "linux", "all"])
    ap.add_argument("--package", action="store_true")
    ap.add_argument("--install", metavar="GAMEDIR")
    ap.add_argument("--debug", action="store_true")
    ap.add_argument("--offline", action="store_true", help="with --test: without tests/online.py (needs no Rust)")
    ap.add_argument("--test", action="store_true", help="the plugin's tests")
    args = ap.parse_args()
    zig = zig_path(args.zig)
    if args.test:
        code = test(zig, not args.offline)
        print(f"tests: {'OK' if code == 0 else f'failed ({code})'}", flush=True)
        sys.exit(1 if code else 0)
    mod = make(zig, ["windows", "linux"] if args.target == "all" else [args.target], args.debug)
    if args.package:
        package(mod)
    if args.install:
        dest = pathlib.Path(args.install) / "mods" / MOD_ID
        shutil.copytree(mod, dest, dirs_exist_ok=True)
        print("installed", dest)


if __name__ == "__main__":
    main()
