#!/usr/bin/env node
// Checks every locale's keys and {placeholders} against en-US.json (the canonical set), as
// ProsperoMgr's frontend does. Exits non-zero on any mismatch.
import {readFileSync, readdirSync} from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const dir = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'locales');
const flatten = (obj, prefix = '', out = {}) => {
  for (const [key, value] of Object.entries(obj)) {
    const full = prefix ? `${prefix}.${key}` : key;
    if (value && typeof value === 'object') flatten(value, full, out); else out[full] = value;
  }
  return out;
};
// Placeholders a template uses, plural branch bodies included ({count, plural, ...} counts as count).
const vars = text => new Set([...String(text).matchAll(/\{(\w+)(?:,|\})/g)].map(m => m[1]));
const load = file => flatten(JSON.parse(readFileSync(path.join(dir, file), 'utf8')));

const canonical = load('en-US.json');
let ok = true;
for (const file of readdirSync(dir).filter(f => f.endsWith('.json') && f !== 'en-US.json').sort()) {
  const dict = load(file);
  for (const key of Object.keys(canonical)) {
    if (!(key in dict)) { console.error(`${file}: missing ${key}`); ok = false; continue; }
    const want = [...vars(canonical[key])].sort().join(), got = [...vars(dict[key])].sort().join();
    if (want !== got) { console.error(`${file}: ${key} uses {${got}}, en-US uses {${want}}`); ok = false; }
  }
  for (const key of Object.keys(dict)) if (!(key in canonical)) { console.error(`${file}: extra ${key}`); ok = false; }
}
if (!ok) process.exit(1);
console.log('Locales match en-US.json');
