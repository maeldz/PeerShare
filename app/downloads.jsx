// Downloads: the one running now, the queue the payload works through by itself, and what finished.
import {useEffect, useRef, useState} from 'react';
import {ScrollView, Text, View} from '@ps5-react/core';
import {api, iconUrl, localIconUrl} from './api.js';
import {Button, Chip, Cover, Panel, ProgressBar, bytes, font} from './ui.jsx';
import {translate, useI18n} from './i18n.jsx';

const TONE = {
  connecting: 'accent', waiting: 'accent', verifying: 'accent', receiving: 'accent', installing: 'accent', paused: 'warn',
  failed: 'bad', done: 'good', cancelled: 'warn',
};
const label = state => (state in TONE ? [translate(`downloads.${state}`), TONE[state]] : [state, null]);
const running = state => ['connecting', 'waiting', 'verifying', 'receiving', 'installing'].includes(state);

function useSpeed(receive) {
  const last = useRef(null);
  const [speed, setSpeed] = useState(0);
  useEffect(() => {
    if (!receive || receive.state !== 'receiving') { last.current = null; setSpeed(0); return; }
    const now = Date.now();
    const prev = last.current;
    if (prev && prev.title === receive.title && now > prev.at && receive.done >= prev.done) {
      const instant = (receive.done - prev.done) * 1000 / (now - prev.at);
      setSpeed(s => (s ? s * 0.6 + instant * 0.4 : instant));
    }
    last.current = {title: receive.title, done: receive.done, at: now};
  }, [receive?.done, receive?.state, receive?.title]);
  return speed;
}

function timeLeft(seconds) {
  if (!isFinite(seconds) || seconds <= 0) return '';
  if (seconds < 60) return `${Math.ceil(seconds)} s`;
  if (seconds < 3600) return `${Math.ceil(seconds / 60)} min`;
  return `${Math.floor(seconds / 3600)} h ${Math.ceil((seconds % 3600) / 60)} min`;
}

function Active({receive, act}) {
  const {t} = useI18n();
  const [cancelArmed, setCancelArmed] = useState(false);
  const speed = useSpeed(receive);
  useEffect(() => {
    if (!cancelArmed) return undefined;
    const timer = setTimeout(() => setCancelArmed(false), 3000);
    return () => clearTimeout(timer);
  }, [cancelArmed]);
  const [text, tone] = label(receive.state);
  const fraction = receive.total ? receive.done / receive.total : 0;
  const cover = receive.state === 'done' ? localIconUrl(receive.title) : iconUrl(receive.host, receive.title);
  const cancel = () => { if (cancelArmed) { setCancelArmed(false); act('cancel'); } else setCancelArmed(true); };
  return (
    <Panel title={t('downloads.now')}>
      <View className="flex-row gap-8">
        <Cover uri={receive.title ? cover : null} size={200} title={receive.title} />
        <View className="flex-1 gap-4">
          <Text style={font.heading} numberOfLines={1}>{receive.name || receive.title || t('downloads.codeTransfer')}</Text>
          <View className="flex-row gap-3 items-center">
            <Chip label={text} tone={tone} />
            {receive.title ? <Text style={font.small}>{receive.title} · {receive.host}</Text> : null}
          </View>
          {receive.state !== 'cancelled' ? <ProgressBar fraction={fraction} width={1100} tone={tone || 'accent'} /> : null}
          <View className="flex-row gap-8">
            <Text style={font.muted}>{t('downloads.progress', {done: bytes(receive.done), total: bytes(receive.total), percent: Math.floor(fraction * 100)})}</Text>
            {speed > 0 ? <Text style={font.muted}>{bytes(speed)}/s</Text> : null}
            {speed > 0 && receive.total ? <Text style={font.muted}>{t('downloads.left', {time: timeLeft((receive.total - receive.done) / speed)})}</Text> : null}
            <Text style={font.small}>{t('downloads.files', {completed: receive.completed, count: receive.count})}</Text>
          </View>
          {(receive.sources || []).length > 1 ? (
            <View className="flex-row gap-6">
              {receive.sources.map(src => (
                <Text key={src.host} className={`font-exo text-xs ${src.state === 'active' ? 'text-muted' : src.state === 'failed' ? 'text-bad' : 'text-subtle'}`}>
                  {`${src.host}: ${bytes(src.bytes)}${src.state === 'active' ? '' : ` (${t(src.state === 'different' ? 'downloads.sourceDifferent' : src.state === 'checking' ? 'downloads.sourceChecking' : 'downloads.sourceFailed')})`}`}
                </Text>
              ))}
            </View>
          ) : null}
          {receive.current && running(receive.state) ? <Text style={font.small} numberOfLines={1}>{receive.current}</Text> : null}
          {receive.error ? <Text className="font-exo text-sm text-bad" numberOfLines={3}>{receive.error}</Text> : null}
          {receive.state === 'done' && receive.folder ? <Text style={font.small}>{t('downloads.savedTo', {folder: receive.folder})}</Text> : null}
          <View className="flex-row gap-4">
            {running(receive.state) ? <Button label={t('downloads.pause')} onPress={() => act('pause')} /> : null}
            {receive.state === 'paused' || receive.state === 'failed' ? <Button label={t(receive.state === 'failed' ? 'downloads.retry' : 'downloads.resume')} tone="primary" onPress={() => act('resume')} /> : null}
            {running(receive.state) || receive.state === 'paused'
              ? <Button label={t(cancelArmed ? 'downloads.confirmCancel' : 'downloads.cancel')} tone="danger" onPress={cancel} /> : null}
          </View>
        </View>
      </View>
    </Panel>
  );
}

export function DownloadsPage({status, setStatus}) {
  const {t} = useI18n();
  const [error, setError] = useState(null);
  const run = async promise => {
    try { setStatus(await promise); setError(null); } catch (e) { setError(e.message); }
  };
  // "Agora" holds only what still needs attention: a finished or cancelled download is in the history.
  const receive = ['done', 'cancelled'].includes(status?.receive?.state) ? null : status?.receive;
  const queue = status?.queue || [];
  const history = status?.history || [];
  return (
    <ScrollView className="flex-1">
      <View className="gap-8 pb-12">
        {error ? <Text className="font-exo text-sm text-bad">{error}</Text> : null}
        {receive ? <Active receive={receive} act={action => run(api.control(action))} /> : (
          <Panel title={t('downloads.now')}><Text style={font.muted}>{t('downloads.empty')}</Text></Panel>
        )}
        <Panel title={t('downloads.queue', {count: queue.length})}>
          {queue.length === 0 ? <Text style={font.muted}>{t('downloads.queueEmpty')}</Text> : queue.map((q, i) => (
            <View key={q.title} className="flex-row items-center gap-6 p-3 rounded-xl bg-surface-2 border-2 border-transparent">
              <Text style={font.small}>{i + 1}</Text>
              <Cover uri={iconUrl(q.host, q.title)} size={88} title={q.title} />
              <View className="flex-1 gap-1">
                <Text style={font.body} numberOfLines={1}>{q.name || q.title}</Text>
                <Text style={font.small}>{q.title} · {bytes(q.size)} · {q.host}</Text>
              </View>
              <Button label={t('downloads.remove')} onPress={() => run(api.unqueue(q.title))} />
            </View>
          ))}
          <Text style={font.small}>{t('downloads.queueHint')}</Text>
        </Panel>
        <Panel title={t('downloads.history')} right={history.length ? <Button label={t('common.clear')} onPress={() => run(api.clearHistory())} /> : null}>
          {history.length === 0 ? <Text style={font.muted}>{t('downloads.historyEmpty')}</Text> : history.map((h, i) => {
            const [text, tone] = label(h.state);
            return (
              <View key={`${h.title}:${i}`} focusable
                className="flex-row items-center gap-6 p-3 rounded-xl bg-surface-2 border-2 border-transparent focused:border-accent-hi">
                <Cover uri={h.state === 'done' ? localIconUrl(h.title) : null} size={88} title={h.title} />
                <View className="flex-1 gap-1">
                  <Text style={font.body} numberOfLines={1}>{h.name || h.title}</Text>
                  <Text style={font.small} numberOfLines={1}>{h.error || h.folder || h.title}</Text>
                </View>
                <Chip label={text} tone={tone} />
              </View>
            );
          })}
        </Panel>
      </View>
    </ScrollView>
  );
}
