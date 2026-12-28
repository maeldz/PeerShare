# Moderated catalog

Consoles only list and accept titles a moderator approved: same ID, same size and exactly the same files (each file's SHA-256). A fake game with the ID of an approved one is refused before a single byte is written.

- `titles.json`: the proposed and accepted list. Changed by pull request.
- `signed/<public key>.json`: a moderator's signed copy of the list (Ed25519). **This is what consoles read**, straight from this repository, and they accept it only if the signature matches one of the keys built into the payload (`MODERATOR_KEYS` in the `Makefile`).

Editing `titles.json` changes nothing on consoles until a moderator signs it. The PS5's HTTPS does not check certificates, so the signature is what proves a list came from a moderator, whoever delivered it.

## Proposing a title

You need a PS5 running PeerShare on the same network, and Python 3.

```sh
python3 tools/moderator/peershare_mod.py titles            # what the consoles on the network offer
python3 tools/moderator/peershare_mod.py propose PPSA01234 # computes the fingerprint and adds it to titles.json
git checkout -b propose-PPSA01234 && git commit -am "catalog: propose PPSA01234" && gh pr create
```

The console computes each file's SHA-256 the first time; large titles take a few minutes.

## Moderating

1. Check the game before accepting the pull request: that it runs, that it is what it claims to be, and that its fingerprint (`content`) matches your own copy (`propose` on your machine produces the same value).
2. After merging: `python3 tools/moderator/peershare_mod.py publish --push`. It signs `titles.json` as committed and writes `signed/<your key>.json`.
3. Consoles pick up the new list on their next search or within 10 minutes.

To remove a title: `revoke PPSA01234`, commit, then `publish --push`. Each moderator's newest list replaces the previous one, and an old list sent again is refused.

### Becoming a moderator

```sh
pip install cryptography
python3 tools/moderator/peershare_mod.py keygen YOUR-NICKNAME
```

The private key stays in `~/.config/peershare-moderator/` (mode 0600) and never goes into the repository. Open a pull request adding the printed public key to `MODERATOR_KEYS` in the `Makefile`. Consoles trust it from the next build on. Today one moderator's signature is enough for a title to count.
