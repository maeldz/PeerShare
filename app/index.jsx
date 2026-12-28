// PeerShare for PS5: browse the titles other consoles share, download them, and follow the queue.
// The PeerShare payload does the transfers; this app starts it if needed and shows it.
import {useCallback, useEffect, useRef, useState} from 'react';
import {AppRegistry, FocusScope, Text, View, useFocus} from '@ps5-react/core';
import {api, ensurePayload} from './api.js';
import {DownloadsPage} from './downloads.jsx';
import {ExplorePage} from './explore.jsx';
import {LibraryPage} from './library.jsx';
import PeerShareSplash from './splash.jsx';
import {Button, FocusText, font} from './ui.jsx';
import {I18nProvider, translate, useI18n} from './i18n.jsx';
import {LanguagePicker} from './language.jsx';

const TABS = ['explore', 'downloads', 'library'];

function Tab({id, label, active, badge, onFocus, onPress}) {
  return (
    <View focusKey={`tab:${id}`} selected={active} onFocus={onFocus} onPress={onPress}
      className="flex-row items-center gap-3 px-8 py-3 rounded-full border-2 border-transparent
        selected:bg-surface-3 focused:border-accent-hi">
      <FocusText className={`font-exo text-base ${active ? 'text-fg' : 'text-muted'}`}>{label}</FocusText>
      {badge ? (
        <View className="px-3 rounded-full bg-accent"><Text className="font-exo text-xs text-fg">{badge}</Text></View>
      ) : null}
    </View>
  );
}

// The splash: the vector logo animation (splash.jsx, about 2.4 s a cycle) loops until the service
// answers, at least SPLASH_CYCLES times, and the app opens only as a cycle ends. The step or the
// error stays under the wordmark the whole time.
const SPLASH_CYCLES = 2;

function Boot({step, error, retry, onCycle}) {
  const {t} = useI18n();
  return (
    <View className="w-screen h-screen bg-canvas">
      <View className="absolute inset-0"><PeerShareSplash onCycle={onCycle} /></View>
      <View className="absolute left-0 right-0 bottom-0 items-center gap-6 pb-24">
        <Text className={`font-exo text-base ${error ? 'text-bad' : 'text-muted'}`}>{error || step}</Text>
        {error ? (
          <FocusScope autoFocus>
            <Button label={t('boot.retry')} tone="primary" onPress={retry} />
          </FocusScope>
        ) : null}
      </View>
    </View>
  );
}

function App() {
  const {t} = useI18n();
  const [boot, setBoot] = useState(() => ({step: translate('boot.connecting')}));
  const [splashDone, setSplashDone] = useState(false);
  const cycles = useRef(0);
  const ready = useRef(false);
  const lastStep = useRef(translate('boot.connecting'));  // shown until the splash leaves
  if (boot?.step) lastStep.current = boot.step;
  ready.current = !boot;
  const onCycle = useCallback(() => {
    cycles.current += 1;
    if (cycles.current >= SPLASH_CYCLES && ready.current) setSplashDone(true);
  }, []);
  const [tab, setTab] = useState('explore');
  const [status, setStatus] = useState(null);
  const [found, setFound] = useState(null);
  const [searching, setSearching] = useState(false);
  const [mine, setMine] = useState(null);
  const {focusedKey, focus} = useFocus();
  const alive = useRef(true);

  const start = useCallback(async () => {
    setBoot({step: translate('boot.connecting')});
    try {
      setStatus(await ensurePayload(step => setBoot({step})));
      setBoot(null);
    } catch (error) {
      setBoot({error: error.message});
    }
  }, []);

  const refresh = useCallback(async () => {
    setSearching(true);
    try { setFound(await api.discover()); } catch (error) { setFound({peers: [], error: error.message}); }
    if (alive.current) setSearching(false);
  }, []);
  const reloadMine = useCallback(async () => {
    try { setMine(await api.mine()); } catch (error) { setMine({titles: [], error: error.message}); }
  }, []);

  useEffect(() => { start(); return () => { alive.current = false; }; }, [start]);
  useEffect(() => { if (!boot) { refresh(); reloadMine(); } }, [boot, refresh, reloadMine]);

  // Progress comes from the payload: faster while something moves.
  const moving = ['connecting', 'waiting', 'receiving', 'installing'].includes(status?.receive?.state);
  useEffect(() => {
    if (boot) return undefined;
    const timer = setInterval(async () => {
      try { setStatus(await api.status()); } catch { /* payload restarting */ }
    }, moving || tab === 'downloads' ? 1000 : 3000);
    return () => clearInterval(timer);
  }, [boot, moving, tab]);

  if (boot || !splashDone) return <Boot {...(boot?.error ? boot : {step: lastStep.current})} retry={start} onCycle={onCycle} />;

  const inTabs = (focusedKey?.startsWith('tab:') || focusedKey?.startsWith('lang')) ?? true;
  const pending = (moving || status?.receive?.state === 'paused' ? 1 : 0) + (status?.queue?.length || 0);
  return (
    <View className="w-screen h-screen bg-canvas px-16 py-10 gap-8">
      {/* One focus scope for the header row: Left and Right loop over the tabs and the language button. */}
      <FocusScope focusKey="tabs" autoFocus wrap>
        <View style={{zIndex: 60}} className="flex-row items-center justify-between">
          <View className="flex-row items-center gap-10">
            <View className="gap-1">
              <Text className="font-exo text-xs text-accent-hi tracking-widest">{t('app.tagline')}</Text>
              <Text style={font.title}>PeerShare</Text>
            </View>
            <View className="flex-row gap-2 p-1 rounded-full bg-surface border-2 border-line">
              {TABS.map(id => (
                <Tab key={id} id={id} label={t(`tabs.${id}`)} active={tab === id} badge={id === 'downloads' ? pending : 0}
                  onFocus={() => setTab(id)} onPress={() => focus('content')} />
              ))}
            </View>
          </View>
          <View className="flex-row items-center gap-8">
            <View className="items-end gap-2">
              {found ? (
                <View className="flex-row items-center gap-3">
                  <View className="w-3 h-3 rounded-full bg-good" />
                  <Text className="font-exo text-sm text-good">{t('app.online', {count: found.peers?.length || 0})}</Text>
                </View>
              ) : null}
              <Text style={font.small}>{status?.build ? t('app.service', {build: status.build}) : ''}</Text>
            </View>
            <LanguagePicker />
          </View>
        </View>
      </FocusScope>
      <FocusScope focusKey="content" onBack={() => { focus(`tab:${tab}`); return true; }}>
        <View className="flex-1">
          {tab === 'explore' ? <ExplorePage found={found} searching={searching} refresh={refresh} status={status} setStatus={setStatus} /> : null}
          {tab === 'downloads' ? <DownloadsPage status={status} setStatus={setStatus} /> : null}
          {tab === 'library' ? <LibraryPage mine={mine} reload={reloadMine} /> : null}
        </View>
      </FocusScope>
      <Text style={font.small}>
        {inTabs ? t('app.hintTabs') : t('app.hintContent')}
      </Text>
    </View>
  );
}

AppRegistry.registerComponent('peershare', () => () => <I18nProvider><App /></I18nProvider>);
