#!/usr/bin/env python3
"""Test helper: signs a moderator list with the moderator tool's own code, so the native test checks
that what peershare_mod.py computes and signs is what the console accepts.

  moderation_sign.py SEED_HEX SEQ OUT [--approve MANIFEST TITLE VERSION NAME] [--fake TITLE SIZE]
Prints the public key.
"""
import hashlib
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "moderator"))
from peershare_mod import title_contents  # noqa: E402
from cryptography.hazmat.primitives import serialization  # noqa: E402
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey  # noqa: E402

seed, seq, out, rest = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4:]
key = Ed25519PrivateKey.from_private_bytes(bytes.fromhex(seed))
titles = []
while rest:
    if rest[0] == "--approve":
        manifest, title, version, name = rest[1:5]
        entries = json.loads(Path(manifest).read_text())["entries"]
        for c in title_contents(entries):
            if c["title"] == title:
                titles.append({"title": title, "version": version, "size": c["size"], "content": c["content"], "name": name})
        rest = rest[5:]
    elif rest[0] == "--fake":
        titles.append({"title": rest[1], "version": "", "size": int(rest[2]),
                       "content": hashlib.sha256(b"fake").hexdigest(), "name": "Fake"})
        rest = rest[3:]
    else:
        sys.exit(f"unknown {rest[0]}")
payload = json.dumps({"format": 1, "moderator": "test", "seq": seq, "titles": titles}, ensure_ascii=True, separators=(",", ":"))
envelope = {"payload": payload, "key": key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex(),
            "sig": key.sign(payload.encode()).hex()}
Path(out).write_text(json.dumps(envelope))
print(envelope["key"])
