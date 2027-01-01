// The small settings-form helpers (include/form_ui.h, PURE-BEGIN .. PURE-END): the live filter of the key inputs of the own
// calculations; the whole script parses and stays within its budget.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const src = fs.readFileSync(path.join(__dirname, '..', 'include', 'form_ui.h'), 'utf8');
const ctx = {};
vm.createContext(ctx);
for (const m of src.matchAll(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/g)) vm.runInContext(m[1], ctx);
for (const m of src.matchAll(/R"JS\(([\s\S]*?)\)JS"/g)) {
  new vm.Script(m[1]);
  assert.ok(Buffer.byteLength(m[1]) < 8192, 'each embedded script within 8 KB');
}

const f = (s, max = 23) => { const r = ctx.keyFilter(s, max); return [r.v, r.bad]; };

test('upper case, space and - are converted, not refused', () => {
  assert.deepStrictEqual(f('Garten Temp'), ['garten_temp', false]);
  assert.deepStrictEqual(f('soil-moist2'), ['soil_moist2', false]);
});

test('other characters, a leading digit or _ and a doubled _ are refused', () => {
  assert.deepStrictEqual(f('gärten'), ['grten', true]);
  assert.deepStrictEqual(f('1temp'), ['temp', true]);
  assert.deepStrictEqual(f('_temp'), ['temp', true]);
  assert.deepStrictEqual(f('a__b'), ['a_b', true]);
  assert.deepStrictEqual(f('a - b'), ['a_b', true]);   // space, '-', space -> one '_', the rest refused
  assert.deepStrictEqual(f('temp.avg'), ['tempavg', true]);
});

test('the input stops at the maximum length', () => {
  assert.deepStrictEqual(f('abcdefghijklmnopqrstuvwxyz'), ['abcdefghijklmnopqrstuvw', false]);
  assert.deepStrictEqual(f('garten_sensor_nummer_1', 16), ['garten_sensor_nu', false]);
});

test('what the filter lets through is what the firmware accepts (compKeyCheck: a-z first, a-z 0-9 _, no doubled _)', () => {
  for (const s of ['Temp', 'x', 'GH 2', 'a-b-c', '9lives', 'ok_1', 'Ä', '__', 'w-_-x']) {
    const v = ctx.keyFilter(s, 23).v;
    assert.ok(v === '' || /^[a-z][a-z0-9_]*$/.test(v) && !/__/.test(v), `${s} -> ${v}`);
  }
});

test('the custom ID of a new group: what lsCustomIdCheck (src/lsensors.cpp) accepts - letters of both cases, digits, _ and - anywhere', () => {
  const g = (s, max = 16) => { const r = ctx.idFilter(s, max); return [r.v, r.bad]; };
  assert.deepStrictEqual(g('Garten-2'), ['Garten-2', false]);        // the key filter would make it garten_2
  assert.deepStrictEqual(g('9lives'), ['9lives', false]);
  assert.deepStrictEqual(g('a__b-_c'), ['a__b-_c', false]);
  assert.deepStrictEqual(g('my sensor'), ['my_sensor', false]);
  assert.deepStrictEqual(g('gärten.x'), ['grtenx', true]);
  assert.deepStrictEqual(g('abcdefghijklmnopqrs'), ['abcdefghijklmnop', false]);   // LS_CUSTOM_ID_MAX
  for (const s of ['Temp', 'x', 'GH 2', 'a-b-c', 'Ä', '__', 'w-_-x', 'ok.1', 'a/b']) {
    const v = ctx.idFilter(s, 16).v;
    assert.ok(v === '' || /^[A-Za-z0-9_-]{1,16}$/.test(v), `${s} -> ${v}`);   // lsCustomIdCheck: isalnum || '_' || '-', at most 16
  }
});

test('WeeWX "only columns in use": rows without a value are hidden, off shows all', () => {
  const rows = [{ used: true }, { used: false }, { used: true }];
  assert.deepStrictEqual(Array.from(ctx.wxUsedHidden(rows, true)), [false, true, false]);
  assert.deepStrictEqual(Array.from(ctx.wxUsedHidden(rows, false)), [false, false, false]);
});
