#!/usr/bin/env python3
"""Python 3.11+, peer.py — Mac/PC companion for the PeerShare LAN transfer protocol v1."""
import argparse
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import stat
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CHUNK = 4 * 1024 * 1024
MAX_MANIFEST = 8 * 1024 * 1024
MAX_ENTRIES = 20000
MAX_SIZE = 1 << 50

def safe_path(value):
    if not isinstance(value, str) or not value or len(value.encode()) > 1024:
        return False
    return all(part and part not in ('.', '..') and not part.startswith('.pmgr-')
               and len(part.encode()) <= 240 and not any(ord(c) < 32 or ord(c) == 127 or c == '\\' for c in part)
               for part in value.split('/')) and not value.startswith('/')

def digest_file(fd):
    os.lseek(fd, 0, os.SEEK_SET)
    digest = hashlib.sha256()
    while block := os.read(fd, 256 * 1024):
        digest.update(block)
    return digest.hexdigest()

def open_dir(path):
    path = os.path.abspath(path)
    fd = os.open('/', os.O_RDONLY | os.O_DIRECTORY)
    try:
        for part in Path(path).parts[1:]:
            new = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = new
        return fd
    except BaseException:
        os.close(fd)
        raise

def parent_fd(root, path, create=False):
    if not safe_path(path):
        raise ValueError('Unsafe relative path')
    parts = path.split('/')
    fd = os.dup(root)
    try:
        for part in parts[:-1]:
            if create:
                try: os.mkdir(part, 0o700, dir_fd=fd)
                except FileExistsError: pass
            new = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = new
        return fd, parts[-1]
    except BaseException:
        os.close(fd)
        raise

def write_all(fd, data):
    view = memoryview(data)
    while view:
        count = os.write(fd, view)
        if count <= 0: raise OSError('Write failed')
        view = view[count:]

def parse_manifest(body):
    manifest = json.loads(body)
    if manifest.get('protocol') != 1 or manifest.get('chunk_size') != CHUNK or not re.fullmatch('[0-9a-f]{32}', manifest.get('id', '')):
        raise ValueError('Unsupported transfer manifest')
    entries = manifest.get('entries')
    if not isinstance(entries, list) or not 0 < len(entries) <= MAX_ENTRIES:
        raise ValueError('Invalid entries')
    names, files, total = set(), set(), 0
    for entry in entries:
        path, size, directory = entry.get('path'), entry.get('size'), entry.get('dir')
        if not safe_path(path) or type(size) is not int or not 0 <= size <= MAX_SIZE or type(directory) is not bool:
            raise ValueError('Invalid entry')
        folded = path.lower()
        if folded in names: raise ValueError('Duplicate or case-colliding path')
        names.add(folded)
        if directory:
            if size: raise ValueError('Invalid directory size')
        else:
            if not re.fullmatch('[0-9a-f]{64}', entry.get('sha256', '')): raise ValueError('Invalid SHA-256')
            files.add(folded)
        total += size
    if total != manifest.get('total') or total > MAX_SIZE: raise ValueError('Invalid total')
    for path in names:
        parts = path.split('/')
        if any('/'.join(parts[:i]) in files for i in range(1, len(parts))): raise ValueError('Overlapping paths')
    return manifest

class Share:
    def __init__(self, source):
        path = Path(os.path.abspath(source))
        self.root = open_dir(path.parent)
        self.code = secrets.token_hex(16)
        self.expires = time.monotonic() + 24 * 3600
        self.entries, self.stats = [], []
        try:
            self.walk(self.root, path.name, path.name, 0)
            self.manifest = json.dumps({'protocol': 1, 'id': secrets.token_hex(16), 'chunk_size': CHUNK,
                'total': sum(e['size'] for e in self.entries), 'entries': self.entries}, ensure_ascii=False, separators=(',', ':')).encode()
            if len(self.manifest) > MAX_MANIFEST: raise ValueError('Manifest too large')
            parse_manifest(self.manifest)
        except BaseException:
            os.close(self.root)
            raise

    def walk(self, parent, name, relative, depth):
        if depth >= 64 or len(self.entries) >= MAX_ENTRIES or not safe_path(relative): raise ValueError('Unsupported selection')
        st = os.stat(name, dir_fd=parent, follow_symlinks=False)
        if not (stat.S_ISDIR(st.st_mode) or stat.S_ISREG(st.st_mode)): raise ValueError('Symlinks and special files are not shared')
        directory = stat.S_ISDIR(st.st_mode)
        fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | (os.O_DIRECTORY if directory else 0), dir_fd=parent)
        try:
            before = os.fstat(fd)
            digest = '' if directory else digest_file(fd)
            after = os.fstat(fd)
            if before.st_size != after.st_size or before.st_mtime_ns != after.st_mtime_ns: raise ValueError('Source changed while hashing')
            self.entries.append({'path': relative, 'dir': directory, 'size': 0 if directory else after.st_size, 'sha256': digest})
            self.stats.append(after)
            if directory:
                for child in sorted(os.listdir(fd)): self.walk(fd, child, relative + '/' + child, depth + 1)
        finally: os.close(fd)

    def chunk(self, index, offset):
        if not 0 <= index < len(self.entries): raise ValueError('Invalid index')
        entry = self.entries[index]
        if entry['dir'] or not 0 <= offset < entry['size']: raise ValueError('Invalid offset')
        parent, leaf = parent_fd(self.root, entry['path'])
        try: fd = os.open(leaf, os.O_RDONLY | os.O_NOFOLLOW, dir_fd=parent)
        finally: os.close(parent)
        try:
            st = os.fstat(fd)
            if not stat.S_ISREG(st.st_mode) or st.st_size != entry['size'] or st.st_mtime_ns != self.stats[index].st_mtime_ns:
                raise ValueError('Source changed; create another share')
            wanted = min(CHUNK, entry['size'] - offset)
            data = os.pread(fd, wanted, offset)
            if len(data) != wanted: raise ValueError('Source read failed')
            return data
        finally: os.close(fd)

    def close(self): os.close(self.root)

class ShareServer(ThreadingHTTPServer):
    daemon_threads = True
    def __init__(self, address, share):
        self.share = share
        self.slots = threading.BoundedSemaphore(4)
        super().__init__(address, Handler)

class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *_): pass  # Never print pairing codes in query strings.
    def reply(self, status, body, mime='application/json'):
        self.send_response(status)
        self.send_header('Content-Type', mime)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(body)
    def do_GET(self):
        try:
            parsed = urllib.parse.urlsplit(self.path)
            args = urllib.parse.parse_qs(parsed.query)
            share = self.server.share
            code = args.get('code', [''])[0]
            if time.monotonic() >= share.expires or not secrets.compare_digest(code, share.code):
                return self.reply(403, b'{"error":"Share unavailable"}')
            if not self.server.slots.acquire(blocking=False): return self.reply(503, b'{"error":"Busy"}')
            try:
                if parsed.path == '/api/peer/manifest': return self.reply(200, share.manifest)
                if parsed.path == '/api/peer/chunk':
                    data = share.chunk(int(args.get('index', ['-1'])[0]), int(args.get('offset', ['-1'])[0]))
                    return self.reply(200, data, 'application/octet-stream')
                self.reply(404, b'{"error":"Unknown route"}')
            finally: self.server.slots.release()
        except (BrokenPipeError, ConnectionResetError): pass
        except (ValueError, OSError) as error:
            self.reply(409, json.dumps({'error': str(error)}).encode())

class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs): return None

def fetch(base, route, limit):
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    for attempt in range(3):
        try:
            with opener.open(base + route, timeout=30) as response:
                if response.status != 200: raise ValueError('Unexpected peer response')
                data = response.read(limit + 1)
                if len(data) > limit: raise ValueError('Peer response too large')
                return data
        except urllib.error.HTTPError as error:
            error.close()
            if error.code != 503 or attempt == 2: raise
        except (OSError, urllib.error.URLError):
            if attempt == 2: raise
        time.sleep(1)

def receive(host, port, code, folder):
    address = ipaddress.IPv4Address(host)
    if not (address in ipaddress.ip_network('10.0.0.0/8') or address in ipaddress.ip_network('172.16.0.0/12') or address in ipaddress.ip_network('192.168.0.0/16') or address.is_loopback):
        raise ValueError('Use a local-network address')
    if not 1 <= port <= 65535 or not re.fullmatch('[0-9a-f]{32}', code): raise ValueError('Invalid port or pairing code')
    base = f'http://{host}:{port}'
    manifest_bytes = fetch(base, '/api/peer/manifest?code=' + code, MAX_MANIFEST)
    manifest = parse_manifest(manifest_bytes)
    parent = open_dir(folder)
    name = 'Prospero-' + manifest['id']
    try:
        try: os.mkdir(name, 0o700, dir_fd=parent); created = True
        except FileExistsError: created = False
        root = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
    finally: os.close(parent)
    done = 0
    try:
        flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL if created else os.O_RDONLY
        marker = os.open('.pmgr-manifest.json', flags | os.O_NOFOLLOW, 0o600, dir_fd=root)
        try:
            if created: write_all(marker, manifest_bytes); os.fsync(marker)
            elif os.read(marker, MAX_MANIFEST + 1) != manifest_bytes: raise ValueError('Existing destination belongs to another transfer')
        finally: os.close(marker)
        for index, entry in enumerate(manifest['entries']):
            p, leaf = parent_fd(root, entry['path'], True)
            try:
                if entry['dir']:
                    try: os.mkdir(leaf, 0o700, dir_fd=p)
                    except FileExistsError: pass
                    child = os.open(leaf, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=p); os.close(child)
                    continue
                try: final = os.open(leaf, os.O_RDONLY | os.O_NOFOLLOW, dir_fd=p)
                except FileNotFoundError: final = None
                if final is not None:
                    try:
                        st = os.fstat(final)
                        if not stat.S_ISREG(st.st_mode) or st.st_size != entry['size'] or digest_file(final) != entry['sha256']:
                            raise ValueError('Existing file differs; not overwritten')
                    finally: os.close(final)
                    done += entry['size']
                    continue
                partial = '.pmgr-part-' + str(index)
                fd = os.open(partial, os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600, dir_fd=root)
                try:
                    st = os.fstat(fd)
                    if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1 or st.st_size > entry['size']: raise ValueError('Invalid partial file')
                    offset = st.st_size
                    free = os.fstatvfs(root)
                    if free.f_bavail * free.f_frsize < entry['size'] - offset: raise ValueError('Not enough free space')
                    os.lseek(fd, offset, os.SEEK_SET)
                    done += offset
                    while offset < entry['size']:
                        data = fetch(base, f'/api/peer/chunk?code={code}&index={index}&offset={offset}', CHUNK)
                        if len(data) != min(CHUNK, entry['size'] - offset): raise ValueError('Incomplete chunk')
                        write_all(fd, data); offset += len(data); done += len(data)
                        print(f'{done}/{manifest["total"]} bytes · {entry["path"]}', flush=True)
                    os.fsync(fd)
                    if digest_file(fd) != entry['sha256']:
                        os.ftruncate(fd, 0)
                        raise ValueError('SHA-256 mismatch; partial reset, rerun to retry')
                    try: os.stat(leaf, dir_fd=p, follow_symlinks=False)
                    except FileNotFoundError: pass
                    else: raise ValueError('Destination appeared; not overwritten')
                    os.rename(partial, leaf, src_dir_fd=root, dst_dir_fd=p)
                finally: os.close(fd)
            finally: os.close(p)
    finally: os.close(root)
    print('Verified:', Path(folder) / name, flush=True)
    return Path(folder) / name

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    share_parser = sub.add_parser('share', help='Share a file/folder for a PS5 to receive')
    share_parser.add_argument('path', type=Path)
    share_parser.add_argument('--bind', default='0.0.0.0')
    share_parser.add_argument('--port', type=int, default=7071)
    receive_parser = sub.add_parser('receive', help='Receive from a PS5; rerun the same command to resume')
    receive_parser.add_argument('host')
    receive_parser.add_argument('code')
    receive_parser.add_argument('folder', type=Path)
    receive_parser.add_argument('--port', type=int, default=7173)
    args = parser.parse_args()
    try:
        if args.command == 'receive': receive(args.host, args.port, args.code.replace('-', '').lower(), args.folder)
        else:
            print('Preparing checksums…', flush=True)
            share = Share(args.path)
            try:
                with ShareServer((args.bind, args.port), share) as server:
                    print(f'Port: {server.server_port}\nCode: {share.code}\nUse this Mac’s LAN IP on the PS5. Ctrl+C stops sharing.', flush=True)
                    server.serve_forever()
            finally: share.close()
    except KeyboardInterrupt: print('\nStopped. Partial files are kept for resume.')
    except (OSError, ValueError, urllib.error.URLError) as error: parser.exit(1, str(error) + '\n')

if __name__ == '__main__': main()
