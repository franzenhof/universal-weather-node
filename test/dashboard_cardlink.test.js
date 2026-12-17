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
