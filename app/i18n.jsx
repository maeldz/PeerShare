// Interface language, the same scheme as ProsperoMgr's frontend: one JSON dictionary per locale
// (en-US is the canonical key set and the fallback), t(key, vars) with {name} interpolation and an
// ICU-like plural subset, a flag button that opens the list of languages, and the choice saved.
// The runtime has no Intl, so plurals use "one" for exactly 1 and "other" otherwise, which fits
// both languages offered today.
import {createContext, useCallback, useContext, useMemo, useState} from 'react';
import {DeviceInfo, FileSystem} from '@ps5-react/core';
import enUS from './locales/en-US.json';
import ptBR from './locales/pt-BR.json';
import flagEnUS from './assets/flags/en-US.png';
import flagPtBR from './assets/flags/pt-BR.png';

export const LOCALES = [
  {id: 'en-US', flag: flagEnUS, name: 'English', dict: enUS},
  {id: 'pt-BR', flag: flagPtBR, name: 'Português (Brasil)', dict: ptBR},
];
const DEFAULT_LOCALE = 'en-US';
const SAVED = `${FileSystem.dataDir}/locale.json`;

function resolveKey(dict, key) {
  let node = dict;
  for (const part of key.split('.')) {
    if (node == null || typeof node !== 'object') return undefined;
    node = node[part];
  }
  return typeof node === 'string' ? node : undefined;
}

function interpolate(template, vars) {
  if (!vars) return template;
  return template.replace(/\{(\w+)\}/g, (match, name) => (name in vars ? String(vars[name]) : match));
}

// Index of the '}' closing the '{' at text[open], counting nested braces; -1 if they never balance.
function closing(text, open) {
  let depth = 1;
  for (let i = open + 1; i < text.length; i++) {
    if (text[i] === '{') depth++;
    else if (text[i] === '}' && --depth === 0) return i;
  }
  return -1;
}

// "{count, plural, one {# title} other {# titles}}": picks the branch for vars.count, # is the count.
const PLURAL_HEAD = /^\{(\w+),\s*plural,\s*/;
function resolvePlurals(template, vars) {
  if (!vars || !/,\s*plural\s*,/.test(template)) return template;
  let out = '';
  for (let i = 0; i < template.length;) {
    const head = template[i] === '{' ? PLURAL_HEAD.exec(template.slice(i)) : null;
    const end = head ? closing(template, i) : -1;
    if (head && end !== -1 && typeof vars[head[1]] === 'number') {
      const count = vars[head[1]];
      const branches = {};
      const body = template.slice(i + head[0].length, end);
      for (let j = 0; j < body.length;) {
        const m = /^\s*(zero|one|two|few|many|other)\s*\{/.exec(body.slice(j));
        if (!m) break;
        const open = j + m[0].length - 1, close = closing(body, open);
        if (close === -1) break;
        branches[m[1]] = body.slice(open + 1, close);
        j = close + 1;
      }
      out += (branches[count === 1 ? 'one' : 'other'] ?? branches.other ?? '').replace(/#/g, String(count));
      i = end + 1;
      continue;
    }
    out += template[i++];
  }
  return out;
}

function format(dict, key, vars) {
  let template = resolveKey(dict, key);
  if (template === undefined) template = resolveKey(enUS, key);
  if (template === undefined) return key;
  return interpolate(resolvePlurals(template, vars), vars);
}

// The saved choice, else the console's system language, else English.
function initialLocale() {
  try {
    const saved = JSON.parse(FileSystem.readFile(SAVED)).locale;
    if (LOCALES.some(l => l.id === saved)) return saved;
  } catch { /* nothing saved yet */ }
  const system = (DeviceInfo.get().language || '').toLowerCase();
  return system.startsWith('pt') ? 'pt-BR' : DEFAULT_LOCALE;
}

let active = initialLocale();
const dictOf = id => (LOCALES.find(l => l.id === id) || LOCALES[0]).dict;

// For code outside components (api.js builds error messages).
export const translate = (key, vars) => format(dictOf(active), key, vars);

const I18nContext = createContext(null);

export function I18nProvider({children}) {
  const [locale, setLocaleState] = useState(active);
  const setLocale = useCallback(next => {
    if (!LOCALES.some(l => l.id === next)) return;
    active = next;
    setLocaleState(next);
    try { FileSystem.writeFile(SAVED, JSON.stringify({locale: next})); } catch { /* not saved: next launch asks the system */ }
  }, []);
  const value = useMemo(() => {
    const dict = dictOf(locale);
    return {locale, setLocale, t: (key, vars) => format(dict, key, vars)};
  }, [locale, setLocale]);
  return <I18nContext.Provider value={value}>{children}</I18nContext.Provider>;
}

export function useI18n() {
  const ctx = useContext(I18nContext);
  if (!ctx) throw new Error('useI18n() must be used inside I18nProvider');
  return ctx;
}
