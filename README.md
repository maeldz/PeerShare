# PeerShare

Direct transfer of games and homebrew between PS5 consoles, on the local network or over the internet through a tracker. It started as the "Between devices" tab of ProsperoMgr and is now a separate project with its own ELF and a native fullscreen app.

Only copy content between consoles that you have the right to copy.

## Build

```sh
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk LLVM_CONFIG=/path/to/llvm-config
make
```

Output: `build/PeerShare.elf`.

- `MODERATOR_KEYS`: public keys of the moderators the console trusts (see [catalog/README.md](catalog/README.md)). `make MODERATOR_KEYS=` builds without moderation, with the allowlist only.
- `CATALOG_URL`: where the signed lists come from (default: `catalog/signed/` in this repository on GitHub).
- `TRACKER_URL`: tracker for peers on other networks.

Changing `MODERATOR_KEYS` or `CATALOG_URL` needs a rebuild of `peer_transfer.o` (`make clean`).

The app's home screen images (`app/sce_sys/pic0.dds`, `pic1.dds`) are generated: `python3 app/art/make_home_art.py` (needs `rsvg-convert`, numpy and Pillow).

## Usage

1. Send the ELF to elfldr (port 9021), as with ProsperoMgr. It replaces the running instance.
2. Open `http://<ps5-ip>:7173/` in a browser on a computer on the same network.
3. On the PS5 that has the files: type the path of the folder or file and click **Share**. Note the code.
4. On the receiving PS5: enter the other PS5's address, the port (7173), the code and the destination folder. The destination folder must exist.

The native app (below) does all of this with the controller and without codes, through the catalog.

## Home screen tile

On first run, PeerShare writes `/data/homebrew/PeerShare.exfat` if the `PSHR00001` app is not installed. ShadowMount+ mounts that image and adds the PeerShare tile, which opens `http://127.0.0.1:7173/` in the browser. It is a shortcut app (`applicationCategoryType` 65536, `deeplinkUri`), like ProsperoMgr's tile, so its `eboot.bin` is only a placeholder.

Sources in `tools/tile/`: `sce_sys/param.json`, `sce_sys/icon0.png`, `make-tile.sh` (Linux, root, builds the image) and `gen_tile_image.py` (embeds the image in `source/backend/src/bundled_tile_image.cpp`).

The old tile is only installed by builds with `-DPEERSHARE_WEB_TILE`.

## Native app (PPSA99173)

`app/` is the PeerShare interface as a fullscreen app driven by the controller. It is built with [PS5 React](https://github.com/JVK3R/ps5-react), the framework behind Jobee'sLair, and is therefore GPL-3.0-or-later, with the attribution term "PS5 React — created by half144 and PS5 React contributors". The Exo 2 font is OFL (`app/notices/`).

- Tabs:
  - **Explore**: cover grid, search by name or ID, and a title sheet with the version picker and the Download button. Titles this console already has are listed but marked as installed.
  - **Downloads**: the current download with speed, time left and its sources, pause, resume and cancel (press twice; deletes the partial files), the queue and the history.
  - **This PS5**: what this console shares.
- Languages: English and Portuguese (Brazil), the same scheme as ProsperoMgr's frontend. The flag button at the right of the header opens the list; the choice is saved in the app's data folder, and the first launch follows the console's system language. Texts live in `app/locales/` (`en-US.json` is the canonical key set); `node app/scripts/check-locales.mjs` checks that every locale has the same keys and placeholders.
- The payload downloads, not the app. Closing the app or starting a game interrupts nothing, and the queue (`/data/PeerShare/queue.json`) carries on by itself, even after the payload restarts.
- On start, the app looks for the service on `127.0.0.1:7173`. If it is not running, it sends the bundled `payload/PeerShare.elf` to elfldr (port 9021).
- Covers are each title's `icon0.png`, served by `GET /api/peer/catalog/icon?title=` on the source console. The route uses `/user/appmeta/<ID>/` or reads it from inside the image or folder.
- Build: `make` (payload), `cp build/PeerShare.elf app/payload/`, `python3 app/art/make_home_art.py`, then in `deps/ps5-react`: `python3 tools/cli.py build --app-dir <PeerShare>/app`. The result in `dist/PPSA99173` becomes an exFAT image in `/data/homebrew`.
- ShadowMount+ copies `icon0`, `pic0` and `pic1` to `/user/appmeta/PPSA99173/` only when it first registers the app. To change the art, delete the app on the PS5 and copy the new image again.

## Updating

A new PeerShare asks the running one to exit (`POST /api/peer/quit` on 127.0.0.1) before opening the port. Versions older than that route cannot be replaced this way: restart the PS5 before sending the ELF.

## Catalog

Every PS5 running PeerShare automatically serves the titles approved in the [moderated catalog](catalog/README.md) (and, if present, on its own allowlist). Other consoles see those titles in the app and pick what to download. No code needed.

- ShadowMount+ identifies the titles (API on `127.0.0.1:10101`, `POST /api/v1/games`), so any format it knows is included: `.exfat`, `.ffpkg`, `.ffpfs` and `.ffpfsc` images, folders with `sce_sys/param.json`, and installed packages (`/user/app/<ID>/app.pkg`). If ShadowMount+ does not answer, PeerShare scans `/data/homebrew` itself for `.exfat` images, `.pkg` packages and title folders.
- Each title shows its version and size. Different versions or sizes of the same ID are separate choices in the version picker.
- Discovery: PeerShare probes port 7173 on every address of the local subnet (at most the /24), then asks the tracker for peers on other networks. Addresses can also be entered in the web page.
- Titles this console already has (known to ShadowMount+, in `/data/homebrew` or installed in `/user/app`) are listed, marked as installed, and cannot be downloaded again.
- Several consoles serving exactly the same files share the download: chunks come from all of them, and a source that fails is dropped.
- The sender computes each file's SHA-256 the first time. Hashes are kept in `/data/PeerShare/hash-cache.tsv`, so a large image is read in full only once. The receiver verifies every file before using it.
- Destination: images and folders go to `/data/homebrew`, where ShadowMount+ mounts and installs them. Packages go to `/data/PeerShare/packages/<ID>.pkg` and PeerShare asks ShadowMount+ to install them (`POST /api/v1/packages/install`).
- Nothing is overwritten: if the destination exists, the download is refused before it starts.

### Moderated catalog

With `MODERATOR_KEYS` in the build (the default), only titles a moderator approved are listed, served and accepted: same ID, same size and exactly the same files. The receiver compares the files with the approval before writing anything, so a fake game under an approved ID is refused. The signed lists come from this repository (`CATALOG_URL`), are kept in `/data/PeerShare/catalogs/`, and are refreshed on every search and every 10 minutes. How to propose, approve and moderate: [catalog/README.md](catalog/README.md).

### Peers on other networks (tracker)

Outside the LAN, discovery uses a tracker. Its URL is built in: `make TRACKER_URL=http://host:7173`; the current default is the test server. `make TRACKER_URL=` makes a LAN-only build.

- When searching, the PS5 calls `GET <tracker>/api/tracker/peers` and probes those hosts like LAN ones. Only unicast public or LAN IPv4 addresses are accepted, at most 16.
- The PS5 does not announce itself: behind CGNAT nobody outside could download from it.
- The tracker and internet peers run the Linux build (`tools/linux/build.sh`, which produces `build/peershare-linux`): the same engine, routes and page as on the PS5.
  - `PEERSHARE_TRACKER=1` turns on the tracker.
  - `PEERSHARE_PUBLIC_HOST` lists the machine itself.
  - `PEERSHARE_TRACKER_URL` announces the peer to a tracker elsewhere every 2 minutes.
  - `PEERSHARE_MODERATOR_KEYS` and `PEERSHARE_CATALOG_URL` match `MODERATOR_KEYS` and `CATALOG_URL`.
  - The tracker records the announcement's source IP, never a reported one, and each entry expires after 10 minutes.
  - State and titles live in `/data/PeerShare` and `/data/homebrew`, as on the console.

## Title allowlist

With moderation, `/data/PeerShare/allowlist.txt` is optional: if present, it narrows this console's catalog further. Without moderation (`make MODERATOR_KEYS=`), only titles whose ID is in it are served and received, and a title must be on both consoles' lists.

Format: one title ID per line (4 letters and 5 digits, as ShadowMount+ requires), optionally followed by a space and a label. Lines starting with `#` are comments. Lowercase letters are accepted.

```text
# my homebrew
PPSA99471  Jobee'sLair
PPSA00003  PeerShare Fake 3
```

Rules:

- Sender: sends only permitted titles. A title is an image, a package, or a folder with `sce_sys/param.json` (or `param.sfo`); a folder goes whole. Loose files that are not titles, and titles not permitted, are skipped and counted in `skipped`. If nothing is permitted, sharing fails.
- Receiver: refuses the whole transfer if the manifest carries a title that is not permitted, or a file that belongs to no title. Nothing is created on disk.
- ID proof: the receiver checks that each received file identifies as the title the manifest announces. For `.exfat` it reads the `param.json` inside the image, for `.pkg` the header's content ID, for folders `param.json`/`param.sfo`. UFS/PFS images (`.ffpkg`, `.ffpfs`, `.ffpfsc`) can only be read mounted: ShadowMount+ checks their ID when it mounts them.
- The ID is declared by the file itself. The allowlist alone cannot stop someone from labelling other content with a listed ID; the moderated catalog does.
- Without moderation, an empty list or an invalid line refuses sharing and receiving with an error message.
- The list is read on every operation. No restart needed.

## API

| Method | Route | Use |
| --- | --- | --- |
| GET | `/api/peer/status` | Share, download, queue, history and moderation state |
| POST | `/api/peer/share` | `{"path": "..."}` starts sharing |
| POST | `/api/peer/share/stop` | Stops sharing |
| POST | `/api/peer/receive` | `{"host", "port", "code", "folder"}` starts receiving |
| POST | `/api/peer/control` | `{"action": "pause"}`, `"resume"` or `"cancel"` |
| GET | `/api/peer/manifest?code=` | Used by the receiver |
| GET | `/api/peer/chunk?code=&index=&offset=` | Used by the receiver |
| POST | `/api/peer/quit` | Stops this PeerShare (called by a new version on start) |
| GET | `/api/peer/catalog` | Titles this console serves (no code). `?all=1` from the LAN also lists unapproved ones, to propose them |
| GET | `/api/peer/catalog/manifest?title=` | 202 while hashing, then the manifest (`&all=1` from the LAN: unapproved titles too) |
| GET | `/api/peer/catalog/chunk?title=&index=&offset=` | Used by the receiver |
| GET | `/api/peer/catalog/icon?title=` | The title's `icon0.png` |
| POST | `/api/peer/discover` | `{"hosts": [...]}` finds other consoles and lists what can be downloaded |
| POST | `/api/peer/download` | `{"host", "port", "title", "hosts"}` downloads and installs a title (`hosts`: extra sources) |
| POST | `/api/peer/queue/remove` | `{"title"}` removes a title from the queue |
| POST | `/api/peer/history/clear` | Clears the download history |

## Limits

- Experimental. Transfers are not encrypted; integrity comes from SHA-256 and the signed catalog.
- IPv4 only. Consoles behind CGNAT can download from internet peers but cannot be reached from outside.
- One manual share and one download at a time; more downloads wait in the queue. The catalog serves many titles at once.
- The catalog is open to any device on the local network, without a code.
- Patches and DLC of installed packages do not travel with `app.pkg`.
- Manual sharing takes typed paths; there is no file picker.

## Layout

- `source/backend/src/peer_transfer.cpp`, `peer_routes.cpp`: transfer engine and routes.
- `source/backend/src/moderation.cpp`: verification of the signed lists (Ed25519, Monocypher in `source/third_party/`).
- `source/backend/src/path_guard.cpp`: path rules taken from ProsperoMgr (kernel paths refused, free space check).
- `source/backend/src/file_jobs_stubs.cpp`: upload and read hooks the HTTP server calls. They always report idle and refuse uploads, because PeerShare registers no upload routes.
- `source/backend/src/ui_page.cpp`: single page embedded in the ELF.
- `app/`: the native app.
- `catalog/`: the moderated catalog. `tools/moderator/peershare_mod.py`: propose, sign and publish.
- `tools/linux/`: Linux build (tracker and internet peers).
- `tools/peer/peer.py`: command-line client for macOS (share and receive).
- `tests/`: native engine and protocol tests. `test_peer_transfer.sh` uses `/tmp` (mktemp) and needs Python's `cryptography`.

## License

GPL-3.0-or-later ([LICENSE](LICENSE)). Third-party credits and licenses in [NOTICE](NOTICE).
