// The records column of the value list (include/rec_ui.h, PURE-BEGIN .. PURE-END): which rows get a box, the locked station rows,
// a box that waits for the history, the count line; and the whole script parses.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const inc = (f) => fs.readFileSync(path.join(__dirname, '..', 'include', f), 'utf8');
const ctx = {};
vm.createContext(ctx);
for (const f of ['vals_table.h', 'rec_ui.h'])
  for (const m of inc(f).matchAll(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/g)) vm.runInContext(m[1], ctx);
for (const m of inc('rec_ui.h').matchAll(/R"JS\(([\s\S]*?)\)JS"/g)) new vm.Script(m[1]);

const L = { lk: 'always on', h: 'keep records', nh: 'tick History first', sum: 'Records: {0} of {1} values', dr: 'deleted at Save' };
// flags: 1 history, 64 recordable, kind << 12, 65536 records, 131072 locked
const x = (ref, f) => [ref, 'k', 1, 'number', f, 0, '', -1, 0, '', 0];

test('a box for a recordable measurement / wind speed; none for a counter, direction or text', () => {
  assert.ok(ctx.recOk(64) && ctx.recOk(64 | (3 << 12)) && !ctx.recOk(64 | (1 << 12)) && !ctx.recOk(64 | (2 << 12)) && !ctx.recOk(0));
  assert.strictEqual(ctx.recCell(x('@L3F9A2C.rain', 64 | 1 | (1 << 12)), L), '');
  assert.strictEqual(ctx.recCell(x('station.dir_text', 0), L), '');
});

test('the station\'s five: checked and disabled; a ticked value: checked; without history: disabled', () => {
  const lk = ctx.recCell(x('station.temp', 64 | 1 | 65536 | 131072), L);
  assert.match(lk, /checked disabled/); assert.doesNotMatch(lk, /class="vrt"/);
  const on = ctx.recCell(x('@L3F9A2C.temp', 64 | 1 | 65536), L);
  assert.match(on, /class="vrt" data-id="L3F9A2C_temp"/); assert.match(on, / checked/); assert.doesNotMatch(on, /disabled/);
  const nohist = ctx.recCell(x('@L3F9A2C.hum', 64), L);
  assert.match(nohist, /disabled/); assert.match(nohist, /tick History first/); assert.doesNotMatch(nohist, / checked/);
  assert.doesNotMatch(ctx.recCell(x('@L3F9A2C.hum', 64 | 1), L), /disabled/);
  // ticked before, history off now: still shown so it can be unticked
  assert.doesNotMatch(ctx.recCell(x('@L3F9A2C.temp', 64 | 65536), L), /disabled/);
});

test('the count line', () => {
  assert.strictEqual(ctx.recSum(6, 32, L, false), 'Records: 6 of 32 values');
  assert.strictEqual(ctx.recSum(5, 32, L, true), 'Records: 5 of 32 values · deleted at Save');
});
