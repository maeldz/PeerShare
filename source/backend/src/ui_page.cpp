// C++20, ui_page.cpp — embedded HTML/JS for PeerShare: network catalog, downloads, manual share. Talks only to /api/peer/* on the same console.
#include "ui_page.hpp"

namespace prospero {

std::string PeerShareHtml() {
    return R"PEERSHARE(<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>PeerShare</title>
<style>
body{font-family:system-ui,sans-serif;background:#111;color:#eee;margin:0;padding:16px;max-width:760px}
h1{font-size:20px;margin:0 0 4px} h2{font-size:16px;margin:24px 0 8px}
label{display:block;font-size:14px;margin-top:8px}
input{width:100%;box-sizing:border-box;padding:8px;margin:4px 0 8px;background:#222;color:#eee;border:1px solid #444;border-radius:6px;font-size:14px}
button{padding:8px 14px;margin:4px 8px 4px 0;background:#2a6;color:#fff;border:0;border-radius:6px;cursor:pointer;font-size:14px}
button:disabled{opacity:.4;cursor:default}
.muted{color:#999;font-size:13px;word-break:break-all;margin:4px 0}
.err{color:#f66;font-size:14px;margin:6px 0}
.warn{color:#fc6;font-size:13px}
.bar{height:10px;background:#333;border-radius:5px;overflow:hidden;margin:8px 0}
.bar>div{height:100%;background:#2a6;width:0}
.row{display:flex;justify-content:space-between;align-items:center;gap:8px;border-bottom:1px solid #222;padding:4px 0;font-size:14px}
h3{font-size:14px;margin:12px 0 4px}
details{margin-top:24px}summary{cursor:pointer;color:#bbb}
</style>
</head>
<body>
<h1>PeerShare</h1>
<p class="muted">Baixa jogos e homebrews de outros PS5 na mesma rede. Só aparecem títulos que estão na lista (allowlist) dos dois consoles e que este console ainda não tem.</p>
<p class="warn">Experimental. A transferência não é criptografada: use apenas em rede local confiável.</p>
<div id="err" class="err" role="alert"></div>

<h2>Disponíveis na rede</h2>
<label>Outros PS5 por endereço (opcional, separados por vírgula)
  <input id="hosts" placeholder="192.168.0.50" autocomplete="off" spellcheck="false">
</label>
<button id="findBtn">Procurar</button>
<p class="muted" id="findState" aria-live="polite"></p>
<div id="peers"></div>

<h2>Download</h2>
<div id="recvState" aria-live="polite"></div>
<div class="bar"><div id="recvBar"></div></div>
<p class="muted" id="recvSub"></p>
<p class="muted" id="recvCurrent"></p>
<p class="muted" id="recvFolder"></p>
<button id="pauseBtn" disabled>Pausar</button><button id="resumeBtn" disabled>Retomar</button>

<h2>Compartilhados por este PS5</h2>
<p class="muted">Títulos que o ShadowMount+ reconhece neste console e que estão em /data/PeerShare/allowlist.txt. Os outros PS5 com PeerShare veem esta lista.</p>
<button id="mineBtn">Atualizar</button>
<div id="mine"></div>

<details>
<summary>Envio manual com código</summary>
<label>Caminho de pasta ou arquivo no PS5
  <input id="sendPath" placeholder="/data/homebrew" autocomplete="off" spellcheck="false">
</label>
<button id="shareBtn">Compartilhar</button><button id="stopBtn">Parar</button>
<div id="shareState" aria-live="polite"></div>
<label id="codeLabel" hidden>Código para o outro PS5
  <input id="shareCode" readonly onfocus="this.select()">
</label>
<label>Endereço do PS5 de origem
  <input id="host" placeholder="192.168.0.51" autocomplete="off" spellcheck="false">
</label>
<label>Código
  <input id="code" autocomplete="off" spellcheck="false">
</label>
<label>Pasta de destino no PS5 (precisa existir)
  <input id="folder" placeholder="/data/recebidos" autocomplete="off" spellcheck="false">
</label>
<button id="recvBtn">Receber</button>
</details>

<script>
(function () {
  var STATES = {
    preparing: 'Preparando…', ready: 'Pronto: informe o código ao outro PS5', expired: 'Expirado',
    stopped: 'Parado', connecting: 'Conectando…', waiting: 'Aguardando o outro PS5 preparar o título…',
    receiving: 'Recebendo…', verifying: 'Verificando…', installing: 'Instalando…',
    paused: 'Pausado', failed: 'Falhou: retome para tentar de novo', done: 'Concluído'
  };
  var KINDS = { image: 'imagem', folder: 'pasta', pkg: 'pacote' };
  var ACTIVE = { connecting: 1, waiting: 1, receiving: 1, verifying: 1, installing: 1 };
  var busy = false;

  function $(id) { return document.getElementById(id); }
  function show(id, text) { $(id).textContent = text || ''; }
  function fmt(n) {
    n = Number(n) || 0;
    if (n < 1024) return n + ' B';
    var units = ['KB', 'MB', 'GB', 'TB'], i = -1;
    do { n /= 1024; i++; } while (n >= 1024 && i < units.length - 1);
    return n.toFixed(1) + ' ' + units[i];
  }
  function call(method, url, body) {
    var opt = { method: method, headers: {} };
    if (body !== undefined) {
      opt.headers['Content-Type'] = 'application/json';
      opt.body = JSON.stringify(body);
    }
    return fetch(url, opt).then(function (r) {
      return r.json().catch(function () { return {}; }).then(function (j) {
        if (!r.ok) throw new Error(j.error || ('HTTP ' + r.status));
        return j;
      });
    });
  }
  function fail(e) { show('err', e && e.message ? e.message : String(e)); }
  function el(tag, text, cls) { var e = document.createElement(tag); if (text) e.textContent = text; if (cls) e.className = cls; return e; }
  function describe(t) { return (t.name || t.title) + ' · ' + t.title + ' · ' + (KINDS[t.kind] || t.kind) + ' · ' + fmt(t.size); }

  function renderPeers(r) {
    var box = $('peers'); box.textContent = '';
    var count = 0;
    (r.peers || []).forEach(function (p) {
      box.appendChild(el('h3', p.host, 'muted'));
      if (!p.titles.length) box.appendChild(el('p', 'Nada novo para baixar deste PS5.', 'muted'));
      p.titles.forEach(function (t) {
        count++;
        var row = el('div', null, 'row');
        row.appendChild(el('span', describe(t)));
        var b = el('button', 'Baixar');
        b.disabled = busy;
        b.onclick = function () {
          call('POST', '/api/peer/download', { host: p.host, port: p.port, title: t.title }).then(render).catch(fail);
        };
        row.appendChild(b);
        box.appendChild(row);
      });
    });
    var notes = [];
    if (!(r.peers || []).length) notes.push('Nenhum PS5 com PeerShare encontrado (' + r.scanned + ' endereço(s) respondendo).');
    if (r.hidden_installed) notes.push(r.hidden_installed + ' ocultado(s): este PS5 já tem.');
    if (r.hidden_unlisted) notes.push(r.hidden_unlisted + ' ocultado(s): fora da allowlist deste PS5.');
    if (r.allowlist_error) notes.push(r.allowlist_error);
    show('findState', notes.join(' '));
  }
  function renderMine(r) {
    var box = $('mine'); box.textContent = '';
    if (!(r.titles || []).length) box.appendChild(el('p', 'Nenhum título compartilhado. Adicione IDs (ex.: PPSA00003) a /data/PeerShare/allowlist.txt.', 'muted'));
    (r.titles || []).forEach(function (t) { box.appendChild(el('p', describe(t), 'muted')); });
  }
  function render(s) {
    var sh = s.share, rc = s.receive;
    if (sh) {
      show('shareState', STATES[sh.state] || sh.state);
      if (sh.error) show('err', sh.error);
      var ready = sh.state === 'ready';
      $('codeLabel').hidden = !ready;
      $('shareCode').value = ready ? sh.code : '';
      $('stopBtn').disabled = !(sh.state === 'ready' || sh.state === 'preparing');
    } else {
      show('shareState', '');
      $('codeLabel').hidden = true;
      $('stopBtn').disabled = true;
    }
    if (rc) {
      show('recvState', (rc.title ? rc.title + ': ' : '') + (STATES[rc.state] || rc.state));
      if (rc.error) show('err', rc.error);
      var pct = rc.total ? Math.min(100, rc.done / rc.total * 100) : (rc.state === 'done' ? 100 : 0);
      $('recvBar').style.width = pct + '%';
      show('recvSub', fmt(rc.done) + ' / ' + fmt(rc.total));
      show('recvCurrent', rc.current || '');
      show('recvFolder', rc.folder || '');
      busy = !!ACTIVE[rc.state];
      $('recvBtn').disabled = busy;
      $('pauseBtn').disabled = !busy;
      $('resumeBtn').disabled = !(rc.state === 'paused' || rc.state === 'failed');
    } else {
      busy = false;
      show('recvState', 'Nenhum download.');
      $('recvBar').style.width = '0%';
      $('pauseBtn').disabled = true;
      $('resumeBtn').disabled = true;
    }
  }

  function refresh() { return call('GET', '/api/peer/status').then(render).catch(fail); }
  function find() {
    var hosts = $('hosts').value.split(',').map(function (h) { return h.trim(); }).filter(Boolean);
    $('findBtn').disabled = true; show('findState', 'Procurando na rede…'); show('err', '');
    call('POST', '/api/peer/discover', { hosts: hosts }).then(renderPeers).catch(fail)
      .then(function () { $('findBtn').disabled = false; });
  }
  function mine() { call('GET', '/api/peer/catalog').then(renderMine).catch(fail); }

  $('findBtn').onclick = find;
  $('mineBtn').onclick = mine;
  $('shareBtn').onclick = function () {
    call('POST', '/api/peer/share', { path: $('sendPath').value.trim() }).then(render).catch(fail);
  };
  $('stopBtn').onclick = function () { call('POST', '/api/peer/share/stop', {}).then(render).catch(fail); };
  $('recvBtn').onclick = function () {
    var body = {
      host: $('host').value.trim(), port: 7173,
      code: $('code').value.replace(/[\s-]/g, '').toLowerCase(),
      folder: $('folder').value.trim()
    };
    call('POST', '/api/peer/receive', body).then(render).catch(fail);
  };
  $('pauseBtn').onclick = function () { call('POST', '/api/peer/control', { action: 'pause' }).then(render).catch(fail); };
  $('resumeBtn').onclick = function () { call('POST', '/api/peer/control', { action: 'resume' }).then(render).catch(fail); };

  refresh(); mine(); find();
  setInterval(refresh, 1000);
})();
</script>
</body>
</html>
)PEERSHARE";
}

} // namespace prospero
