// Dashboard charts: /api/dashboard + /api/history values[] -> chart models (include/chart_page.h buildCharts()), the flat card fields
// (histByValue()), the axes drawChart() draws (left / right per unit), remove-by-reference. The functions are taken from the page script.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const src = fs.readFileSync(path.join(__dirname, '..', 'include', 'chart_page.h'), 'utf8');

function fn(name) {
  const m = src.match(new RegExp('function ' + name + '\\([\\s\\S]*?\\n}\\n'));
  assert.ok(m, name + ' found');
  return m[0];
}
function stmt(name) {
  const m = src.match(new RegExp('var ' + name + ' = [\\s\\S]*?;\\n'));
  assert.ok(m, name + ' found');
  return m[0];
}
function load(unitPref) {
  const calls = [];
  const ctx = {
    unitPref, calls, UNIT_TARGETS: { metric: { tempUnit: 'C', windUnit: 'm/s', rainRateUnit: 'mm/h', rainUnit: 'mm', pressureUnit: 'hPa' },
                                   imperial: { tempUnit: 'F', windUnit: 'mph', rainRateUnit: 'in/h', rainUnit: 'in', pressureUnit: 'inHg' } },
    t: (k) => '<' + k + '>', has: (v) => v !== null && v !== undefined, esc: (x) => x,
    timeMode: 'relative', hoverIdx: null, cssVar: () => '#888', withAlpha: () => '#888', nightShade() {}, timeTicks: () => [], xAxisLabel: () => 'x',
    fetch: () => Promise.resolve({ ok: false }), lastRenderSig: null,
    setupHiDpi() {
      const c = { textAlign: 'left' };
      for (const k of ['beginPath', 'moveTo', 'lineTo', 'stroke', 'fill', 'closePath', 'save', 'restore', 'setLineDash', 'arc', 'fillRect'])
        c[k] = (...a) => calls.push([k, ...a]);
      c.fillText = (txt, x, y) => calls.push(['fillText', txt, x, y, c.textAlign]);
      c.measureText = () => ({ width: 30 });
      c.createLinearGradient = () => ({ addColorStop() {} });
      return c;
    },
  };
  vm.createContext(ctx);
  vm.runInContext([
    fn('convTemp'), fn('convWind'), fn('convMm'), fn('convPressure'),
    stmt('STATION_FIELDS'), stmt('STATION_UNITS'), 'var DASH = { charts: [] }, dashText = "";', fn('unitCode'), fn('dashRoleRefs'), fn('histByValue'),
    fn('unitConv'), stmt('LABEL_KEYS'), stmt('AUTO_COLORS'), fn('curveOf'), fn('chartTitleShow'), fn('buildCharts'), fn('rmValues'), fn('drawChart'),
  ].join('\n'), ctx);
  return ctx;
}

const age = [600, 300, 0];
const hist = {
  apiVersion: 1, range: '24h', res: '5m', bucketSec: 300, nowEpoch: 1000, ageSec: age,
  values: [
    { ref: 'station.temp', name: 'station.temp', quantity: 'temperature', unit: '°C', decimals: 1, kind: 'measurement', agg: 'mean', zero: false, v: [10, 20, null], min: [9, 18, null], max: [11, 22, null] },
    { ref: 'station.dew', name: 'station.dew', quantity: 'temperature', unit: '°C', decimals: 1, kind: 'measurement', agg: 'mean', zero: false, v: [5, 6, 7] },
    { ref: 'station.hum', name: 'station.hum', quantity: 'humidity', unit: '%', decimals: 0, kind: 'measurement', agg: 'mean', zero: false, v: [50, 60, 70] },
    { ref: 'station.wind', name: 'station.wind', quantity: 'wind_speed', unit: 'm/s', decimals: 1, kind: 'wind_speed', agg: 'mean', zero: true, v: [1, 2, 3] },
    { ref: 'station.gust', name: 'station.gust', quantity: 'wind_speed', unit: 'm/s', decimals: 1, kind: 'wind_speed', agg: 'max', zero: true, v: [2, 4, 6] },
    { ref: 'station.dir', name: 'station.dir', quantity: 'direction', unit: '', decimals: 0, kind: 'direction', agg: 'mean', zero: false, v: [90, 180, 270] },
    { ref: 'station.rain', name: 'station.rain', quantity: 'precipitation', unit: 'mm', decimals: 2, kind: 'counter', agg: 'sum', zero: true, v: [0.2, 0, 0.4] },
    { ref: '@LBAT001.volt', name: 'bat.volt', quantity: 'voltage', unit: 'V', decimals: 2, kind: 'measurement', agg: 'mean', zero: false, v: [3.9, 3.95, 4.0] },
    { ref: '@LDS1001.temp', name: 'ds1.temp', quantity: 'temperature', unit: '°C', decimals: 1, kind: 'measurement', agg: 'mean', zero: false, v: [1, 2, 3] },
    { ref: '@LGAR001.moist', name: 'garden.moist', quantity: 'soil_moisture', unit: '%', decimals: 0, kind: 'measurement', agg: 'mean', zero: true, v: [30, 31, 32] },
  ],
};
const dash = {
  charts: [
    { title: '@temperature', zero: false, curves: [
      { ref: 'station.temp', color: '#e2694f', axis: 0, unit: '°C', name: 'station.temp', bars: false, band: true },
      { ref: 'station.dew', color: '#4f86c6', axis: 0, unit: '°C', name: 'station.dew', bars: false, band: false },
      { ref: 'station.hum', color: '#4aa8e0', axis: 1, unit: '%', name: 'station.hum', bars: false, band: false }] },
    { title: '@windChart', zero: true, curves: [
      { ref: 'station.wind', color: '#4a90d9', axis: 0, unit: 'm/s', name: 'x', bars: false, band: false },
      { ref: 'station.gust', color: '#a468c9', axis: 0, unit: 'm/s', name: 'x', bars: false, band: false }] },
    { title: '@rainAmount', zero: true, curves: [{ ref: 'station.rain', color: '#2f6690', axis: 0, unit: 'mm', name: 'x', bars: true, band: false }] },
    { title: '@battery', zero: false, curves: [{ ref: '@LBAT001.volt', color: '#e0a63e', axis: 0, unit: 'V', name: 'bat.volt', bars: false, band: false }] },
    { title: '@ds18b20Chart', zero: false, curves: [{ ref: '@LDS1001.temp', color: '#c96fa8', axis: 0, unit: '°C', name: 'ds1.temp', bars: false, band: false }] },
    { title: 'My own', group: 'g', zero: false, curves: [{ ref: '@LGONE01.x', color: '#000000', axis: 0, unit: '', name: 'x', bars: false, band: false }] },
  ],
};

test('charts follow the dashboard: curves, colours, order, titles, axes', () => {
  const c = load('metric');
  const m = c.buildCharts(dash, hist, null);
  assert.deepStrictEqual(Array.from(m, (x) => x.id), ['d0', 'd1', 'd2', 'd3', 'd4', 'd5']);
  assert.strictEqual(m[0].title, '<temperature>');
  assert.strictEqual(m[5].title, 'My own');
  assert.deepStrictEqual(Array.from(m[0].curves, (k) => [k.ref, k.color, k.axis, k.label]),
    [['station.temp', '#e2694f', 0, '<temperature>'], ['station.dew', '#4f86c6', 0, '<dewPoint>'], ['station.hum', '#4aa8e0', 1, '<humidity>']]);
  assert.deepStrictEqual(Array.from(m[0].curves[0].lo), [9, 18, null]);   // the band of the curve that asked for it
  assert.strictEqual(m[0].curves[1].lo, null);
  assert.strictEqual(m[2].curves[0].bars, true);
  assert.strictEqual(m[3].curves[0].unit, 'V');
  assert.strictEqual(m[4].curves[0].data[2], 3);          // the DS18B20 probe has its data
  assert.strictEqual(m[5].curves.length, 0);              // a curve of an unknown value: no data, the chart is hidden by render()
});

test('the imperial unit system converts every curve by its unit', () => {
  const c = load('imperial');
  const m = c.buildCharts(dash, hist, null);
  assert.strictEqual(m[0].curves[0].unit, '°F');
  assert.strictEqual(Math.round(m[0].curves[0].data[0] * 10) / 10, 50);
  assert.strictEqual(m[1].curves[0].unit, 'mph');
  assert.ok(Math.abs(m[1].curves[1].data[2] - 6 * 2.23694) < 0.01);
  assert.strictEqual(m[2].curves[0].unit, 'in');
  assert.strictEqual(m[2].curves[0].decimals, 2);
  assert.strictEqual(m[0].curves[2].unit, '%');           // not converted
});

test("the sensor page adds the sensor's recorded values that no chart shows", () => {
  const c = load('metric');
  const m = c.buildCharts(dash, hist, 'LGAR001');
  assert.strictEqual(m.length, 7);
  assert.strictEqual(m[6].id, 'x@LGAR001.moist');
  assert.strictEqual(m[6].title, 'garden.moist');
  assert.strictEqual(c.buildCharts(dash, hist, 'LBAT001').length, 6);   // that value is on a chart already
});

test('the flat card fields come from the station values and the default charts', () => {
  const c = load('metric');
  vm.runInContext('DASH = ' + JSON.stringify(dash), c);
  const f = c.histByValue(hist);
  assert.deepStrictEqual(Array.from(f.temp), [10, 20, null]);
  assert.deepStrictEqual(Array.from(f.tempMin), [9, 18, null]);
  assert.deepStrictEqual(Array.from(f.humidityPct), [50, 60, 70]);
  assert.strictEqual(f.tempUnit, 'C');
  assert.strictEqual(f.windUnit, 'm/s');
  assert.deepStrictEqual(Array.from(f.batteryVolt), [3.9, 3.95, 4.0]);
  assert.deepStrictEqual(Array.from(f.ds18b20_0), [1, 2, 3]);
  assert.deepStrictEqual(Array.from(f.dewPoint), [5, 6, 7]);
  assert.ok(f.values.length === hist.values.length);
});

test('remove-by-reference: every curve but the rain total', () => {
  const c = load('metric');
  const m = c.buildCharts(dash, hist, null);
  assert.deepStrictEqual(Array.from(c.rmValues({}, { series: m[0].curves }), (v) => v.value), ['station.temp', 'station.dew', 'station.hum']);
  assert.strictEqual(c.rmValues({}, { series: m[2].curves }).length, 0);
  // a curve derived in the browser (the W/m2 twin of a lux curve) is not stored: not offered
  const lux = { ref: 'station.lux', label: 'lx', data: [1, 2] };
  assert.deepStrictEqual(Array.from(c.rmValues({}, { series: [lux, Object.assign({}, lux, { ref: 'station.lux#wm2', derived: true })] }), (v) => v.value), ['station.lux']);
});

test('drawChart: the right axis holds the curves with axis 1, each axis its own scale', () => {
  const c = load('metric');
  const m = c.buildCharts(dash, hist, null);
  const series = m[0].curves.map((s) => Object.assign({}, s));
  const canvas = { clientWidth: 600 };
  c.drawChart(canvas, { ageSec: age, series, anchorMs: 1e9, minZero: false, range: '24h', bucketSec: 300, cmp: null, shiftMs: 0 });
  const labels = c.calls.filter((x) => x[0] === 'fillText' && /^-?\d+(\.\d+)?$/.test(x[1]));
  const right = labels.filter((x) => x[4] === 'right' && x[2] === 598), left = labels.filter((x) => x[4] === 'left' && x[2] === 2);
  assert.strictEqual(right.length, 5);
  assert.strictEqual(left.length, 5);
  assert.strictEqual(right[0][1], '70');       // humidity 50..70 on the right axis
  assert.strictEqual(right[4][1], '50');
  assert.strictEqual(left[0][1], '22.0');      // temperature: the band's maximum widens the axis (dew point 5 .. band max 22)
  assert.ok(Number(left[4][1]) <= 5);
  // without a right-axis curve no right labels
  c.calls.length = 0;
  c.drawChart(canvas, { ageSec: age, series: [series[0], series[1]], anchorMs: 1e9, minZero: false, range: '24h', bucketSec: 300, cmp: null, shiftMs: 0 });
  assert.strictEqual(c.calls.filter((x) => x[0] === 'fillText' && /^-?\d/.test(x[1]) && x[4] === 'right' && x[2] === 598).length, 0);
});

test('the dashboard script has no leftovers of the series / adapter', () => {
  assert.ok(!/syncSeriesCharts|dewPointC|SERIES_COLORS|loadDashTitles/.test(src));
  assert.ok(!/\.series\.forEach\(function \(x\)/.test(src));
});
