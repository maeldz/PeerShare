# Catalog

Consoles only list and accept titles in this catalog: same ID, same size and exactly the same bytes. A fake game with the ID of a listed one is refused before a single bad byte is written.

- `titles.json`: the catalog. Changed by pull request; whatever is merged into `main` is what consoles get.
- `pieces/<content>.json`: the SHA-256 of every 4 MiB piece of a title, which receivers check each piece against. Written by `propose`; PS5 packages have none (their own block digests do the job).
- `signed/<key>.json`: `titles.json` signed (Ed25519) by the [catalog workflow](../.github/workflows/catalog.yml) each time it changes on `main`. **This is what consoles download**, and they accept it only if the signature matches the key built into the payload (`CATALOG_KEY` in the `Makefile`). Do not edit it by hand.

The signature is there because the PS5's HTTPS does not check certificates: without it, anyone between a console and GitHub (the same Wi-Fi, the ISP, a forged DNS answer) could hand the console a different catalog. The signing key lives only in the repository secret `CATALOG_SIGNING_KEY`, and pull requests never see it.

## Adding a title

You need a PS5 running PeerShare that this computer can reach at a private address, and Python 3.

```sh
python3 tools/catalog/peershare_catalog.py titles            # what the consoles on the network offer
python3 tools/catalog/peershare_catalog.py export -o all.json # every title ShadowMount+ loads, as catalog entries
python3 tools/catalog/peershare_catalog.py propose PPSA01234 # computes the fingerprint and adds it to titles.json
git checkout -b add-PPSA01234 && git add catalog && git commit -m "catalog: add PPSA01234" && gh pr create
```

For a PS5 package the console reads only its header and container: seconds. Anything else is read once on that console to make its piece list: a few minutes for a large title. Commit `titles.json` and the new file in `pieces/` together. The workflow checks every pull request (`peershare_catalog.py check`), including that each piece list matches its entry.

## Reviewing a pull request

Check the game before merging: that it runs, that it is what it claims to be, and that its fingerprint (`content`) matches your own copy (`propose` on your machine gives the same value). After the merge, the workflow signs the catalog and consoles pick it up on their next search or within 10 minutes.

To remove a title: `peershare_catalog.py revoke PPSA01234` (removes its piece list too), then a pull request. The newest signed list always replaces the previous one, and an old list sent again is refused.
