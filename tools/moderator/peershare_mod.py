#!/usr/bin/env python3
"""PeerShare moderator tool: propose titles for the catalog, sign it, publish it in the repository.

The catalog lives in this repository:
  catalog/titles.json              the proposed and accepted titles, changed by pull request
  catalog/signed/<public key>.json one moderator's signed copy: what consoles actually accept

Anyone (no key needed):
  peershare_mod.py titles             titles the consoles on this network offer
  peershare_mod.py propose TITLE      hash a console's copy of TITLE and add it to catalog/titles.json;
                                      then commit it on a branch and open a pull request
Moderators (key in ~/.config/peershare-moderator, mode 0600, never committed or sent anywhere):
  peershare_mod.py keygen NAME        create a key; its public key goes into MODERATOR_KEYS in the Makefile
  peershare_mod.py pubkey
  peershare_mod.py revoke TITLE [--content PREFIX]
  peershare_mod.py list
  peershare_mod.py publish [--push]   sign catalog/titles.json as merged into catalog/signed/<key>.json and
                                      commit it (and push). Consoles fetch it from GitHub within minutes.

Consoles are found on this machine's /24 (port 7173); nothing to type. Needs: pip install cryptography.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import socket
import stat
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

try:
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
except ImportError:  # proposing titles needs no key
    serialization = Ed25519PrivateKey = None

PORT = 7173
HOME = Path(os.environ.get("PEERSHARE_MOD_HOME", Path.home() / ".config" / "peershare-moderator"))
KEY = HOME / "moderator.key"
STATE = HOME / "state.json"  # this moderator's name and last seq
REPO = Path(__file__).resolve().parent.parent.parent
TITLES = REPO / "catalog" / "titles.json"
SIGNED = REPO / "catalog" / "signed"


def die(msg):
    print(msg, file=sys.stderr)
    sys.exit(1)


# ---------------------------------------------------------------- key and list
def load_key():
    if not KEY.exists():
        die(f"No key yet: run keygen NAME first ({KEY})")
    mode = KEY.stat().st_mode
    if mode & (stat.S_IRWXG | stat.S_IRWXO):
        die(f"{KEY} is readable by others; chmod 600 it")
    seed = bytes.fromhex(KEY.read_text().strip())
    return Ed25519PrivateKey.from_private_bytes(seed)


def public_hex(key):
    return key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex()


def load_state():
    if not STATE.exists():
        die("No key yet: run keygen NAME first")
    return json.loads(STATE.read_text())


def save_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n")
    os.replace(tmp, path)


def load_titles():
    return json.loads(TITLES.read_text())["titles"] if TITLES.exists() else []


def save_titles(titles):
    titles.sort(key=lambda t: (t["title"], t["version"], t["content"]))
    save_json(TITLES, {"titles": titles})


# ---------------------------------------------------------------- content fingerprint
def title_contents(entries):
    """Same value as TitleContents() in peer_transfer.cpp: what an approval pins."""
    by_path = {e["path"]: e for e in entries}
    out = []
    for root in entries:
        if not root.get("title"):
            continue
        path = root["path"]
        if "/" in path:
            parent = by_path.get(path.rsplit("/", 1)[0])
            if parent is not None and parent.get("title"):
                continue
        lines, size = [], 0
        for e in entries:
            p = e["path"]
            if p == path:
                rel = ""
            elif p.startswith(path + "/") and len(p) > len(path) + 1:
                rel = p[len(path) + 1:]
            else:
                continue
            digest = "d" if e["dir"] else e["sha256"]
            lines.append(rel.encode() + b"\0" + str(e["size"]).encode() + b"\0" + digest.encode() + b"\n")
            size += e["size"]
        lines.sort()
        if root["dir"]:
            kind = "dir"
        else:
            leaf = path.rsplit("/", 1)[-1].lower()
            kind = leaf.rsplit(".", 1)[1] if "." in leaf else ""
        h = hashlib.sha256(b"peershare-content-1\0" + kind.encode() + b"\n")
        for line in lines:
            h.update(line)
        out.append({"title": root["title"], "content": h.hexdigest(), "size": size})
    return out


# ---------------------------------------------------------------- network
def get_json(url, timeout=10, data=None):
    req = urllib.request.Request(url, data=data, method="POST" if data is not None else "GET",
                                 headers={"Content-Type": "application/json"} if data is not None else {})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.status, json.loads(r.read() or b"null")


def local_ipv4():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))  # no packet is sent; picks the LAN interface
        return s.getsockname()[0]
    finally:
        s.close()


def lan_consoles():
    me = local_ipv4()
    base = me.rsplit(".", 1)[0]
    hosts = [f"{base}.{i}" for i in range(1, 255) if f"{base}.{i}" != me]

    def probe(h):
        try:
            with socket.create_connection((h, PORT), timeout=0.7):
                return h
        except OSError:
            return None

    with concurrent.futures.ThreadPoolExecutor(64) as pool:
        return [h for h in pool.map(probe, hosts) if h]


def catalog(host):
    try:
        status, body = get_json(f"http://{host}:{PORT}/api/peer/catalog?all=1", timeout=15)
        return body.get("titles", []) if status == 200 else []
    except (OSError, ValueError):
        return []


def manifest(host, title):
    url = f"http://{host}:{PORT}/api/peer/catalog/manifest?title={title}&all=1"
    while True:
        try:
            status, body = get_json(url, timeout=30)
        except urllib.error.HTTPError as e:
            die(f"{host}: {json.loads(e.read() or b'{}').get('error', e)}")
        if status == 200:
            return body
        total = body.get("total") or 1
        print(f"\r  {host} hashing {title}: {100 * body.get('hashed', 0) // total}%", end="", flush=True)
        time.sleep(2)


# ---------------------------------------------------------------- commands
def cmd_keygen(args):
    if KEY.exists():
        die(f"{KEY} already exists; a moderator keeps one key")
    HOME.mkdir(parents=True, exist_ok=True, mode=0o700)
    key = Ed25519PrivateKey.generate()
    seed = key.private_bytes(serialization.Encoding.Raw, serialization.PrivateFormat.Raw, serialization.NoEncryption())
    fd = os.open(KEY, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "w") as f:
        f.write(seed.hex() + "\n")
    save_json(STATE, {"moderator": args.name[:64], "seq": 0})
    print(f"Key saved to {KEY} (keep a private backup; never share it).")
    print(f"Public key, for MODERATOR_KEYS in the Makefile:\n{public_hex(key)}")


def cmd_pubkey(_):
    print(public_hex(load_key()))


def cmd_titles(_):
    listed = {(t["title"], t["size"]) for t in load_titles()}
    hosts = lan_consoles()
    if not hosts:
        die("No PeerShare console found on this network")
    for h in hosts:
        for t in catalog(h):
            mark = "no catálogo" if (t["title"], t["size"]) in listed else "-"
            print(f"{h:15} {t['title']}  v{t.get('version') or '?':10} {t['size']:>14,}  {mark:11} {t.get('name', '')}")


def cmd_propose(args):
    title = args.title.upper()
    hosts = [args.host] if args.host else lan_consoles()
    sources = [(h, t) for h in hosts for t in catalog(h) if t["title"] == title]
    if not sources:
        die(f"No console on this network offers {title}")
    if len(sources) > 1:
        print(f"{title} is on {len(sources)} consoles; using {sources[0][0]} (pass --host to pick another)")
    host, item = sources[0]
    m = manifest(host, title)
    print()
    found = [c for c in title_contents(m["entries"]) if c["title"] == title]
    if len(found) != 1:
        die("The manifest does not hold exactly one copy of the title")
    c = found[0]
    entry = {"title": title, "version": item.get("version", ""), "size": c["size"], "content": c["content"],
             "name": args.name or item.get("name", "")}
    print(json.dumps(entry, indent=2, ensure_ascii=False))
    titles = [t for t in load_titles() if not (t["title"] == title and t["content"] == c["content"])]
    titles.append(entry)
    save_titles(titles)
    print(f"Added to {TITLES.relative_to(REPO)}. Commit it on a branch and open a pull request;")
    print("a moderator checks the game and signs the catalog after merging.")


def cmd_revoke(args):
    title = args.title.upper()
    titles = load_titles()
    keep = [t for t in titles if not (t["title"] == title and t["content"].startswith(args.content or ""))]
    if len(keep) == len(titles):
        die("Nothing matched")
    save_titles(keep)
    print(f"Removed {len(titles) - len(keep)} entr(ies). Run publish so consoles drop it.")


def cmd_list(_):
    for t in load_titles():
        print(f"{t['title']}  v{t['version'] or '?':10} {t['size']:>14,}  {t['content'][:16]}  {t['name']}")
    for f in sorted(SIGNED.glob("*.json")):
        p = json.loads(json.loads(f.read_text())["payload"])
        print(f"signed by {p['moderator']} ({f.stem[:16]}…): seq {p['seq']}, {len(p['titles'])} title(s)")


def git(*args):
    return subprocess.run(["git", "-C", str(REPO), *args], check=True, capture_output=True, text=True).stdout


def cmd_publish(args):
    key, state = load_key(), load_state()
    titles = load_titles()
    if git("status", "--porcelain", "--", str(TITLES)).strip():
        die(f"{TITLES.relative_to(REPO)} has uncommitted changes: sign only what was merged")
    # Never lower than a seq already published, even if the state file was restored from a backup.
    state["seq"] = max(state["seq"] + 1, int(time.time()))
    payload = json.dumps({"format": 1, "moderator": state["moderator"], "seq": state["seq"], "titles": titles},
                         ensure_ascii=True, separators=(",", ":"))
    pub = public_hex(key)
    envelope = {"payload": payload, "key": pub, "sig": key.sign(payload.encode()).hex()}
    out = SIGNED / f"{pub}.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(envelope) + "\n")
    save_json(STATE, state)
    git("add", str(out))
    git("commit", "-m", f"catalog: {state['moderator']} signs {len(titles)} title(s), seq {state['seq']}", "--", str(out))
    print(f"Signed {len(titles)} title(s), seq {state['seq']}: {out.relative_to(REPO)} committed.")
    if args.push:
        git("push")
        print("Pushed. Consoles pick it up on their next search or within 10 minutes.")
    else:
        print("Run git push (or publish --push) to send it out.")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("keygen"); s.add_argument("name"); s.set_defaults(fn=cmd_keygen)
    sub.add_parser("pubkey").set_defaults(fn=cmd_pubkey)
    sub.add_parser("titles").set_defaults(fn=cmd_titles)
    s = sub.add_parser("propose"); s.add_argument("title"); s.add_argument("--host"); s.add_argument("--name")
    s.set_defaults(fn=cmd_propose)
    s = sub.add_parser("revoke"); s.add_argument("title"); s.add_argument("--content"); s.set_defaults(fn=cmd_revoke)
    sub.add_parser("list").set_defaults(fn=cmd_list)
    s = sub.add_parser("publish"); s.add_argument("--push", action="store_true"); s.set_defaults(fn=cmd_publish)
    args = p.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
