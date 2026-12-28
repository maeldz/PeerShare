#!/usr/bin/env python3
"""Test helper: signs a catalog list with the catalog tool's own code, so the native test checks
that what peershare_catalog.py computes is what the console accepts.

  catalog_sign.py SEED_HEX SEQ OUT [--approve-doc DOC TITLE VERSION NAME]
                 [--approve CONTENT SIZE TITLE VERSION NAME] [--fake TITLE SIZE]
--approve-doc approves a pieces document by the content and size the tool computes from it;
--approve takes them as given (a PS5 package). Prints the public key.
"""
import hashlib
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "catalog"))
from peershare_catalog import content_from_doc, parse_pieces_doc  # noqa: E402
from cryptography.hazmat.primitives import serialization  # noqa: E402
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey  # noqa: E402

seed, seq, out, rest = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4:]
key = Ed25519PrivateKey.from_private_bytes(bytes.fromhex(seed))
titles = []
while rest:
    if rest[0] == "--approve-doc":
        path, title, version, name = rest[1:5]
        doc = json.loads(Path(path).read_text())
        assert not parse_pieces_doc(doc), parse_pieces_doc(doc)
        content, size = content_from_doc(doc)
        titles.append({"title": title, "version": version, "size": size, "content": content, "name": name})
        rest = rest[5:]
    elif rest[0] == "--approve":
        content, size, title, version, name = rest[1:6]
        titles.append({"title": title, "version": version, "size": int(size), "content": content, "name": name})
        rest = rest[6:]
    elif rest[0] == "--fake":
        titles.append({"title": rest[1], "version": "", "size": int(rest[2]),
                       "content": hashlib.sha256(b"fake").hexdigest(), "name": "Fake"})
        rest = rest[3:]
    else:
        sys.exit(f"unknown {rest[0]}")
payload = json.dumps({"format": 1, "seq": seq, "titles": titles}, ensure_ascii=True, separators=(",", ":"))
envelope = {"payload": payload, "key": key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex(),
            "sig": key.sign(payload.encode()).hex()}
Path(out).write_text(json.dumps(envelope))
print(envelope["key"])
