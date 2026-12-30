// The LoRaWAN payload calculator of the settings page (include/lw_calc_ui.h, PURE-BEGIN .. PURE-END) against the firmware's encoder:
// the size of random configurations, what is left out at a data rate, the airtimes; and the whole script parses.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const vm = require('node:vm');
const { execFileSync } = require('node:child_process');
const {hostCxxFlags} = require('./host_cxx');

const root = path.join(__dirname, '..');
const ctx = {};
vm.createContext(ctx);
const src = fs.readFileSync(path.join(root, 'include', 'lw_calc_ui.h'), 'utf8');
for (const m of src.matchAll(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/g)) vm.runInContext(m[1], ctx);
for (const m of src.matchAll(/R"JS\(([\s\S]*?)\)JS"/g)) new vm.Script(m[1]);
assert.ok(Buffer.byteLength(src) < 8192, 'the script stays within the 8 KB budget');

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'uwn-lwcalc-'));
process.on('exit', () => { try { fs.rmSync(tmp, { recursive: true, force: true }); } catch (_) {} });
let table = null;
for (const cxx of [process.env.CXX, 'c++', 'g++', 'clang++'].filter(Boolean)) {
  try {
    execFileSync(cxx, ['-std=c++11', '-Wall', '-Werror', ...hostCxxFlags(), '-I', path.join(root, 'src'), path.join(root, 'src', 'payload_fields.cpp'),
      path.join(root, 'src', 'payload_binary.cpp'), path.join(__dirname, 'lw_calc_table.cpp'), '-o', path.join(tmp, 'tbl')], { stdio: 'pipe' });
    table = JSON.parse(execFileSync(path.join(tmp, 'tbl'), { encoding: 'utf8' }));
    break;
  } catch (e) {
    if (e.code !== 'ENOENT') throw new Error(`${cxx} failed:\n${e.stderr}`);
  }
}

test('size and fitting agree with the encoder', { skip: !table && 'no C++ compiler' }, () => {
  const { F, G, cases } = table;
  for (const c of cases) {
    const pres = F.map((_, i) => c.present.includes(i));
    const used = c.custom.filter((x) => x > 0);
    assert.strictEqual(ctx.lwSize(F, pres, used), c.size, `size of ${JSON.stringify(c.present)} + ${JSON.stringify(c.custom)}`);
    const p = ctx.lwPlan(F, G, pres, c.custom, c.limit);
    assert.strictEqual(p.size, c.fitted, `fitted size at ${c.limit}`);
    assert.strictEqual(Array.from(p.dropped).join(', '), c.dropped, `dropped at ${c.limit}`);
  }
});

test('airtime (Semtech formula, 125 kHz, CR 4/5, 13 bytes overhead)', () => {
  const r = (len, sf) => Math.round(ctx.lwToa(len, sf, 125));
  assert.deepStrictEqual([r(20, 7), r(20, 9), r(20, 10), r(20, 12)], [72, 247, 453, 1810]);
  assert.deepStrictEqual([r(44, 7), r(44, 9), r(44, 10), r(44, 12)], [108, 349, 657, 2630]);
  assert.ok(Math.round(ctx.lwToa(20, 7, 250)) === 36);
});

test('duty cycle and fair use intervals', () => {
  const toa = ctx.lwToa(44, 12, 125);   // 2630 ms: 1 % duty = 263 s, TTN 30 s a day = 7573 s
  assert.strictEqual(Math.round(toa * 100 / 1000), 263);
  assert.strictEqual(Math.round(toa * 86400 / 30000), 7573);
});

test('a configuration that does not fit at SF12 loses the custom fields first (after debug)', () => {
  const F = [[1, -1], [2, 1], [2, 1], [2, 2]];   // status, two fields of group 1, one of group 2
  const G = ['debug', 'g1', 'g2'];
  const p = ctx.lwPlan(F, G, [true, true, true, true], [3, 0, 5, 0, 0, 0, 0, 0], 6);
  assert.deepStrictEqual(Array.from(p.dropped), ['custom 3', 'custom 1', 'g1']);
});

test('limits per data rate and the airtime a day at the interval', () => {
  const L = ctx.lwLim(1810, 300, 36000);   // EU868: 1 % (RadioLib's dutyCycle, ms an hour)   // SF12, 20 bytes, every 5 min
  assert.strictEqual(Math.round(L.duty), 181000);
  assert.strictEqual(Math.round(L.ttn), 5212800);
  assert.strictEqual(Math.round(L.day), 521280);   // 288 uplinks x 1.81 s
  assert.ok(!L.bd && L.bt);                         // inside 1 %, breaks TTN: only that cell is red
  const S = ctx.lwLim(72, 300, 36000);                    // SF7: 288 x 72 ms = 20.7 s a day, fits both
  assert.ok(!S.bd && !S.bt && Math.round(S.day) === 20736);
  const Z = ctx.lwLim(72, 0, 36000);                      // no interval: nothing red
  assert.ok(!Z.bd && !Z.bt && Z.day === 0);
  const U = ctx.lwLim(1810, 30, 0);                 // US915 / AU915: no duty cycle - only TTN's fair use limits
  assert.ok(U.duty === 0 && !U.bd && U.bt && Math.round(U.ttn) === 5212800);
  const P = ctx.lwLim(100, 200, 3600);              // a 0.1 % band: airtime x 1000, TTN (x 2880) stays the larger
  assert.ok(Math.round(P.duty) === 100000 && Math.round(P.ttn) === 288000 && !P.bd && P.bt);
  const Q = ctx.lwLim(100, 300, 1000);              // a band stricter than TTN's fair use: TTN's column takes it
  assert.ok(Math.round(Q.duty) === 360000 && Math.round(Q.ttn) === 360000 && Q.bd && Q.bt);
  assert.strictEqual(ctx.lwF('{0} of {1}, {0}', ['a', 'b']), 'a of b, a');
});
