#!/usr/bin/env python3
"""PeerShare catalog tool.

The catalog is catalog/titles.json in this repository, changed by pull request. When a change
reaches main, the "catalog" GitHub Actions workflow signs it into catalog/signed/<key>.json, which is
what consoles download. Nobody signs by hand.

  peershare_catalog.py titles             titles the consoles on this network offer
  peershare_catalog.py propose TITLE      fingerprint a console's copy of TITLE and add it to
                                          catalog/titles.json (and its piece list to catalog/pieces/);
                                          then commit them on a branch and open a pull request
  peershare_catalog.py export [--host IP] [-o FILE] [--exclude ID ...]
                                          every title ShadowMount+ loads on the consoles, as catalog
                                          entries (title, version, size, content, name), JSON
  peershare_catalog.py revoke TITLE [--content PREFIX]
  peershare_catalog.py list
  peershare_catalog.py check              validate catalog/titles.json and catalog/pieces/ as consoles will
                                          (pull request check)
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
PIECES = REPO / "catalog" / "pieces"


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
# A catalog entry's content value comes from one of two schemes (content_scheme.cpp):
#   ps5pkg  a PS5 package: SHA-256 of its 64 KiB header and its container, whose block digests then
#           vouch for every 64 KiB of the image. Nothing else is published.
#   pieces  anything else: the SHA-256 of every 4 MiB piece of every file, published in
#           catalog/pieces/<content>.json so receivers can check each piece as it arrives.
PIECE_SIZE = 4 << 20


def parse_pieces_doc(doc):
    """Checks a pieces document as ParsePiecesDoc() does; returns its problems."""
    if not isinstance(doc, dict) or doc.get("format") != 1 or doc.get("piece_size") != PIECE_SIZE:
        return ["unsupported pieces document"]
    if not re.fullmatch(r"[a-z0-9]{0,16}", str(doc.get("type", "-"))):
        return ["invalid type"]
    files = doc.get("files")
    if not isinstance(files, list) or not 0 < len(files) <= 20000:
        return ["no file list"]
    out, paths = [], set()
    for f in files:
        path, size, pieces = f.get("path"), f.get("size"), f.get("pieces", "")
        parts = path.split("/") if isinstance(path, str) and path else []
        if not isinstance(path, str) or len(path) > 1024 or any(p in ("", ".", "..") or re.search(r"[\x00-\x1f\x7f\\]", p) for p in parts) \
                or not isinstance(f.get("dir"), bool) or not isinstance(size, int) or not 0 <= size <= 1 << 50:
            out.append(f"invalid entry {path!r}")
            continue
        if path in paths:
            out.append(f"repeats {path!r}")
        paths.add(path)
        if f["dir"]:
            if size or pieces:
                out.append(f"folder {path!r} has data")
        elif not re.fullmatch(r"(?:[0-9a-f]{64})*", str(pieces)) or len(pieces) != (size + PIECE_SIZE - 1) // PIECE_SIZE * 64:
            out.append(f"{path!r} has the wrong number of pieces")
    if "" not in paths:
        out.append("no root")
    elif (doc["type"] == "dir") != any(f.get("path") == "" and f.get("dir") is True for f in files):
        out.append("type does not match the root")
    for p in paths:
        if p and (p.rsplit("/", 1)[0] if "/" in p else "") not in paths:
            out.append(f"{p!r} is outside a listed folder")
    return out


def content_from_doc(doc):
    """Same value as PiecesContent(): (content, size) of a pieces document."""
    lines, size = [], 0
    for f in doc["files"]:
        digest = b"d" if f["dir"] else hashlib.sha256(bytes.fromhex(f["pieces"])).hexdigest().encode()
        lines.append(f["path"].encode() + b"\0" + str(f["size"]).encode() + b"\0" + digest + b"\n")
        size += f["size"]
    h = hashlib.sha256(b"peershare-content-2\0" + doc["type"].encode() + b"\n")
    for line in sorted(lines):
        h.update(line)
    return h.hexdigest(), size


# ---------------------------------------------------------------- validation (as signed_catalog.cpp checks)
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


def doc_problems(titles):
    """Pieces documents: each must parse and hash to its file name; an entry without one is a PS5
    package (ps5pkg), which needs none. Documents no entry uses are reported."""
    out, used = [], {t.get("content") for t in titles}
    sizes = {}
    for t in titles:
        sizes.setdefault(t.get("content"), set()).add(t.get("size"))
    for f in sorted(PIECES.glob("*.json")) if PIECES.exists() else []:
        where = f"pieces/{f.name}"
        try:
            doc = json.loads(f.read_text())
        except ValueError:
            out.append(f"{where}: not JSON")
            continue
        issues = parse_pieces_doc(doc)
        if issues:
            out.extend(f"{where}: {i}" for i in issues)
            continue
        content, size = content_from_doc(doc)
        if content != f.stem:
            out.append(f"{where}: its content is {content}, not its file name")
        elif f.stem not in used:
            out.append(f"{where}: no catalog entry uses it")
        elif sizes[f.stem] != {size}:
            out.append(f"{where}: files add up to {size} bytes, not the entry's size")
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


class FingerprintError(Exception):
    pass


def fingerprint(host, title, retries=0):
    """{title, size, content, scheme} of the console's copy of a title, once worked out (a PS5 package
    takes seconds; anything else is read once, which can take minutes). Errors are retried."""
    url = f"http://{host}:{PORT}/api/peer/catalog/fingerprint?title={title}"
    failures = 0
    while True:
        try:
            status, body = get_json(url, timeout=30)
        except (urllib.error.HTTPError, OSError, ValueError) as e:
            if isinstance(e, urllib.error.HTTPError):
                text = e.read() or b"{}"
                try:
                    reason = json.loads(text).get("error", e)
                except ValueError:
                    reason = text.decode(errors="replace")
                if e.code == 404 and not text.strip():
                    reason = "the console runs an older PeerShare"
            else:
                reason = e
            failures += 1
            if failures > retries:
                raise FingerprintError(f"{host}: {title}: {reason}")
            print(f"\n  {host}: {title}: {reason}; retrying", file=sys.stderr)
            time.sleep(10)
            continue
        if status == 200:
            return body
        total = body.get("total") or 1
        print(f"\r  {host} reading {title}: {100 * body.get('hashed', 0) // total}%", end="", flush=True, file=sys.stderr)
        time.sleep(2)


def record(host, title, fp):
    """Checks a fingerprint and, for the pieces scheme, saves its document to catalog/pieces."""
    if fp.get("title") != title or not re.fullmatch(r"[0-9a-f]{64}", str(fp.get("content"))):
        raise FingerprintError(f"{host}: {title}: unexpected answer {fp}")
    if fp.get("scheme") == "ps5pkg":
        return
    if fp.get("scheme") != "pieces":
        raise FingerprintError(f"{host}: {title}: unknown scheme {fp.get('scheme')}")
    with urllib.request.urlopen(f"http://{host}:{PORT}/api/peer/catalog/pieces?title={title}", timeout=60) as r:
        raw = r.read()
    doc = json.loads(raw)
    issues = parse_pieces_doc(doc)
    if issues:
        raise FingerprintError(f"{host}: {title}: bad pieces document: {'; '.join(issues)}")
    if content_from_doc(doc) != (fp["content"], fp["size"]):
        raise FingerprintError(f"{host}: {title}: the pieces document does not match the fingerprint")
    PIECES.mkdir(parents=True, exist_ok=True)
    (PIECES / f"{fp['content']}.json").write_bytes(raw if raw.endswith(b"\n") else raw + b"\n")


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
    try:
        c = fingerprint(host, title, retries=3)
        print(file=sys.stderr)
        record(host, title, c)
    except (FingerprintError, OSError, ValueError) as e:
        die(str(e))
    entry = {"title": title, "version": item.get("version", ""), "size": c["size"], "content": c["content"],
             "name": args.name or item.get("name", "")}
    print(json.dumps(entry, indent=2, ensure_ascii=False))
    titles = [t for t in load_titles() if not (t["title"] == title and t["content"] == c["content"])]
    titles.append(entry)
    save_titles(titles)
    where = TITLES.relative_to(REPO)
    if c["scheme"] == "pieces":
        where = f"{where} and {(PIECES / (c['content'] + '.json')).relative_to(REPO)}"
    print(f"Added to {where}. Commit it on a branch and open a pull request;")
    print("once it is merged, consoles pick it up within minutes.")


def cmd_export(args):
    hosts = [args.host] if args.host else lan_consoles()
    if not hosts:
        die("No PeerShare console found on this network")
    out = Path(args.output) if args.output else None
    exclude = {t.upper() for t in args.exclude}
    entries, seen, failed = [], set(), []
    # Resumes: titles already in the output file are kept and not hashed again.
    if out and out.exists():
        entries = json.loads(out.read_text(encoding="utf-8"))
        seen = {(t["title"], t["size"]) for t in entries}

    def write():
        if out:
            entries.sort(key=lambda t: (t["title"], t["version"]))
            save_json(out, entries)

    for h in hosts:
        items = catalog(h)
        print(f"{h}: {len(items)} title(s)", file=sys.stderr)
        for item in items:
            title = item["title"]
            if (title, item["size"]) in seen or title in exclude:
                continue
            try:
                c = fingerprint(h, title, retries=3)
                print(file=sys.stderr)
                record(h, title, c)
            except (FingerprintError, OSError, ValueError) as e:
                print(f"\n  skipped: {e}", file=sys.stderr)
                failed.append(title)
                continue
            entries.append({"title": title, "version": item.get("version", ""), "size": c["size"],
                            "content": c["content"], "name": item.get("name", "")})
            seen.add((title, item["size"]))
            write()
    if out:
        write()
        print(f"{len(entries)} title(s) in {out}", file=sys.stderr)
    else:
        entries.sort(key=lambda t: (t["title"], t["version"]))
        sys.stdout.write(json.dumps(entries, indent=2, ensure_ascii=False) + "\n")
    if failed:
        die(f"Not exported: {', '.join(failed)} (run again to retry)")


def cmd_revoke(args):
    title = args.title.upper()
    titles = load_titles()
    keep = [t for t in titles if not (t["title"] == title and t["content"].startswith(args.content or ""))]
    if len(keep) == len(titles):
        die("Nothing matched")
    save_titles(keep)
    used = {t["content"] for t in keep}
    for t in titles:
        doc = PIECES / f"{t['content']}.json"
        if t["content"] not in used and doc.exists():
            doc.unlink()
    print(f"Removed {len(titles) - len(keep)} entr(ies). Commit and open a pull request.")


def cmd_list(_):
    for t in load_titles():
        print(f"{t['title']}  v{t['version'] or '?':10} {t['size']:>14,}  {t['content'][:16]}  {t['name']}")
    for f in sorted(SIGNED.glob("*.json")):
        p = json.loads(json.loads(f.read_text())["payload"])
        print(f"signed ({f.stem[:16]}…): seq {p['seq']}, {len(p['titles'])} title(s)")


def cmd_check(_):
    issues = problems(load_titles()) + doc_problems(load_titles())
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
    s = sub.add_parser("export"); s.add_argument("--host"); s.add_argument("-o", "--output")
    s.add_argument("--exclude", nargs="+", default=[], metavar="ID"); s.set_defaults(fn=cmd_export)
    s = sub.add_parser("revoke"); s.add_argument("title"); s.add_argument("--content"); s.set_defaults(fn=cmd_revoke)
    sub.add_parser("list").set_defaults(fn=cmd_list)
    sub.add_parser("check").set_defaults(fn=cmd_check)
    sub.add_parser("sign").set_defaults(fn=cmd_sign)
    args = p.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
