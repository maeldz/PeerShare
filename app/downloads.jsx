// Downloads: the one running now, the queue the payload works through by itself, and what finished.
import {useEffect, useRef, useState} from 'react';
import {ScrollView, Text, View} from '@ps5-react/core';
import {api, iconUrl, localIconUrl} from './api.js';
import {Button, Chip, Cover, Panel, ProgressBar, bytes, font} from './ui.jsx';

const STATE = {
  connecting: ['Conectando', 'accent'], waiting: ['Preparando no outro console', 'accent'],
  receiving: ['Baixando', 'accent'], installing: ['Instalando', 'accent'], paused: ['Pausado', 'warn'],
  failed: ['Falhou', 'bad'], done: ['Concluído', 'good'], cancelled: ['Cancelado', 'warn'],
};
const label = state => STATE[state] || [state, null];
const running = state => ['connecting', 'waiting', 'receiving', 'installing'].includes(state);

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
    <Panel title="Agora">
      <View className="flex-row gap-8">
        <Cover uri={receive.title ? cover : null} size={200} title={receive.title} />
        <View className="flex-1 gap-4">
          <Text style={font.heading} numberOfLines={1}>{receive.name || receive.title || 'Transferência por código'}</Text>
          <View className="flex-row gap-3 items-center">
            <Chip label={text} tone={tone} />
            {receive.title ? <Text style={font.small}>{receive.title} · {receive.host}</Text> : null}
          </View>
          {receive.state !== 'cancelled' ? <ProgressBar fraction={fraction} width={1100} tone={tone || 'accent'} /> : null}
          <View className="flex-row gap-8">
            <Text style={font.muted}>{bytes(receive.done)} de {bytes(receive.total)} · {Math.floor(fraction * 100)}%</Text>
            {speed > 0 ? <Text style={font.muted}>{bytes(speed)}/s</Text> : null}
            {speed > 0 && receive.total ? <Text style={font.muted}>faltam {timeLeft((receive.total - receive.done) / speed)}</Text> : null}
            <Text style={font.small}>{receive.completed}/{receive.count} arquivos</Text>
          </View>
          {(receive.sources || []).length > 1 ? (
            <View className="flex-row gap-6">
              {receive.sources.map(src => (
                <Text key={src.host} className={`font-exo text-xs ${src.state === 'active' ? 'text-muted' : src.state === 'failed' ? 'text-bad' : 'text-subtle'}`}>
                  {`${src.host}: ${bytes(src.bytes)}${src.state === 'active' ? '' : src.state === 'different' ? ' (outra versão)' : src.state === 'checking' ? ' (conferindo)' : ' (falhou)'}`}
                </Text>
              ))}
            </View>
          ) : null}
          {receive.current && running(receive.state) ? <Text style={font.small} numberOfLines={1}>{receive.current}</Text> : null}
          {receive.error ? <Text className="font-exo text-sm text-bad" numberOfLines={3}>{receive.error}</Text> : null}
          {receive.state === 'done' && receive.folder ? <Text style={font.small}>Salvo em {receive.folder}</Text> : null}
          <View className="flex-row gap-4">
            {running(receive.state) ? <Button label="Pausar" onPress={() => act('pause')} /> : null}
            {receive.state === 'paused' || receive.state === 'failed' ? <Button label={receive.state === 'failed' ? 'Tentar de novo' : 'Continuar'} tone="primary" onPress={() => act('resume')} /> : null}
            {running(receive.state) || receive.state === 'paused'
              ? <Button label={cancelArmed ? 'Confirmar: apagar o parcial' : 'Cancelar'} tone="danger" onPress={cancel} /> : null}
          </View>
        </View>
      </View>
    </Panel>
  );
}

export function DownloadsPage({status, setStatus}) {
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
          <Panel title="Agora"><Text style={font.muted}>Nenhum download. Escolha um título em Explorar.</Text></Panel>
        )}
        <Panel title={`Na fila · ${queue.length}`}>
          {queue.length === 0 ? <Text style={font.muted}>A fila está vazia.</Text> : queue.map((q, i) => (
            <View key={q.title} className="flex-row items-center gap-6 p-3 rounded-xl bg-surface-2 border-2 border-transparent">
              <Text style={font.small}>{i + 1}</Text>
              <Cover uri={iconUrl(q.host, q.title)} size={88} title={q.title} />
              <View className="flex-1 gap-1">
                <Text style={font.body} numberOfLines={1}>{q.name || q.title}</Text>
                <Text style={font.small}>{q.title} · {bytes(q.size)} · {q.host}</Text>
              </View>
              <Button label="Remover" onPress={() => run(api.unqueue(q.title))} />
            </View>
          ))}
          <Text style={font.small}>A fila segue sozinha no PS5, mesmo com o app fechado ou outro jogo aberto.</Text>
        </Panel>
        <Panel title="Histórico" right={history.length ? <Button label="Limpar" onPress={() => run(api.clearHistory())} /> : null}>
          {history.length === 0 ? <Text style={font.muted}>Nada por aqui ainda.</Text> : history.map((h, i) => {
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
