#!/usr/bin/env python3
"""PeerShare catalog tool.

The catalog is catalog/titles.json in this repository, changed by pull request. When a change
reaches main, the "catalog" GitHub Actions workflow signs it into catalog/signed/<key>.json, which is
what consoles download. Nobody signs by hand.

  peershare_catalog.py titles             titles the consoles on this network offer
  peershare_catalog.py propose TITLE      hash a console's copy of TITLE and add it to catalog/titles.json;
                                          then commit it on a branch and open a pull request
  peershare_catalog.py export [--host IP] [-o FILE]
                                          every title ShadowMount+ loads on the consoles, as catalog
                                          entries (title, version, size, content, name), JSON
  peershare_catalog.py revoke TITLE [--content PREFIX]
  peershare_catalog.py list
  peershare_catalog.py check              validate catalog/titles.json as consoles will (pull request check)
  peershare_catalog.py sign               used by the workflow: sign titles.json with the key in
                                          $CATALOG_SIGNING_KEY (64 hex) into catalog/signed/<public key>.json

Consoles are found on this machine's /24 (port 7173); nothing to type. sign needs: pip install cryptography.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import socket
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

PORT = 7173
REPO = Path(__file__).resolve().parent.parent.parent
TITLES = REPO / "catalog" / "titles.json"
SIGNED = REPO / "catalog" / "signed"


def die(msg):
    print(msg, file=sys.stderr)
    sys.exit(1)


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
    """Same value as TitleContents() in peer_transfer.cpp: what a catalog entry pins."""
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


# ---------------------------------------------------------------- validation (as moderation.cpp checks)
def problems(titles):
    out, seen = [], set()
    for i, t in enumerate(titles):
        where = f"titles[{i}] {t.get('title', '?')}"
        if set(t) != {"title", "version", "size", "content", "name"}:
            out.append(f"{where}: needs exactly title, version, size, content, name")
            continue
        if not re.fullmatch(r"[A-Z]{4}\d{5}", str(t["title"])):
            out.append(f"{where}: title must be 4 capital letters and 5 digits")
        if not re.fullmatch(r"[0-9.]{0,16}", str(t["version"])):
            out.append(f"{where}: version must be digits and dots, at most 16")
        if not (isinstance(t["size"], int) and 0 < t["size"] <= 1 << 50):
            out.append(f"{where}: size must be a positive whole number of bytes")
        if not re.fullmatch(r"[0-9a-f]{64}", str(t["content"])):
            out.append(f"{where}: content must be 64 lowercase hex digits (from propose)")
        if not isinstance(t["name"], str) or len(t["name"]) > 255:
            out.append(f"{where}: name must be text, at most 255 characters")
        if (t["title"], t["content"]) in seen:
            out.append(f"{where}: listed twice")
        seen.add((t["title"], t["content"]))
    if len(titles) > 20000:
        out.append("more than 20000 titles")
    return out


# ---------------------------------------------------------------- network
def get_json(url, timeout=10):
    with urllib.request.urlopen(url, timeout=timeout) as r:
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
        print(f"\r  {host} hashing {title}: {100 * body.get('hashed', 0) // total}%", end="", flush=True, file=sys.stderr)
        time.sleep(2)


# ---------------------------------------------------------------- commands
def cmd_titles(_):
    listed = {(t["title"], t["size"]) for t in load_titles()}
    hosts = lan_consoles()
    if not hosts:
        die("No PeerShare console found on this network")
    for h in hosts:
        for t in catalog(h):
            mark = "in catalog" if (t["title"], t["size"]) in listed else "-"
            print(f"{h:15} {t['title']}  v{t.get('version') or '?':10} {t['size']:>14,}  {mark:10} {t.get('name', '')}")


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
    print("once it is merged, consoles pick it up within minutes.")


def cmd_export(args):
    hosts = [args.host] if args.host else lan_consoles()
    if not hosts:
        die("No PeerShare console found on this network")
    entries, seen = [], set()
    for h in hosts:
        for item in catalog(h):
            title = item["title"]
            if (title, item["size"]) in seen:
                continue
            m = manifest(h, title)
            print(file=sys.stderr)
            for c in title_contents(m["entries"]):
                if c["title"] == title:
                    entries.append({"title": title, "version": item.get("version", ""), "size": c["size"],
                                    "content": c["content"], "name": item.get("name", "")})
                    seen.add((title, item["size"]))
    entries.sort(key=lambda t: (t["title"], t["version"]))
    text = json.dumps(entries, indent=2, ensure_ascii=False) + "\n"
    if args.output:
        Path(args.output).write_text(text, encoding="utf-8")
        print(f"{len(entries)} title(s) written to {args.output}", file=sys.stderr)
    else:
        sys.stdout.write(text)


def cmd_revoke(args):
    title = args.title.upper()
    titles = load_titles()
    keep = [t for t in titles if not (t["title"] == title and t["content"].startswith(args.content or ""))]
    if len(keep) == len(titles):
        die("Nothing matched")
    save_titles(keep)
    print(f"Removed {len(titles) - len(keep)} entr(ies). Commit and open a pull request.")


def cmd_list(_):
    for t in load_titles():
        print(f"{t['title']}  v{t['version'] or '?':10} {t['size']:>14,}  {t['content'][:16]}  {t['name']}")
    for f in sorted(SIGNED.glob("*.json")):
        p = json.loads(json.loads(f.read_text())["payload"])
        print(f"signed ({f.stem[:16]}…): seq {p['seq']}, {len(p['titles'])} title(s)")


def cmd_check(_):
    issues = problems(load_titles())
    if issues:
        die("\n".join(issues))
    print(f"{len(load_titles())} title(s), all valid")


def cmd_sign(_):
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    seed = os.environ.get("CATALOG_SIGNING_KEY", "").strip()
    if not re.fullmatch(r"[0-9a-f]{64}", seed):
        die("CATALOG_SIGNING_KEY is not set (64 hex digits)")
    titles = load_titles()
    issues = problems(titles)
    if issues:
        die("\n".join(issues))
    key = Ed25519PrivateKey.from_private_bytes(bytes.fromhex(seed))
    pub = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex()
    out = SIGNED / f"{pub}.json"
    previous = 0
    if out.exists():
        previous = json.loads(json.loads(out.read_text())["payload"])["seq"]
    # Consoles keep only a newer list; the time keeps it rising even if two runs land in one second.
    seq = max(previous + 1, int(time.time()))
    payload = json.dumps({"format": 1, "seq": seq, "titles": titles},
                         ensure_ascii=True, separators=(",", ":"))
    envelope = {"payload": payload, "key": pub, "sig": key.sign(payload.encode()).hex()}
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(envelope) + "\n")
    print(f"Signed {len(titles)} title(s), seq {seq}: {out.relative_to(REPO)}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("titles").set_defaults(fn=cmd_titles)
    s = sub.add_parser("propose"); s.add_argument("title"); s.add_argument("--host"); s.add_argument("--name")
    s.set_defaults(fn=cmd_propose)
    s = sub.add_parser("export"); s.add_argument("--host"); s.add_argument("-o", "--output"); s.set_defaults(fn=cmd_export)
    s = sub.add_parser("revoke"); s.add_argument("title"); s.add_argument("--content"); s.set_defaults(fn=cmd_revoke)
    sub.add_parser("list").set_defaults(fn=cmd_list)
    sub.add_parser("check").set_defaults(fn=cmd_check)
    sub.add_parser("sign").set_defaults(fn=cmd_sign)
    args = p.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
