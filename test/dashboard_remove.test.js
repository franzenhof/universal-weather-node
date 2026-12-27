// Dashboard "remove wrong values": the point range -> epoch from / to mapping (include/chart_page.h removeRange()),
// and that the page script still parses.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const src = fs.readFileSync(path.join(__dirname, '..', 'include', 'chart_page.h'), 'utf8');
const m = src.match(/function removeRange\([\s\S]*?\n}\n/);
assert.ok(m, 'removeRange found');
const ctx = {};
vm.createContext(ctx);
vm.runInContext(m[0], ctx);
const range = ctx.removeRange;

const T = 1781049600;   // a day boundary (grid point of every tier)

test('5-min points: window start of the first, end of the last; clock jitter snapped', () => {
  const now = T + 7 * 300 + 41;                       // the response, 41 s into a bucket
  const ends = [T + 3 * 300, T + 4 * 300, T + 5 * 300, T + 6 * 300, T + 7 * 300];
  const age = ends.map((e, i) => now - e + (i % 2 ? 1 : -1));   // +-1 s jitter between node and bucket clock
  const r = range(now, age, 300, 300, 1, 3);          // points 1..3
  assert.strictEqual(r.from, T + 3 * 300);            // = the end of point 0 = the start of point 1
  assert.strictEqual(r.to, T + 6 * 300);
  const r2 = range(now, age, 300, 300, 3, 1);         // dragged right to left
  assert.ok(r2.from === r.from && r2.to === r.to);
  const first = range(now, age, 300, 300, 0, 0);      // the first point of the window: end - 300
  assert.ok(first.from === T + 2 * 300 && first.to === T + 3 * 300);
});

test('the open point ends now', () => {
  const now = T + 1000;
  const age = [700, 400, 100, 0];
  const r = range(now, age, 300, 300, 2, 3);
  assert.strictEqual(r.to, now);
  assert.strictEqual(r.from, Math.round((now - 400) / 300) * 300);   // end of the point before
});

test('days: first point uses the 23 h window, later ones the previous end', () => {
  const now = T + 5 * 86400 + 3600;
  const age = [now - (T + 2 * 86400) + 2, now - (T + 3 * 86400) - 1, now - (T + 4 * 86400)];   // day ends + jitter
  const r = range(now, age, 82800, 1800, 0, 1);
  assert.strictEqual(r.from, T + 2 * 86400 - 82800);
  assert.strictEqual(r.to, T + 3 * 86400);
  assert.strictEqual(range(now, age, 82800, 1800, 1, 2).from, T + 2 * 86400);
});

test('the dashboard script parses', () => {
  const body = src.match(/<script>([\s\S]*)<\/script>/);
  assert.ok(body, 'script found');
  new vm.Script(body[1]);
});

test('the remove dialog has no notes keyed to the old chart ids; the 24 h history is not fetched on every tick (R-18)', () => {
  assert.ok(!/rmDew|rmWind|rmUv/.test(src), 'dead notes removed with their texts');
  const keys = (lang) => (src.match(new RegExp('Object\\.assign\\(I18N\\.' + lang + ', \\{ rmTitle[^\\n]*')) || [''])[0].match(/\brm[A-Z]\w*(?=:)/g);
  const en = keys('en');
  assert.ok(en && en.length >= 5, 'rm texts found');
  for (const l of ['de', 'fr', 'nl']) assert.deepStrictEqual(keys(l), en, 'same rm keys in ' + l);
  const h = src.match(/var HIST_MIN_MS = \{ '24h': (\d+)/);
  assert.ok(h && +h[1] >= 30000, 'floor for the 24 h history without SSE');
});

test('confirm box range edges: rmFmt is defined and formats day / time points (GitHub #21)', () => {
  const f = src.match(/function rmFmt\([\s\S]*?\n}\n/);
  assert.ok(f, 'rmFmt found');
  const c = { LOCALES: { en: 'en-US', de: 'de-DE' }, lang: 'en' };
  vm.createContext(c);
  vm.runInContext(f[0], c);
  const day = c.rmFmt(T, { bucketSec: 86400 });
  assert.match(day, /2026/);                               // daily points: with the year, no time
  assert.doesNotMatch(day, /:/);
  assert.match(c.rmFmt(T, { bucketSec: 300 }), /\d:\d\d/);  // 5-min / hourly points: with the time
});
