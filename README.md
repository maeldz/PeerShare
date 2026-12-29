<p align="center"><img src="app/sce_sys/icon0.png" alt="PeerShare" width="160"></p>

# PeerShare

Direct transfer of games and homebrew between PS5 consoles over the internet, found through a tracker. It has its own ELF payload and a native fullscreen app.

Only copy content between consoles that you have the right to copy.

## Screenshots

| Explore | Title |
| --- | --- |
| <img src="docs/screenshots/explore.png" alt="Explore: every title in the catalog, with seeds and peers"> | <img src="docs/screenshots/title.png" alt="A title's sheet: ID, format, size, version and seeds"> |
| **Downloads** | **This PS5** |
| <img src="docs/screenshots/downloads.png" alt="Downloads: the current download, the queue and the history"> | <img src="docs/screenshots/library.png" alt="This PS5: the titles this console shares with others"> |

## Install

Needs a PS5 with kstuff and ShadowMount+.

1. Download `PeerShareApp.exfat` from the [latest release](https://github.com/maeldz/PeerShare/releases/latest).
2. Copy it to `/data/homebrew/` on the console. ShadowMount+ mounts it and adds the PeerShare tile to the home screen.
3. Open PeerShare. If the payload is not running, the app starts the copy it carries.

`PeerShare.elf` in the release is the payload alone, to send to elfldr (port 9021) without the app.

## Build

```sh
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk LLVM_CONFIG=/path/to/llvm-config
make
```

Output: `build/PeerShare.elf`.

- `CATALOG_KEY`: public key of the [catalog](catalog/README.md) signing workflow; consoles accept only catalogs it signed. Without it, nothing is shared.
- `CATALOG_URL`: the catalog folder the signed list (`signed/<key>.json`) and the piece lists (`pieces/<content>.json`) come from (default: `catalog/` in this repository on GitHub).
- `TRACKER_URL`: tracker for peers on other networks.

Changing `CATALOG_KEY` or `CATALOG_URL` needs a rebuild of `peer_transfer.o` (`make clean`).

The app's home screen images (`app/sce_sys/pic0.dds`, `pic1.dds`) are generated: `python3 app/art/make_home_art.py` (needs `rsvg-convert`, numpy and Pillow).

## Usage

1. Send the ELF to elfldr (port 9021). It replaces the running instance.
2. Open `http://<ps5-ip>:7173/` in a browser on a computer that can reach the console.
3. On the PS5 that has the files: type the path of the folder or file and click **Share**. Note the code.
4. On the receiving PS5: enter the other PS5's address, the port (7173), the code and the destination folder. The destination folder must exist.

The native app (below) does all of this with the controller and without codes, through the catalog.

## Home screen tile

On first run, PeerShare writes `/data/homebrew/PeerShare.exfat` if the `PSHR00001` app is not installed. ShadowMount+ mounts that image and adds the PeerShare tile, which opens `http://127.0.0.1:7173/` in the browser. It is a shortcut app (`applicationCategoryType` 65536, `deeplinkUri`), so its `eboot.bin` is only a placeholder.

Sources in `tools/tile/`: `sce_sys/param.json`, `sce_sys/icon0.png`, `make-tile.sh` (Linux, root, builds the image) and `gen_tile_image.py` (embeds the image in `source/backend/src/bundled_tile_image.cpp`).

The old tile is only installed by builds with `-DPEERSHARE_WEB_TILE`.

## Native app (PPSA99173)

`app/` is the PeerShare interface as a fullscreen app driven by the controller. It is built with [PS5 React](https://github.com/JVK3R/ps5-react), and is therefore GPL-3.0-or-later, with the attribution term "PS5 React — created by half144 and PS5 React contributors". The Exo 2 font is OFL (`app/notices/`).

- Tabs:
  - **Explore**: cover grid, search by name or ID, and a title sheet with the version picker and the Download button. Titles this console already has are listed but marked as installed.
  - **Downloads**: the current download with speed, time left and its sources, pause, resume and cancel (press twice; deletes the partial files), the queue and the history.
  - **This PS5**: what this console shares.
- Languages: English and Portuguese (Brazil). The flag button at the right of the header opens the list; the choice is saved in the app's data folder, and the first launch follows the console's system language. Texts live in `app/locales/` (`en-US.json` is the canonical key set); `node app/scripts/check-locales.mjs` checks that every locale has the same keys and placeholders.
- The payload downloads, not the app. Closing the app or starting a game interrupts nothing, and the queue (`/data/PeerShare/queue.json`) carries on by itself, even after the payload restarts.
- On start, the app looks for the service on `127.0.0.1:7173`. If it is not running, it sends the bundled `payload/PeerShare.elf` to elfldr (port 9021).
- Covers are each title's `icon0.png`, served by `GET /api/peer/catalog/icon?title=` on the source console. The route uses `/user/appmeta/<ID>/` or reads it from inside the image or folder.
- Build: `make` (payload), `cp build/PeerShare.elf app/payload/`, `python3 app/art/make_home_art.py`, then in `deps/ps5-react`: `python3 tools/cli.py build --app-dir <PeerShare>/app`. The result in `dist/PPSA99173` becomes an exFAT image in `/data/homebrew`.
- ShadowMount+ copies `icon0`, `pic0` and `pic1` to `/user/appmeta/PPSA99173/` only when it first registers the app. To change the art, delete the app on the PS5 and copy the new image again.

## Updating

A new PeerShare asks the running one to exit (`POST /api/peer/quit` on 127.0.0.1) before opening the port. Versions older than that route cannot be replaced this way: restart the PS5 before sending the ELF.

## Catalog

Every PS5 running PeerShare automatically serves the titles in the [catalog](catalog/README.md). Other consoles see those titles in the app and pick what to download. No code needed.

- ShadowMount+ identifies the titles (API on `127.0.0.1:10101`, `POST /api/v1/games`), so any format it knows is included: `.exfat`, `.ffpkg`, `.ffpfs` and `.ffpfsc` images, folders with `sce_sys/param.json`, and installed packages (`/user/app/<ID>/app.pkg`). If ShadowMount+ does not answer, PeerShare scans `/data/homebrew` itself for `.exfat` images, `.pkg` packages and title folders.
- Each title shows its version and size. Different versions or sizes of the same ID are separate choices in the version picker.
- Discovery: PeerShare asks the tracker for peers. Addresses can also be entered in the web page.
- Titles this console already has (known to ShadowMount+, in `/data/homebrew` or installed in `/user/app`) are listed, marked as installed, and cannot be downloaded again.
- Several consoles serving exactly the same files share the download: chunks come from all of them, and a source that fails is dropped.
- Nobody hashes a title before sending or downloading it. The receiver checks every chunk against the catalog as it arrives (see [Verification](#verification)), so a download starts at once and a bad chunk is caught before it is written.
- Destination: images and folders go to `/data/homebrew`, where ShadowMount+ mounts and installs them. Packages go to `/data/PeerShare/packages/<ID>.pkg` and PeerShare asks ShadowMount+ to install them (`POST /api/v1/packages/install`).
- Nothing is overwritten: if the destination exists, the download is refused before it starts.

### Catalog

With `CATALOG_KEY` in the build (the default), only titles in the catalog are listed, served and accepted: same ID, same size and exactly the same files. The receiver compares the files with the catalog entry before writing anything, so a fake game under a listed ID is refused. The catalog is `catalog/titles.json` in this repository: a merged pull request is all it takes, since a GitHub Actions workflow signs it on `main`. Consoles fetch the signed copy (`CATALOG_URL`), keep it in `/data/PeerShare/catalogs/`, and refresh it on every search and every 10 minutes. How to add a title: [catalog/README.md](catalog/README.md).

### Verification

A catalog entry's `content` pins the exact bytes of a title in one of two ways:

- PS5 packages (`.pkg` with the `FIH` header): the SHA-256 of the 64 KiB header and the container at the end of the file (about 0.1% of it). The container already holds the SHA3-256 of every 64 KiB block of the image. The receiver fetches the header and container first (kept in `/data/PeerShare/verify/`), checks them against the entry, then checks each block as it arrives. Proposing a PS5 package reads only that part: seconds, even for 200 GB.
- Anything else (images, folders, PS4 packages): each file is cut into 4 MiB pieces and the catalog keeps the SHA-256 of every piece in `catalog/pieces/<content>.json`. The receiver downloads that list (kept in `/data/PeerShare/pieces/`) and checks each piece as it arrives. Proposing reads the title once, with several threads, on the proposer's console only.

### Tracker

Discovery uses a tracker. Its URL is built in: `make TRACKER_URL=http://host`; the default is `http://peershare.belias.com.br`. It is plain HTTP because the console's TLS stack does not accept that domain's certificate chain (ISRG Root X2); the list only names peers, and every chunk is still checked against the signed catalog.

- When searching, the PS5 calls `GET <tracker>/api/tracker/peers` and probes those hosts. Only unicast IPv4 addresses are accepted, at most 16.
- The PS5 does not announce itself: behind CGNAT nobody outside could download from it.
- The tracker and internet peers run the Linux build (`tools/linux/build.sh`, which produces `build/peershare-linux`): the same engine, routes and page as on the PS5.
  - `PEERSHARE_TRACKER=1` turns on the tracker.
  - `PEERSHARE_PUBLIC_HOST` lists the machine itself.
  - `PEERSHARE_TRACKER_URL` announces the peer to a tracker elsewhere every 2 minutes.
  - `PEERSHARE_CATALOG_KEY` and `PEERSHARE_CATALOG_URL` match `CATALOG_KEY` and `CATALOG_URL`.
  - The tracker records the announcement's source IP, never a reported one, and each entry expires after 10 minutes.
  - Behind a reverse proxy on the same machine: `PEERSHARE_BIND=127.0.0.1` listens on that machine only, and `PEERSHARE_PROXY=1` takes the announcer's address from the proxy's `X-Real-IP` header (trusted only on local connections). The proxy should publish only `GET /api/tracker/peers` and `POST /api/tracker/announce`.
  - State and titles live in `/data/PeerShare` and `/data/homebrew`, as on the console.

## What is shared

- Sender: sends only titles the catalog lists. A title is an image, a package, or a folder with `sce_sys/param.json` (or `param.sfo`); a folder goes whole. Loose files that are not titles, and titles the catalog does not list, are skipped and counted in `skipped`. If nothing is left, sharing fails.
- Receiver: before writing anything, refuses the whole transfer if a title is not in the catalog with these files and sizes, or if a file belongs to no title. Then every chunk must match the catalog (piece digests or package block digests); a source that sends anything else is dropped.
- ID proof: the receiver also checks that each received file identifies as the title the manifest announces. For `.exfat` it reads the `param.json` inside the image, for `.pkg` the header's content ID, for folders `param.json`/`param.sfo`. UFS/PFS images (`.ffpkg`, `.ffpfs`, `.ffpfsc`) can only be read mounted: ShadowMount+ checks their ID when it mounts them.

## API

| Method | Route | Use |
| --- | --- | --- |
| GET | `/api/peer/status` | Share, download, queue, history and catalog state |
| POST | `/api/peer/share` | `{"path": "..."}` starts sharing |
| POST | `/api/peer/share/stop` | Stops sharing |
| POST | `/api/peer/receive` | `{"host", "port", "code", "folder"}` starts receiving |
| POST | `/api/peer/control` | `{"action": "pause"}`, `"resume"` or `"cancel"` |
| GET | `/api/peer/manifest?code=` | Used by the receiver |
| GET | `/api/peer/chunk?code=&index=&offset=` | Used by the receiver |
| POST | `/api/peer/quit` | Stops this PeerShare (called by a new version on start) |
| GET | `/api/peer/catalog` | Titles this console serves (no code). `?all=1` from a private address also lists titles not in the catalog, to propose them |
| GET | `/api/peer/catalog/manifest?title=` | The manifest (`&all=1` from a private address: titles not in the catalog too) |
| GET | `/api/peer/catalog/fingerprint?title=` | Private addresses only: 202 while it runs, then `{title, size, content, scheme}` for the catalog |
| GET | `/api/peer/catalog/pieces?title=` | Private addresses only: the piece list of the last fingerprint (`pieces` scheme) |
| GET | `/api/peer/catalog/chunk?title=&index=&offset=` | Used by the receiver |
| GET | `/api/peer/catalog/icon?title=` | The title's `icon0.png` |
| POST | `/api/peer/discover` | `{"hosts": [...]}` finds other consoles and lists what can be downloaded |
| POST | `/api/peer/download` | `{"host", "port", "title", "hosts"}` downloads and installs a title (`hosts`: extra sources) |
| POST | `/api/peer/queue/remove` | `{"title"}` removes a title from the queue |
| POST | `/api/peer/history/clear` | Clears the download history |

## Limits

- Experimental. Transfers are not encrypted; integrity comes from the signed catalog and the digests it pins.
- IPv4 only. Consoles behind CGNAT can download from internet peers but cannot be reached from outside.
- One manual share and one download at a time; more downloads wait in the queue. The catalog serves many titles at once.
- The catalog is open to anyone who reaches the console, without a code.
- Patches and DLC of installed packages do not travel with `app.pkg`.
- Manual sharing takes typed paths; there is no file picker.

## Layout

- `source/backend/src/peer_transfer.cpp`, `peer_routes.cpp`: transfer engine and routes.
- `source/backend/src/signed_catalog.cpp`: verification of the signed catalog (Ed25519, Monocypher in `source/third_party/`).
- `source/backend/src/content_scheme.cpp`, `digest.cpp`: the two content schemes (PS5 package digests, 4 MiB pieces), SHA-256 and SHA3-256.
- `source/backend/src/path_guard.cpp`: path rules (kernel paths refused, free space check).
- `source/backend/src/file_jobs_stubs.cpp`: upload and read hooks the HTTP server calls. They always report idle and refuse uploads, because PeerShare registers no upload routes.
- `source/backend/src/ui_page.cpp`: single page embedded in the ELF.
- `app/`: the native app.
- `catalog/`: the catalog. `tools/catalog/peershare_catalog.py`: propose, revoke, check and (in the workflow) sign. `.github/workflows/catalog.yml`: signs it on `main`.
- `tools/linux/`: Linux build (tracker and internet peers).
- `tools/peer/peer.py`: command-line share and receive between computers (transfer protocol 1; consoles speak protocol 2 and only take catalog titles, so it does not talk to them).
- `tests/`: native engine and protocol tests. `test_peer_transfer.sh` uses `/tmp` (mktemp) and needs Python's `cryptography`.

## License

GPL-3.0-or-later ([LICENSE](LICENSE)). Third-party credits and licenses in [NOTICE](NOTICE).
