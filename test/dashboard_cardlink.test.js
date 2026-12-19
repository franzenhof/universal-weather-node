// The card link "›": the first dashboard chart that draws the card's station value (pure cardChartAnchor from include/chart_page.h)
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const src = fs.readFileSync(path.join(__dirname, '..', 'include', 'chart_page.h'), 'utf8');
const pick = (re, what) => { const m = src.match(re); assert.ok(m, what); return m[0]; };
const ctx = {};
vm.createContext(ctx);
vm.runInContext(pick(/function chartAnchorId\([^\n]*\n/, 'chartAnchorId') + pick(/var CARD_REFS = [\s\S]*?\};\n/, 'CARD_REFS') +
                pick(/function cardChartAnchor\([\s\S]*?\n}\n/, 'cardChartAnchor'), ctx);
const ch = (...refs) => ({ title: 'x', curves: refs.map((ref) => ({ ref })) });

test('a card links to the first chart whose curves include its station value', () => {
  const dash = { charts: [ch('station.temp', 'station.dew'), ch('station.hum'), ch('station.qnh'), ch('station.wind', 'station.gust'),
                          ch('station.rain.rate'), ch('station.rain'), ch('station.uv'), ch('station.lux')] };
  const a = (k, roles) => ctx.cardChartAnchor(k, dash, roles || {});
  assert.strictEqual(a('temp'), 'chart-0');
  assert.strictEqual(a('humidityPct'), 'chart-1');
  assert.strictEqual(a('pressureQnh'), 'chart-2');
  assert.strictEqual(a('windSpeed'), 'chart-3');
  assert.strictEqual(a('rainMm'), 'chart-5');   // the amount, not the rate chart
  assert.strictEqual(a('uvIndex'), 'chart-6');
});

test('the sun card finds a light-only chart; the battery card follows its role ref; none = empty (the page falls back to the sensor view)', () => {
  const dash = { charts: [ch('station.temp', '@L3F9A2C.volt'), ch('station.lux')] };
  assert.strictEqual(ctx.cardChartAnchor('uvIndex', dash, {}), 'chart-1');
  assert.strictEqual(ctx.cardChartAnchor('batteryVolt', dash, { batteryVolt: '@L3F9A2C.volt' }), 'chart-0');
  assert.strictEqual(ctx.cardChartAnchor('batteryVolt', dash, {}), '');
  assert.strictEqual(ctx.cardChartAnchor('windSpeed', dash, {}), '');
  assert.strictEqual(ctx.cardChartAnchor('rainMm', { charts: [] }, {}), '');
  assert.strictEqual(ctx.cardChartAnchor('temp', null, null), '');
});

test('Sun & UV card: with light the big number is W/m2 (lx / 126.7), without light the UV index labelled UVI', () => {
  const c2 = {};
  vm.createContext(c2);
  vm.runInContext('function has(v) { return v !== undefined && v !== null; }' + pick(/var LUX_PER_WM2 = [^\n]*\n/, 'LUX') + pick(/function sunCardMain\([\s\S]*?\n}\n/, 'sunCardMain'), c2);
  assert.deepStrictEqual({ ...c2.sunCardMain({ lightLux: 63350, uvIndex: 3.2 }, 3.2) }, { num: '500', unit: ' W/m²' });
  assert.deepStrictEqual({ ...c2.sunCardMain({ lightLux: 0 }, null) }, { num: '0', unit: ' W/m²' });
  assert.deepStrictEqual({ ...c2.sunCardMain({ uvIndex: 4.26 }, 4.26) }, { num: '4.3', unit: ' UVI' });
  assert.deepStrictEqual({ ...c2.sunCardMain({}, null) }, { num: '--', unit: '' });
  assert.ok(/'UVI ' \+ current\.uvIndex\.toFixed\(1\)/.test(src), 'UV index on the small line when light is the big number');
});
