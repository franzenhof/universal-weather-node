// The views in the settings page (include/views_ui.h, PURE-BEGIN .. PURE-END): the views of a kind, the stored "<ref>.<view>" split,
// the need for a sliding window, the list of /api/views; and the whole script parses.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const inc = (f) => fs.readFileSync(path.join(__dirname, '..', 'include', f), 'utf8');
const ctx = {};
vm.createContext(ctx);
for (const f of ['vals_table.h', 'views_ui.h'])
  for (const m of inc(f).matchAll(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/g)) vm.runInContext(m[1], ctx);
for (const m of inc('views_ui.h').matchAll(/R"JS\(([\s\S]*?)\)JS"/g)) new vm.Script(m[1]);

// [name, kinds mask, backing (0 cheap, 1 window, 2 window or history), label]
const VW = [['avg10m', 1 | 4 | 8, 1, '10-min mean'], ['avg1h', 1 | 8, 2, '1-h mean'], ['max_today', 1 | 8, 0, 'maximum today'], ['today', 2, 0, 'today'], ['10m', 2, 1, 'sum 10 min']];
const x = (ref, kind, views) => [ref, 'k', 1, 'number', (kind << 12) | (views ? 32768 : 0), 0, '', -1, 0, '', 0];
const M = {}; [x('@L3F9A2C.temp', 0, true), x('@L3F9A2C.rain', 1, true), x('station.rain.today', 1, false), x('station.hum', 0, true)].forEach((v) => { M[v[0]] = v; });

test('the views of a kind, and the kind in the flags', () => {
  assert.deepStrictEqual(ctx.vwOffer(VW, 0).map((w) => w[0]), ['avg10m', 'avg1h', 'max_today']);
  assert.deepStrictEqual(ctx.vwOffer(VW, 1).map((w) => w[0]), ['today', '10m']);
  assert.strictEqual(ctx.vwKind(M['@L3F9A2C.rain']), 1);
  const o = ctx.vwOpts(VW, 1, 'today', '- now -');
  assert.ok(o.startsWith('<option value="">- now -</option>') && o.includes('<option value="today" selected>today</option>') && !o.includes('avg10m'));
  // a base row without a number of its own (station.sun): no "none" view
  assert.ok(ctx.vwOpts(VW, 1, '', null).startsWith('<option value="today">'));
});

test('a stored ref splits into the value and its view; a row of its own stays whole', () => {
  assert.deepStrictEqual(Array.from(ctx.vwSplit('@L3F9A2C.temp.avg10m', M, VW)), ['@L3F9A2C.temp', 'avg10m']);
  assert.deepStrictEqual(Array.from(ctx.vwSplit('@L3F9A2C.temp', M, VW)), ['@L3F9A2C.temp', '']);
  assert.deepStrictEqual(Array.from(ctx.vwSplit('station.hum.max_today', M, VW)), ['station.hum', 'max_today']);
  assert.deepStrictEqual(Array.from(ctx.vwSplit('station.rain.today', M, VW)), ['station.rain.today', '']);   // a named station view is a row
  assert.deepStrictEqual(Array.from(ctx.vwSplit('@L3F9A2C.nope.avg10m', M, VW)), ['@L3F9A2C.nope.avg10m', '']);
  assert.deepStrictEqual(Array.from(ctx.vwSplit('', M, VW)), ['', '']);
});

test('a window view needs the box unless the value is recorded (backing "window or history")', () => {
  assert.strictEqual(ctx.vwNeedsWindow(VW[0], 1), true);    // avg10m: always a window
  assert.strictEqual(ctx.vwNeedsWindow(VW[1], 0), true);    // avg1h of a value without history
  assert.strictEqual(ctx.vwNeedsWindow(VW[1], 1), false);   // recorded: the history answers
  assert.strictEqual(ctx.vwNeedsWindow(VW[2], 0), false);   // today's maximum: cheap
});

test('the list of /api/views: value and source, or the reason', () => {
  const L = { er: 'error', sr: { window: 'window' }, wy: { clock: 'clock not set' } };
  const h = ctx.vwList({ values: [{ ref: 'x', views: [{ view: 'avg10m', value: 1.23456, source: 'window' }, { view: 'today', reason: 'clock' }] }] }, VW, L);
  assert.ok(h.includes('<td>10-min mean</td><td>1.235</td><td class="dim">window</td>') && h.includes('<td>today</td><td>&ndash;</td><td class="dim">clock not set</td>'));
  assert.strictEqual(ctx.vwList({ values: [{ ref: 'x', error: 'unknown value' }] }, VW, L), 'error');
});

test('the memory of the sliding views: per row and the sum against the budget, red when over', () => {
  // the firmware's numbers (src/view_state.cpp): one window = sizeof(VwWindow) (49 buckets of 24 bytes), budget 48 KB, at most 96 values
  const c = 1176, bu = 48 * 1024, mx = 96;
  assert.strictEqual(ctx.vwKbText(c), '≈ 1.1 KB');
  assert.deepStrictEqual({ ...ctx.vwSum(0, c, bu, mx) }, { kb: '0', of: '48', over: false });
  assert.deepStrictEqual({ ...ctx.vwSum(10, c, bu, mx) }, { kb: '11.5', of: '48', over: false });
  assert.strictEqual(ctx.vwSum(41, c, bu, mx).over, false);   // 47.1 KB
  assert.strictEqual(ctx.vwSum(42, c, bu, mx).over, true);    // 48.2 KB > 48 KB
  assert.strictEqual(ctx.vwSum(97, 1, bu, mx).over, true);    // the count limit
  assert.strictEqual(ctx.vwSum(5, c, 8 * 1024, mx).of, '8');  // without PSRAM
});

test('every value row has the cells Sliding and Memory at its end, and the page passes the firmware numbers', () => {
  const row = ctx.valsRow(['@L3F9A2C.temp', 'temp', 1, 'temperature', 64 | 32768, 2, '7.1', -1, 15, '', 0], [['garten', 'garten', 'r']], { temperature: 'Temperature' },
    { lk: '', ch: '', bd: '', cr: '', kn: [] });
  assert.ok(row.endsWith('</span><span class="vw"></span><small class="vwm dim"></small></div>'));
  const web = fs.readFileSync(path.join(__dirname, '..', 'src/web_api.cpp'), 'utf8');
  assert.ok(web.includes('html += (unsigned)vwCost(); html += ",bu:"; html += (unsigned)vwBudget(); html += ",mx:"; html += VW_MAX;'));
  assert.ok(web.includes("id='vwsum'") && /\.vr,\.vmh\{[^}]*3\.6rem;/.test(web));
  assert.ok(!inc('views_ui.h').includes("'.vk').insertAdjacentHTML"), 'the box is no longer in the key cell');
});
