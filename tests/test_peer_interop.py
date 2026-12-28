#!/usr/bin/env python3
# Python 3 — actual C++ engine <-> Python companion, both directions over loopback HTTP.
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
spec=importlib.util.spec_from_file_location('peer',Path(__file__).resolve().parents[1]/'tools/peer/peer.py')
peer=importlib.util.module_from_spec(spec);spec.loader.exec_module(peer)
with tempfile.TemporaryDirectory(prefix='prospero-wire-',dir='/tmp') as temp:
    root=Path(temp).resolve()
    for name in ['source','native-state','python-dest','native-dest']: (root/name).mkdir()
    content=bytes(range(256))*32769
    (root/'source/sample.pkg').write_bytes(content)
    (root/'source/empty').mkdir()
    (root/'source/zero').write_bytes(b'')
    (root/'source/ação.txt').write_text('test\n')
    proc=subprocess.Popen([sys.argv[1],'share',str(root/'source'),str(root/'native-state')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        code=proc.stdout.readline().decode().strip()
        assert len(code)==32,(code,proc.stderr.read().decode())
        lock=threading.Lock()
        class NativeHandler(BaseHTTPRequestHandler):
            def log_message(self,*_):pass
            def do_GET(self):
                path=urllib.parse.urlsplit(self.path);args=urllib.parse.parse_qs(path.query)
                request={'kind':'manifest' if path.path.endswith('/manifest') else 'chunk','code':args['code'][0],'index':int(args.get('index',['0'])[0]),'offset':int(args.get('offset',['0'])[0])}
                with lock:
                    proc.stdin.write(json.dumps(request).encode()+b'\n');proc.stdin.flush()
                    meta=json.loads(proc.stdout.readline());data=proc.stdout.read(meta['size'])
                self.send_response(meta['status']);self.send_header('Content-Length',str(len(data)));self.end_headers();self.wfile.write(data)
        with ThreadingHTTPServer(('127.0.0.1',0),NativeHandler) as server:
            worker=threading.Thread(target=server.serve_forever,daemon=True);worker.start()
            try:
                with contextlib.redirect_stdout(io.StringIO()): result=peer.receive('127.0.0.1',server.server_port,code,root/'python-dest')
                assert (result/'source/sample.pkg').read_bytes()==content
                assert (result/'source/ação.txt').read_text()=='test\n'
                assert (result/'source/empty').is_dir()
                print('Native sender → Python receiver: verified')
            finally:server.shutdown();worker.join()
    finally:
        proc.stdin.close();proc.wait(timeout=5);proc.stdout.close();proc.stderr.close()
    share=peer.Share(root/'source')
    try:
        with peer.ShareServer(('127.0.0.1',0),share) as server:
            worker=threading.Thread(target=server.serve_forever,daemon=True);worker.start()
            try:
                completed=subprocess.run([sys.argv[1],'receive','127.0.0.1',str(server.server_port),share.code,str(root/'native-dest'),str(root/'native-state')],text=True,capture_output=True,timeout=60)
                assert completed.returncode==0,completed.stderr
                result=Path(completed.stdout.strip())
                assert (result/'source/sample.pkg').read_bytes()==content
                assert (result/'source/ação.txt').read_text()=='test\n'
                assert (result/'source/empty').is_dir()
                print('Python sender → native receiver: verified')
            finally:server.shutdown();worker.join()
    finally:share.close()
