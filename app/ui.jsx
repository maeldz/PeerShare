// Shared pieces of the PeerShare app: buttons, covers, chips and formatting.
import {Image, Text, View, tw, useIsFocused} from '@ps5-react/core';
import {translate} from './i18n.jsx';

export const font = {
  title: tw`font-exo text-3xl text-fg`,
  heading: tw`font-exo text-xl text-fg`,
  body: tw`font-exo text-base text-fg`,
  muted: tw`font-exo text-sm text-muted`,
  small: tw`font-exo text-xs text-subtle`,
};

export function bytes(n) {
  if (!n || n < 0) return '—';
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  let i = 0;
  while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
  return `${n >= 100 || i === 0 ? Math.round(n) : n.toFixed(1)} ${units[i]}`;
}

// The file format by the name people already use (exFAT, ffpkg, PKG); a peer that sends no format
// falls back to the kind.
const FORMATS = {exfat: 'exFAT', pkg: 'PKG', ffpkg: 'ffpkg', ffpfs: 'ffpfs', ffpfsc: 'ffpfsc'};
export const kindLabel = (kind, format) =>
  FORMATS[format] || format || ({image: translate('common.kindImage'), folder: translate('common.kindFolder'), pkg: 'PKG'}[kind] || kind || '');

export function isLan(host) {
  return /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.)/.test(host || '');
}
export const sourceLabel = host => `${translate(isLan(host) ? 'common.lan' : 'common.internet')} · ${host}`;

const brighten = tw`text-fg`;
/** Text that turns white while its focusable parent has focus (className compiles to `style` here). */
export function FocusText({style, children, numberOfLines}) {
  const focused = useIsFocused();
  return <Text numberOfLines={numberOfLines} style={focused ? [style, brighten] : style}>{children}</Text>;
}

export function Button({label, onPress, tone = 'normal', focusKey, disabled}) {
  return (
    <View focusKey={focusKey} onPress={disabled ? undefined : onPress} focusable={!disabled}
      className={`px-8 py-3 rounded-full border-2 items-center ${disabled ? 'opacity-[.4]' : ''}
        ${tone === 'primary' ? 'bg-accent border-accent focused:bg-accent-hi focused:border-fg'
          : tone === 'danger' ? 'bg-surface-2 border-bad focused:bg-bad focused:border-fg'
            : 'bg-surface-2 border-line focused:bg-surface-3 focused:border-accent-hi'}`}>
      <FocusText className="font-exo text-base text-fg">{label}</FocusText>
    </View>
  );
}

export function Chip({label, tone}) {
  return (
    <View className={`self-start px-3 py-1 rounded-full border-2 bg-band
      ${tone === 'good' ? 'border-good' : tone === 'warn' ? 'border-warn' : tone === 'bad' ? 'border-bad' : tone === 'accent' ? 'border-accent-hi' : 'border-line'}`}>
      <Text className={`font-exo text-xs
        ${tone === 'good' ? 'text-good' : tone === 'warn' ? 'text-warn' : tone === 'bad' ? 'text-bad' : tone === 'accent' ? 'text-accent-hi' : 'text-muted'}`}>{label}</Text>
    </View>
  );
}

/** A title's icon0.png from the console that serves it; a tile with its ID until it arrives. */
export function Cover({uri, size, title}) {
  return (
    <View style={{width: size, height: size}} className="rounded-xl bg-surface-3 overflow-hidden items-center justify-center">
      <Text className="font-exo text-xs text-subtle">{title}</Text>
      {uri ? <Image source={{uri}} onError={() => {}} style={{position: 'absolute', left: 0, top: 0, width: size, height: size}}
        className="rounded-xl" /> : null}
    </View>
  );
}

export function ProgressBar({fraction, width, tone = 'accent'}) {
  const value = Math.max(0, Math.min(1, fraction || 0));
  return (
    <View style={{width, height: 10}} className="rounded-full bg-surface-3 overflow-hidden">
      <View style={{width: Math.round(width * value), height: 10}} className={`rounded-full ${tone === 'warn' ? 'bg-warn' : tone === 'bad' ? 'bg-bad' : tone === 'good' ? 'bg-good' : 'bg-accent-hi'}`} />
    </View>
  );
}

export function Panel({title, children, right}) {
  return (
    <View className="p-8 gap-5 rounded-2xl border-2 border-line bg-surface">
      {title ? (
        <View className="flex-row items-center justify-between">
          <Text style={font.heading}>{title}</Text>
          {right}
        </View>
      ) : null}
      {children}
    </View>
  );
}
