// Explore: every title the signed catalog lists, with the consoles PeerShare found serving each one,
// as a grid of covers with search.
// Cross on a cover opens its sheet with the download button.
import {useCallback, useMemo, useState} from 'react';
import {AnimatePresence, FocusScope, Keyboard, Path, ScrollView, Svg, Text, View, VirtualList, motion, useFocus} from '@ps5-react/core';
import {api, iconUrl} from './api.js';
import {Button, Chip, Cover, FocusText, bytes, font, kindLabel} from './ui.jsx';
import {translate, useI18n} from './i18n.jsx';

const COLUMNS = 6;
const CARD = 232;      // cover side
const CARD_H = 384;    // cover, two lines of name, the size line, seeds and peers
const GAP = 36;

// Versions as the console writes them (01.020.000), newest first; a missing one sorts last.
const versionLabel = v => v || translate('explore.versionUnknown');
function newer(a, b) {
  const pa = (a.version || '').split('.').map(Number), pb = (b.version || '').split('.').map(Number);
  for (let i = 0; i < Math.max(pa.length, pb.length); i++) {
    const d = (pb[i] || 0) - (pa[i] || 0);
    if (d) return d;
  }
  return b.seeds - a.seeds;
}
// What this PS5 can do with one version of a title it may already have.
function variantState(item, variant, status) {
  if (item.installed) return !item.installed_version || variant.version === item.installed_version ? 'installed' : 'other';
  return downloadState(status, item.title);
}

// Search ignores case and accents and matches the name or the title ID.
const fold = text => (text || '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase();

export function downloadState(status, title) {
  const r = status?.receive;
  if (r && r.title === title && ['connecting', 'waiting', 'verifying', 'receiving', 'installing'].includes(r.state)) return 'downloading';
  if (r && r.title === title && r.state === 'paused') return 'paused';
  if (status?.queue?.some(q => q.title === title)) return 'queued';
  return null;
}

// Seeds: consoles serving the title now. Peers: consoles that fetched pieces of it in the last minute.
// Download states by name, for the card and the sheet's button.
const STATE_KEYS = {downloading: 'explore.stateDownloading', paused: 'explore.statePaused', queued: 'explore.stateQueued'};

function Swarm({item}) {
  const {t} = useI18n();
  return (
    <View className="flex-row gap-4 items-center">
      <Text className={`font-exo text-xs ${item.seeds > 1 ? 'text-good' : 'text-warn'}`}>{t('common.seeds', {count: item.seeds})}</Text>
      <Text className="font-exo text-xs text-subtle">{t('common.peers', {count: item.peers})}</Text>
    </View>
  );
}

function Card({item, state, onPress}) {
  const {t} = useI18n();
  return (
    <View onPress={onPress} focusKey={`card:${item.title}`}
      style={{width: CARD + 16, height: CARD_H}}
      className="p-2 gap-3 rounded-2xl border-2 border-transparent focused:border-accent-hi focused:bg-surface-2">
      <Cover uri={item.host ? iconUrl(item.host, item.title) : null} size={CARD} title={item.title} />
      <FocusText numberOfLines={2} className="font-exo text-sm text-muted">{item.name || item.title}</FocusText>
      <View className="flex-row justify-between items-center">
        <Text className="font-exo text-xs text-subtle">{bytes(item.size)}</Text>
        {state ? <Text className={`font-exo text-xs ${state === 'installed' ? 'text-good' : 'text-accent-hi'}`}>{state === 'installed' ? t('explore.alreadyInstalled') : t(STATE_KEYS[state])}</Text> : null}
      </View>
      <Swarm item={item} />
    </View>
  );
}

// A drawn arrow: the font holds no arrow glyphs.
function Chevron({up}) {
  return (
    <Svg width={28} height={28} viewBox="0 0 24 24">
      <Path d={up ? 'M5 15 L12 8 L19 15' : 'M5 9 L12 16 L19 9'} stroke="#4cc9f0" strokeWidth={3} fill="none" strokeLinecap="round" strokeLinejoin="round" />
    </Svg>
  );
}

// The version menu: the chosen version on a button, and every version in a layer that opens over
// what lies below it (the container keeps its height). Each row says its size and how many consoles
// serve exactly that version. O closes it; focus starts on the chosen row.
function Versions({item, chosen, setChosen}) {
  const [open, setOpen] = useState(false);
  const {focus} = useFocus();
  const {t} = useI18n();
  const row = v => `${versionLabel(v.version)} · ${bytes(v.size)} · ${t('common.seeds', {count: v.seeds})}`;
  const close = () => { setOpen(false); focus('sheet:version'); return true; };
  return (
    <View style={{position: 'relative', zIndex: open ? 50 : 0}} className="gap-2">
      <Text style={font.small}>{t('explore.version')}</Text>
      <View onPress={() => setOpen(!open)} focusKey="sheet:version"
        className="flex-row items-center justify-between px-6 py-3 rounded-xl border-2 border-line bg-surface-2 focused:border-accent-hi">
        <FocusText className="font-exo text-base text-fg">{row(chosen)}</FocusText>
        <Chevron up={open} />
      </View>
      <AnimatePresence>
        {open ? (
          <motion.View key="menu" style={{position: 'absolute', top: '100%', left: 0, right: 0, marginTop: 9, zIndex: 50}}
            className="p-2 gap-1 rounded-xl border-2 border-line bg-surface"
            initial={{opacity: 0, y: -6}} animate={{opacity: 1, y: 0}}
            exit={{opacity: 0, y: -4, transition: {type: 'tween', duration: 0.1}}}
            transition={{type: 'tween', duration: 0.18}}>
            <FocusScope trap onBack={close}>
              {item.variants.map(v => (
                <View key={v.key} focusKey={`sheet:version:${v.key}`} autoFocus={v.key === chosen.key} selected={v.key === chosen.key}
                  onPress={() => { setChosen(v); close(); }}
                  className="flex-row items-center justify-between px-6 py-3 rounded-lg border-2 border-transparent focused:bg-surface-3 focused:border-accent-hi">
                  <FocusText className={`font-exo text-sm ${v.key === chosen.key ? 'text-fg' : 'text-muted'}`}>{row(v)}</FocusText>
                  {item.installed && v.version === item.installed_version ? <Text className="font-exo text-xs text-good">{t('explore.installedTag')}</Text> : null}
                </View>
              ))}
            </FocusScope>
          </motion.View>
        ) : null}
      </AnimatePresence>
    </View>
  );
}

function Sheet({item, status, close, onDownloaded}) {
  const {t} = useI18n();
  const [message, setMessage] = useState(null);
  const [chosen, setChosen] = useState(item.variants.find(v => v.seeds) || item.variants[0]);
  const state = variantState(item, chosen, status);
  const download = async () => {
    setMessage({text: t('explore.sending')});
    try {
      const after = await api.download({...chosen, title: item.title, name: item.name});
      const queued = after?.queue?.some(q => q.title === item.title);
      setMessage({text: t(queued ? 'explore.queuedMessage' : 'explore.startedMessage'), tone: 'good'});
      onDownloaded(after);
    } catch (error) {
      setMessage({text: error.message, tone: 'bad'});
    }
  };
  return (
    <View className="absolute inset-0 bg-canvas/90 items-center justify-center z-50">
      <FocusScope autoFocus trap onBack={() => { close(); return true; }}>
        <View style={{width: 1240}} className="flex-row gap-12 p-12 rounded-3xl border-2 border-line bg-surface">
          <Cover uri={item.host ? iconUrl(item.host, item.title) : null} size={420} title={item.title} />
          <View className="flex-1 gap-6">
            <Text style={font.title} numberOfLines={3}>{item.name || item.title}</Text>
            <View className="flex-row gap-3">
              <Chip label={item.title} tone="accent" />
              {chosen.kind || chosen.format ? <Chip label={kindLabel(chosen.kind, chosen.format)} /> : null}
              <Chip label={bytes(chosen.size)} />
            </View>
            <Swarm item={chosen} />
            <Versions item={item} chosen={chosen} setChosen={setChosen} />
            <View className="flex-row gap-4 mt-4">
              {state === 'installed'
                ? <Button label={t('explore.alreadyInstalled')} disabled />
                : state === 'other'
                ? <Button label={t('explore.installedAs', {version: versionLabel(item.installed_version)})} disabled />
                : state
                ? <Button label={t('explore.already', {state: t(STATE_KEYS[state])})} disabled />
                : !chosen.hosts.length
                ? <Button label={t('explore.nobodySharing')} disabled />
                : <Button label={t('explore.download')} tone="primary" focusKey="sheet:download" onPress={download} />}
              <Button label={t('common.back')} onPress={close} />
            </View>
            {message ? <Text className={`font-exo text-sm ${message.tone === 'bad' ? 'text-bad' : message.tone === 'good' ? 'text-good' : 'text-muted'}`}>{message.text}</Text> : null}
          </View>
        </View>
      </FocusScope>
    </View>
  );
}

export function ExplorePage({found, searching, refresh, status, setStatus}) {
  const [query, setQuery] = useState('');
  const [open, setOpen] = useState(null);
  const {focus} = useFocus();
  const {t, locale} = useI18n();

  const items = useMemo(() => {
    // One card per title ID, one variant per version and size: only consoles serving exactly the same
    // variant are seeds of one download. Every title the signed catalog lists has a card, served right
    // now or not. The card shows the newest variant someone serves, else the newest one.
    const byId = new Map();
    const itemFor = t => {
      let item = byId.get(t.title);
      if (!item) {
        item = {title: t.title, name: t.name, installed: !!t.installed, installed_version: t.installed_version || '', variants: []};
        byId.set(t.title, item);
      }
      return item;
    };
    const variantFor = (item, t) => {
      const key = `${t.version || ''}|${t.size}`;
      let v = item.variants.find(x => x.key === key);
      if (!v) {
        v = {key, version: t.version || '', size: t.size, kind: t.kind, format: t.format, host: null, port: null, hosts: [], seeds: 0, peers: 0};
        item.variants.push(v);
      }
      return v;
    };
    for (const t of found?.catalog || []) {
      const v = variantFor(itemFor(t), t);
      // This PS5 serves it too: it counts as a seed (other consoles download from it).
      if (t.serving) { v.seeds++; v.self = true; }
    }
    for (const peer of found?.peers || [])
      for (const t of peer.titles || []) {
        const v = variantFor(itemFor(t), t);
        if (!v.host) Object.assign(v, {host: peer.host, port: peer.port, kind: t.kind, format: t.format});
        if (!v.hosts.includes(peer.host)) { v.hosts.push(peer.host); v.seeds++; }
        v.peers = Math.max(v.peers, t.peers || 0);
      }
    const all = [...byId.values()].map(item => {
      item.variants.sort(newer);
      const best = item.variants.find(v => v.seeds) || item.variants[0];
      // With nobody serving it, this PS5's own copy gives the cover.
      return {...item, ...best, host: best.host || (item.installed ? '127.0.0.1' : null), title: item.title};
    }).sort((a, b) => (b.seeds > 0) - (a.seeds > 0) || fold(a.name).localeCompare(fold(b.name)));
    const q = fold(query.trim());
    return q ? all.filter(t => fold(t.name).includes(q) || fold(t.title).includes(q)) : all;
  }, [found, query]);

  const search = async () => {
    if (!Keyboard.available) return;
    try {
      const {status: result, text} = await Keyboard.open({title: t('explore.keyboardTitle'), text: query, enter: 'search', maxLength: 64, placeholder: t('explore.keyboardPlaceholder')});
      if (result === 'done') setQuery(text);
    } catch { /* keyboard already open */ }
  };

  const renderItem = useCallback(({item}) => (
    <Card item={item} state={item.installed ? 'installed' : downloadState(status, item.title)} onPress={() => setOpen(item)} />
  ), [status, locale]);
  return (
    <View className="flex-1 gap-6">
      <FocusScope focusKey="explore:bar">
        <View className="flex-row items-center gap-4">
          <View onPress={search} focusKey="explore:search" style={{width: 760}}
            className="flex-row items-center gap-4 px-8 py-4 rounded-full border-2 border-line bg-surface focused:border-accent-hi">
            <Text className="font-exo text-base text-accent-hi">{t('explore.search')}</Text>
            <FocusText className={`font-exo text-base ${query ? 'text-fg' : 'text-subtle'}`} numberOfLines={1}>
              {query || t('explore.searchHint')}
            </FocusText>
          </View>
          {query ? <Button label={t('common.clear')} onPress={() => setQuery('')} /> : null}
          <Button label={t(searching ? 'explore.refreshing' : 'common.refresh')} onPress={searching ? undefined : refresh} />
        </View>
      </FocusScope>
      <Text style={font.small}>
        {searching ? t('explore.refreshingList') : t('explore.available', {count: items.length})}
      </Text>
      {found?.error ? <Text className="font-exo text-sm text-bad">{found.error}</Text> : null}
      {items.length === 0 && !searching ? (
        <View className="flex-1 items-center justify-center gap-3">
          <Text style={font.heading}>{t(query ? 'explore.noMatch' : 'explore.none')}</Text>
          <Text style={font.muted}>{t('explore.noneHint')}</Text>
        </View>
      ) : (
        <ScrollView className="flex-1">
          <VirtualList data={items} keyExtractor={t => t.title} renderItem={renderItem}
            numColumns={COLUMNS} itemHeight={CARD_H} rowGap={GAP} columnGap={GAP} />
        </ScrollView>
      )}
      {open ? <Sheet item={open} status={status} onDownloaded={setStatus}
        close={() => { const key = `card:${open.title}`; setOpen(null); focus(key); }} /> : null}
    </View>
  );
}
