// The PeerShare payload's HTTP API on this console. The payload does the work (discovery, downloads,
// the queue, serving this console's titles) and keeps doing it after the app closes; the app only
// shows it and sends commands.
import {FileSystem, Http, Payloads} from '@ps5-react/core';
import {translate} from './i18n.jsx';

export const PORT = 7173;
const LOCAL = `http://127.0.0.1:${PORT}`;
const PAYLOAD = `${FileSystem.appDir}/payload/PeerShare.elf`;

async function call(method, path, body, maxBytes = 1024 * 1024) {
  const options = {method, maxBytes};
  if (body !== undefined) {
    options.body = JSON.stringify(body);
    options.headers = {'Content-Type': 'application/json'};
  }
  const response = await Http.request(LOCAL + path, options);
  let json = null;
  try { json = await response.json(); } catch { json = null; }
  if (!response.ok) throw new Error(json?.error || `HTTP ${response.status}`);
  return json;
}

export const api = {
  status: () => call('GET', '/api/peer/status', undefined, 256 * 1024),
  // Sweeps the local subnet and asks the tracker: takes a few seconds.
  discover: () => call('POST', '/api/peer/discover', {}),
  mine: () => call('GET', '/api/peer/catalog'),
  download: item => call('POST', '/api/peer/download',
    {host: item.host, port: item.port || PORT, title: item.title, name: item.name, size: item.size,
      hosts: (item.hosts || []).filter(h => h !== item.host)}),
  control: action => call('POST', '/api/peer/control', {action}),
  unqueue: title => call('POST', '/api/peer/queue/remove', {title}),
  clearHistory: () => call('POST', '/api/peer/history/clear', {}),
};

export const iconUrl = (host, title) => `http://${host}:${PORT}/api/peer/catalog/icon?title=${title}`;
export const localIconUrl = title => iconUrl('127.0.0.1', title);

const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

// The payload normally runs from boot or from an earlier launch. If it does not answer, send the copy
// this app ships to the console's ELF loader; it then runs on its own, outside the app.
export async function ensurePayload(onStep) {
  let last = null;
  try { return await api.status(); } catch (error) { last = error; }
  onStep?.(translate('boot.starting'));
  const sent = Payloads.send(PAYLOAD, {port: 9021});
  if (!sent.ok) throw new Error(translate('boot.sendFailed', {error: sent.error}));
  for (let i = 0; i < 20; i++) {
    await sleep(500);
    try { return await api.status(); } catch (error) { last = error; }
  }
  throw new Error(translate('boot.noAnswer', {error: last?.message || translate('boot.noDetails')}));
}
