#!/usr/bin/env python3
# Python 3 — real loopback HTTP tests for the Mac companion, without a PS5.
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import tempfile
import threading
import unittest
import urllib.error
from unittest.mock import patch
spec = importlib.util.spec_from_file_location('peer', Path(__file__).resolve().parents[1] / 'tools/peer/peer.py')
peer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(peer)

class TransferTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='prospero-peer-', dir='/tmp')
        self.root = Path(self.temp.name).resolve()
        self.source = self.root / 'game'
        self.source.mkdir()
        (self.source / 'empty').mkdir()
        (self.source / 'zero').write_bytes(b'')
        self.large = bytes(range(256)) * 32769
        (self.source / 'test.pkg').write_bytes(self.large)
        (self.source / 'ação.txt').write_text('hello\n')
        self.dest = self.root / 'destination'
        self.dest.mkdir()
        self.share = peer.Share(self.source)
        self.server = peer.ShareServer(('127.0.0.1', 0), self.share)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.port = self.server.server_port
        self.base = f'http://127.0.0.1:{self.port}'

    def tearDown(self):
        self.server.shutdown(); self.server.server_close(); self.thread.join(); self.share.close(); self.temp.cleanup()

    def receive(self):
        with contextlib.redirect_stdout(io.StringIO()):
            return peer.receive('127.0.0.1', self.port, self.share.code, self.dest)

    def test_roundtrip_and_verified_skip(self):
        root = self.receive()
        self.assertEqual((root / 'game/test.pkg').read_bytes(), self.large)
        self.assertTrue((root / 'game/empty').is_dir())
        self.assertEqual((root / 'game/zero').stat().st_size, 0)
        self.assertEqual((root / 'game/ação.txt').read_text(), 'hello\n')
        with patch.object(self.share, 'chunk', side_effect=AssertionError('Complete file fetched again')):
            self.receive()

    def test_connection_drop_resumes_at_saved_offset(self):
        original = peer.fetch
        def drop(base, route, limit):
            if '/chunk?' in route and 'offset=4194304' in route: raise OSError('Simulated disconnect')
            return original(base, route, limit)
        with patch.object(peer, 'fetch', side_effect=drop), self.assertRaises(OSError): self.receive()
        offsets = []
        def record(index, offset):
            offsets.append(offset)
            return actual(index, offset)
        actual = self.share.chunk
        with patch.object(self.share, 'chunk', side_effect=record): root = self.receive()
        self.assertIn(peer.CHUNK, offsets)
        self.assertEqual((root / 'game/test.pkg').read_bytes(), self.large)

    def test_wrong_code_expired_source_changed(self):
        with self.assertRaises(urllib.error.HTTPError) as error:
            peer.fetch(self.base, '/api/peer/manifest?code=' + '0' * 32, peer.MAX_MANIFEST)
        self.assertEqual(error.exception.code, 403)
        (self.source / 'test.pkg').write_bytes(b'changed')
        with self.assertRaises(urllib.error.HTTPError) as error: self.receive()
        self.assertEqual(error.exception.code, 409)
        self.share.expires = 0
        with self.assertRaises(urllib.error.HTTPError): self.receive()

    def test_hash_corruption_resets_and_retries(self):
        original = self.share.chunk
        corrupt_once = [True]
        def corrupt(index, offset):
            data = original(index, offset)
            if corrupt_once[0] and data:
                corrupt_once[0] = False
                return bytes([data[0] ^ 1]) + data[1:]
            return data
        with patch.object(self.share, 'chunk', side_effect=corrupt), self.assertRaisesRegex(ValueError, 'SHA-256'): self.receive()
        root = self.receive()
        self.assertEqual((root / 'game/test.pkg').read_bytes(), self.large)

    def test_conflicting_file_never_overwritten(self):
        root = self.receive()
        (root / 'game/test.pkg').write_bytes(b'x' * len(self.large))
        with self.assertRaisesRegex(ValueError, 'not overwritten'): self.receive()
        self.assertEqual((root / 'game/test.pkg').read_bytes()[:1], b'x')

    def test_manifest_traversal_duplicates_and_symlinks(self):
        for path in ['../outside', '/outside', 'game/../outside', 'game//outside', 'game/.pmgr-part-1']:
            manifest = json.loads(self.share.manifest)
            manifest['entries'][0]['path'] = path
            with self.assertRaises(ValueError): peer.parse_manifest(json.dumps(manifest))
        manifest = json.loads(self.share.manifest)
        manifest['entries'].append(manifest['entries'][0])
        with self.assertRaises(ValueError): peer.parse_manifest(json.dumps(manifest))
        link = self.root / 'link'; link.symlink_to(self.dest, target_is_directory=True)
        with self.assertRaises(OSError): peer.receive('127.0.0.1', self.port, self.share.code, link)
        (self.source / 'bad').symlink_to(self.source / 'test.pkg')
        with self.assertRaises(ValueError): peer.Share(self.source)

if __name__ == '__main__': unittest.main(verbosity=2)
