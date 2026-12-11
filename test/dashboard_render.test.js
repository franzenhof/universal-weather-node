// The whole dashboard script run against the API examples (docs/api/examples): the page loads /api/dashboard + /api/history +
// /api/data, builds the charts from the dashboard list and renders without an error (a stubbed DOM; no browser).
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const root = path.join(__dirname, '..');
const src = fs.readFileSync(path.join(root, 'include', 'chart_page.h'), 'utf8');
const ex = (dir, n) => JSON.parse(fs.readFileSync(path.join(root, 'docs/api/examples', dir, n), 'utf8'));
function stub() {
  const f = function () {};
  return new Proxy(f, {
    get(t, k) { if (k === Symbol.toPrimitive) return () => ''; if (k === 'length') return 0; if (k === 'then') return undefined; if (k === 'clientWidth') return 800; return stub(); },
    apply() { return stub(); }, set() { return true; }, construct() { return stub(); },
  });
}
async function run(dir, hash) {
  const body = src.match(/<script>([\s\S]*)<\/script>/)[1].replace("empty.textContent = t('failedLoad') + e;", 'errors.push(e && e.stack);');
  const store = {}, errors = [];
  const ctx = {
    console, errors, setTimeout: () => 0, setInterval: () => 0, clearTimeout() {}, clearInterval() {}, requestAnimationFrame: () => 0,
    localStorage: { getItem: (k) => store[k] ?? null, setItem: (k, v) => { store[k] = v; }, removeItem() {} },
    navigator: { language: 'en' }, location: { hash: hash || '', pathname: '/', search: '', hostname: 'x' }, history: { pushState() {} },
    document: stub(), EventSource: function () { return stub(); }, URL: { createObjectURL() {}, revokeObjectURL() {} }, Blob: function () {},
    addEventListener() {}, matchMedia: () => stub(), scrollTo() {}, devicePixelRatio: 1, isSecureContext: false, innerWidth: 900,
    getComputedStyle: () => ({ getPropertyValue: () => '#888' }),
    fetch: (u) => {
      u = String(u);
      const f = u.startsWith('/api/history/') ? { ok: true } : u.startsWith('/api/history') ? ex(dir, 'history-24h.json') : u.startsWith('/api/dashboard') ? ex(dir, 'dashboard.json') :
        u.startsWith('/api/data') ? ex(dir, 'data.json') : u.startsWith('/api/info') ? ex(dir, 'info.json') : u.startsWith('/api/records') ? ex(dir, 'records.json') : {};
      return Promise.resolve({ ok: true, headers: { get: () => null }, text: () => Promise.resolve(JSON.stringify(f)), json: () => Promise.resolve(f) });
    },
  };
  ctx.window = ctx; ctx.self = ctx;
  vm.createContext(ctx);
  vm.runInContext(body, ctx);
  for (let i = 0; i < 50 && !Object.keys(vm.runInContext('chartState', ctx)).length && !errors.length; i++) await new Promise((r) => setTimeout(r, 20));
  return { ctx, errors };
}

for (const dir of ['pcb-v2-full', 'pcb-v2-imperial', 'ecowitt-ws90-wh31-wh51-wh57', 'heltec-v4-wireless']) {
  test('the page renders ' + dir + ' from /api/dashboard + /api/history', async () => {
    const { ctx, errors } = await run(dir);
    assert.deepStrictEqual(errors, []);
    const dash = ex(dir, 'dashboard.json'), hist = ex(dir, 'history-24h.json');
    const have = new Set(hist.values.filter((v) => v.v.some((x) => x !== null)).map((v) => v.ref));
    const expected = dash.charts.filter((c) => c.curves.some((k) => have.has(k.ref))).length;
    const states = vm.runInContext('Object.keys(chartState).length', ctx);
    assert.strictEqual(states, expected, 'one drawn chart per dashboard chart that has data');
    assert.strictEqual(vm.runInContext('CHARTS.length', ctx), dash.charts.length);
  });
}

// TODO 44: the wireless sensor cards in ★ order (slot), then the received ones by radio ID - not in reception order
test('wireless sensors: ★ by number, then the others by radio ID', async () => {
  const { ctx, errors } = await run('heltec-v4-wireless');
  assert.deepStrictEqual(errors, []);
  ctx.L = [{ id: 'C1', mine: false }, { id: '300000AA', mine: true, slot: 3 }, { id: 'A0', mine: false }, { id: '100', mine: true, slot: 1 },
    { id: '2B', mine: true, slot: 2 }, { id: '1F', mine: false }];
  assert.deepStrictEqual(vm.runInContext('rfOrder(L).map(function (s) { return s.id; })', ctx), ['100', '2B', '300000AA', '1F', 'A0', 'C1']);
  assert.deepStrictEqual(vm.runInContext('L.map(function (s) { return s.id; })', ctx)[0], 'C1', 'the data itself stays as delivered');
});

// Records per value (4.1.0): /api/records values[] converted by their quantity like the cards, the table renders
test('records of other values: unit conversion by quantity', async () => {
  const { ctx, errors } = await run('pcb-v2-full');
  assert.deepStrictEqual(errors, []);
  vm.runInContext("var V = { quantity: 'temperature', unit: 'C', decimals: 1 }, I = UNIT_TARGETS.imperial, Mt = UNIT_TARGETS.metric;", ctx);
  assert.strictEqual(vm.runInContext("recConv(V, I).f(30)", ctx), '86.0');
  assert.strictEqual(vm.runInContext("recConv(V, I).u", ctx), '°F');
  assert.strictEqual(vm.runInContext("recConv(V, Mt).f(30)", ctx), '30.0');
  assert.strictEqual(vm.runInContext("recConv({ quantity: 'wind_speed', unit: 'm/s', decimals: 1 }, I).f(10)", ctx), '22.4');
  assert.strictEqual(vm.runInContext("recConv({ quantity: 'precipitation', unit: 'mm', decimals: 1 }, I).f(25.4)", ctx), '1.00');
  assert.strictEqual(vm.runInContext("recConv({ quantity: 'co2', unit: 'ppm', decimals: 0 }, I).f(612.4) + ' ' + recConv({ quantity: 'co2', unit: 'ppm', decimals: 0 }, I).u", ctx), '612 ppm');
  vm.runInContext("lastRecords = { valid: true, tempUnit: 'C', today: {}, yesterday: {}, month: {}, year: {}, allTime: {}, values: [{ ref: '@L1.temp', name: 'wn38.temp', quantity: 'temperature', unit: 'C', decimals: 1, today: { max: { value: 41.5, time: '2026-07-01T12:00:00Z' } }, yesterday: {}, month: {}, year: {}, allTime: {} }] }; renderRecords();", ctx);
});
