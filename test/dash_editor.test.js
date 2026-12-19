// The dashboard editor of the settings page (include/dash_editor.h, PURE-BEGIN .. PURE-END) and the dashboard's side of it
// (include/chart_page.h: automatic title, chart anchors). Pure functions only, run in a vm like dashboard_spark.test.js.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const ed = fs.readFileSync(path.join(__dirname, '..', 'include', 'dash_editor.h'), 'utf8');
const pure = ed.match(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/);
assert.ok(pure, 'PURE block found');
const E = {};
vm.createContext(E);
vm.runInContext(pure[1], E);

const page = fs.readFileSync(path.join(__dirname, '..', 'include', 'chart_page.h'), 'utf8');
const fn = (name) => { const m = page.match(new RegExp('function ' + name + '\\([\\s\\S]*?\\n}\\n')); assert.ok(m, name); return m[0]; };
const D = {};
vm.createContext(D);
vm.runInContext(fn('chartTitleShow') + page.match(/var QUANTITY_TITLE = [^\n]*\n/)[0] + fn('chartAutoTitle') + 'function chartAnchorId(id) { return /^d\\d+$/.test(id) ? \'chart-\' + id.slice(1) : \'\'; }', D);

const QN = { temperature: 'Temperature', humidity: 'Humidity', number: 'Number' };
const P = [['temperature', 'Temperature'], ['windChart', 'Wind speed / gust'], ['lightChart', 'Light / radiation']];

test('automatic title: the quantity name when all curves share one, else the names joined', () => {
  assert.strictEqual(E.dashAutoTitle([{ q: 'temperature', name: 'garten.temp' }, { q: 'temperature', name: 'station.dew' }], QN), 'Temperature');
  assert.strictEqual(E.dashAutoTitle([{ q: 'temperature', name: 'garten.temp' }, { q: 'humidity', name: 'garten.hum' }], QN), 'garten.temp · garten.hum');
  assert.strictEqual(E.dashAutoTitle([{ q: 'number', name: 'a.x' }, { q: 'number', name: 'a.y' }], QN), 'a.x · a.y');   // a plain number has no quantity name
  assert.strictEqual(E.dashAutoTitle([{ q: 'co2', name: 'k.co2' }], QN), 'k.co2');                                            // no name known for the quantity
  assert.strictEqual(E.dashAutoTitle([], QN), '');
});

test('the dashboard builds the same automatic title (translated quantity names)', () => {
  const t = (k) => ({ temperature: 'Temperatur', rainAmount: 'Niederschlag', wind: 'Wind' }[k] || k);
  assert.strictEqual(D.chartAutoTitle([{ q: 'temperature', label: 'a' }, { q: 'temperature', label: 'b' }], t), 'Temperatur');
  assert.strictEqual(D.chartAutoTitle([{ q: 'precipitation', label: 'a' }], t), 'Niederschlag');
  assert.strictEqual(D.chartAutoTitle([{ q: 'temperature', label: 'a' }, { q: 'humidity', label: 'b' }], t), 'a · b');
  assert.strictEqual(D.chartAutoTitle([{ q: 'voltage', label: 'bat' }], t), 'bat');
  assert.strictEqual(D.chartAutoTitle([], t), '');
});

test('colours: the next palette colour not used in the chart', () => {
  assert.strictEqual(E.dashNextColor([]), E.DPAL[0]);
  assert.strictEqual(E.dashNextColor([E.DPAL[0], E.DPAL[1]]), E.DPAL[2]);
  assert.strictEqual(E.dashNextColor([E.DPAL[1]]), E.DPAL[0]);                       // a freed colour comes back first
  assert.strictEqual(E.dashNextColor(E.DPAL.slice()), E.DPAL[0]);                    // all used: start again
  assert.strictEqual(E.dashNextColor(['#123456']), E.DPAL[0]);
});

test('units: curves with the same unit share an axis, a third unit is detected', () => {
  let u = E.dashUnitsOf(['°C', '°C', '%']);
  assert.deepStrictEqual(Array.from(u.axis), [0, 0, 1]);
  assert.strictEqual(u.n, 2);
  u = E.dashUnitsOf(['°C', '%', 'hPa', '%']);
  assert.deepStrictEqual(Array.from(u.axis), [0, 1, 2, 1]);
  assert.strictEqual(u.n, 3);                                                         // the editor marks the third unit's curves
  assert.strictEqual(E.dashUnitsOf([]).n, 0);
});

test('titles: a translated preset is stored as its @ key and shown translated, no @ key is ever shown', () => {
  assert.strictEqual(E.dashTitleStore('Temperature', P), '@temperature');
  assert.strictEqual(E.dashTitleStore('  wind speed / gust ', P), '@windChart');
  assert.strictEqual(E.dashTitleStore('My chart', P), 'My chart');
  assert.strictEqual(E.dashTitleStore('', P), '');                                   // empty = automatic title
  assert.strictEqual(E.dashTitleShow('@windChart', P), 'Wind speed / gust');
  assert.strictEqual(E.dashTitleShow('@unknown', P), '');
  assert.strictEqual(E.dashTitleShow('My chart', P), 'My chart');
});

test('titles: "@key free text" shows the translated key plus the text, an unedited title keeps its stored form, an edited one is plain text', () => {
  assert.strictEqual(E.dashTitleShow('@temperature (BME280)', P), 'Temperature (BME280)');
  assert.strictEqual(E.dashTitleShow('@temperature', P), 'Temperature');
  const c = { o: '@temperature (BME280)', s: 'Temperature (BME280)', t: 'Temperature (BME280)' };
  assert.strictEqual(E.dashTitleOut(c, P), '@temperature (BME280)');
  c.t = 'Temperature (garden)';
  assert.strictEqual(E.dashTitleOut(c, P), 'Temperature (garden)');
  assert.strictEqual(E.dashTitleOut({ o: '', s: '', t: 'Humidity' }, P), 'Humidity');
  const t = (k) => ({ temperature: 'Temperatur' }[k] || k);
  assert.strictEqual(D.chartTitleShow('@temperature (BME280)', t), 'Temperatur (BME280)');
  assert.strictEqual(D.chartTitleShow('@temperature', t), 'Temperatur');
  assert.strictEqual(D.chartTitleShow('Plain @ text', t), 'Plain @ text');
});

test('moves: up and down for charts and curves, the ends stay', () => {
  const a = [1, 2, 3];
  assert.strictEqual(E.dashMove(a, 0, -1), false);
  assert.strictEqual(E.dashMove(a, 2, 1), false);
  assert.strictEqual(E.dashMove(a, 1, 1), true);
  assert.deepStrictEqual(a, [1, 3, 2]);
  assert.strictEqual(E.dashMove(a, 2, -1), true);
  assert.deepStrictEqual(a, [1, 2, 3]);
});

test('preview request and the history field of a value', () => {
  assert.strictEqual(E.dashPreviewUrl(['station.temp', '@L3F9A2C.hum']), '/api/history?range=24h&v=station.temp,%40L3F9A2C.hum');
  assert.strictEqual(E.dashHistField('@L3F9A2C.temp'), 'vh_L3F9A2C_temp');
  assert.strictEqual(E.dashHistField('station.temp'), 'vh_station_temp');
});

test('views of a curve: the recordable views of the kind, the stored ref', () => {
  const VW = [['avg10m', 13, 1, 'Mean 10 min'], ['gust10m', 8, 1, 'Gust 10 min'], ['min_today', 15, 0, 'Min today'], ['rate', 2, 0, 'Rate'], ['trend1h', 9, 2, 'Trend 1 h'], ['today', 2, 0, 'Today']];
  assert.deepStrictEqual(E.dashViews(VW, 3).map((w) => w[0]), ['avg10m', 'gust10m', 'trend1h']);   // wind speed (kind 3): the mean, the gust, the trend - not today's minimum
  assert.deepStrictEqual(E.dashViews(VW, 1).map((w) => w[0]), ['rate']);                         // counter: the rate only
  assert.deepStrictEqual(E.dashViews(VW, 0).map((w) => w[0]), ['avg10m', 'trend1h']);
  assert.strictEqual(E.dashRef({ r: '@L3F9A2C.rain', w: 'rate' }), '@L3F9A2C.rain.rate');
  assert.strictEqual(E.dashRef({ r: 'station.hum', w: '' }), 'station.hum');
  assert.strictEqual(E.dashHistField('@L3F9A2C.rain.rate'), 'vh_L3F9A2C_rain.rate');           // id (7) + _ + key with the view
});

test('cards as posted: keys in order, an off card with a leading minus (dashCardsParse in the firmware reads it)', () => {
  assert.strictEqual(E.dashCardsOut([['windSpeed', 1], ['rainMm', 0]]), 'windSpeed,-rainMm');
  assert.strictEqual(E.dashCardsOut([]), '');
});

test('the dashboard: the fixed Ext. temp probe card is gone, the cards follow DASH.cards (order, off)', () => {
  assert.ok(!/key: 'ds18b20_0'/.test(page));
  assert.match(page, /DASH\.cards\.indexOf\(c\.key\)/);
  assert.match(page, /style\.order = cardIdx/);
});

test('light hint: only when station.lux has a value now and is recordable but not in the history', () => {
  const v = (flags, now) => [['station.temp', 'temp', 0, 'temperature', 65, 1, '21', -1, 15, ''], ['station.lux', 'lux', 0, 'illuminance', flags, 1, now, -1, 15, '']];
  assert.strictEqual(E.dashLuxUnrecorded(v(64, '45 klx')), true);
  assert.strictEqual(E.dashLuxUnrecorded(v(65, '45 klx')), false);      // recorded
  assert.strictEqual(E.dashLuxUnrecorded(v(64, '&ndash;')), false);     // no value received
  assert.strictEqual(E.dashLuxUnrecorded(v(64, '')), false);
  assert.strictEqual(E.dashLuxUnrecorded(v(0, '45 klx')), false);       // cannot be recorded
  assert.strictEqual(E.dashLuxUnrecorded(v(64, '45 klx').slice(0, 1)), false);   // no light value at all
});

test('chart anchors: /#chart-<n> for the dashboard charts only', () => {
  assert.strictEqual(D.chartAnchorId('d0'), 'chart-0');
  assert.strictEqual(D.chartAnchorId('d12'), 'chart-12');
  assert.strictEqual(D.chartAnchorId('x@L3F9A2C.temp'), '');
  assert.match(page, /\^#chart-\(\\d\+\)\$/);                                         // the dashboard reads the hash and scrolls to it
});

// ---- the editor itself, on a small fake DOM: it builds collapsed cards, expands one, adds a curve, moves, removes and posts ----
function fakeDom() {
  const byId = {};
  const mk = (tag) => {
    const n = {
      tag, children: [], attrs: {}, parentNode: { insertBefore() {} }, style: {}, value: '', innerHTML: '', _text: '', classList: { add() {}, remove() {}, toggle() {} },
      setAttribute(k, v) { this.attrs[k] = v; }, appendChild(c) { this.children.push(c); return c; },
      removeChild(c) { this.children = this.children.filter((x) => x !== c); }, remove() {}, addEventListener(t, f) { (this.l = this.l || {})[t] = f; },
      querySelectorAll() { return []; }, querySelector() { return null; }, dispatchEvent() {},
      get firstChild() { return this.children[0]; }, get lastChild() { return this.children[this.children.length - 1]; },
      set textContent(v) { this.children = []; this._text = String(v); }, get textContent() { return this._text + this.children.map((c) => c.textContent).join(''); },
    };
    return n;
  };
  const doc = {
    createElement: mk, createTextNode: (t) => { const n = mk('#text'); n._text = t; return n; },
    getElementById: (id) => byId[id] || (byId[id] = mk('div')), body: mk('body'), querySelector: () => null,
  };
  return { doc, byId };
}
const all = (n, out = []) => { out.push(n); (n.children || []).forEach((c) => all(c, out)); return out; };

test('editor: cards, expand, curve, moves, remove, post fields', () => {
  const { doc, byId } = fakeDom();
  const ctx = { document: doc, Event: function () {}, fetch: () => Promise.resolve({ ok: false }), encodeURIComponent };
  vm.createContext(ctx);
  const raw = ed.match(/R"JS\(([\s\S]*?)\)JS"/)[1];
  const vu = fs.readFileSync(path.join(__dirname, '..', 'include', 'views_ui.h'), 'utf8').match(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/)[1];   // the view helpers of the page
  const esc = fs.readFileSync(path.join(__dirname, '..', 'include', 'vals_table.h'), 'utf8').match(/function valsEsc[^\n]*\n/)[0];
  ctx.VIEWS = [['avg10m', 13, 1, 'Mean 10 min'], ['gust10m', 8, 1, 'Gust 10 min'], ['rate', 2, 0, 'Rate'], ['trend1h', 9, 2, 'Trend 1 h'], ['today', 2, 0, 'Today']];
  vm.runInContext(esc + vu + raw + '\nthis.dashEditor = dashEditor;', ctx);
  const L = { n: '- value -', a: 'automatic title', g: 'Group', ac: '+ Curve', x: 'Remove', u: 'Up', dn: 'Down', h: '(history on)', hn: 'history: {0} KB', u3: 'two units', s: 'Show', p: 'none', l: 'left', r: 'right' };
  // VALS entries: [ref, key, sensor index, quantity, flags (1 history, 64 recordable), cost KB, now, agg, allowed, note]
  const V = [['station.temp', 'temp', 0, 'temperature', 65, 1, '', -1, 15, ''], ['station.hum', 'hum', 0, 'humidity', 65, 1, '', -1, 15, ''],
    ['@L3F9A2C.temp', 'temp', 1, 'temperature', 64, 2, '', -1, 15, ''], ['@L3F9A2C.junk', 'junk', 1, 'number', 0, 0, '', -1, 0, ''],
    ['@L3F9A2C.wind', 'wind', 1, 'speed', 64 + 32768 + (3 << 12), 1, '', -1, 15, ''], ['@L3F9A2C.rain', 'rain', 1, 'precipitation', 65 + 32768 + (1 << 12), 1, '', -1, 15, '']];
  ctx.dashEditor({ V, S: [['station', 'station'], ['garten', 'garten \u00b7 Beet']], QU: { temperature: '°C', humidity: '%' }, QN: { temperature: 'Temperature', humidity: 'Humidity' }, P, L,
    K: [['humidityPct', 1], ['pressureQnh', 0], ['batteryVolt', 1]], KL: { humidityPct: 'Humidity', pressureQnh: 'Pressure', batteryVolt: 'Battery' },
    D: [['@temperature', '', [['station.temp', '#e2694f'], ['station.hum', '#4f86c6']]], ['', 'G', [['station.temp', '#111111']]], ['', 'V', [['@L3F9A2C.rain.rate', '#222222']]]] });
  const E1 = byId.dashed;
  // the cards list: a row per card (name, box, arrows); the box and the arrows change what is posted
  const K1 = byId.dashk;
  assert.strictEqual(K1.children.length, 3);
  assert.match(K1.children[1].textContent, /Pressure/);
  assert.strictEqual(all(K1.children[1]).filter((n) => n.attrs && n.attrs.type === 'checkbox')[0].checked, false);
  all(K1.children[2]).filter((n) => n.tag === 'button')[0].onclick({ stopPropagation() {} });                  // battery up
  assert.match(byId.dashk.children[1].textContent, /Battery/);
  const cb0 = all(byId.dashk.children[0]).filter((n) => n.attrs && n.attrs.type === 'checkbox')[0];
  cb0.checked = false; cb0.onchange();                                                  // humidity off
  assert.strictEqual(E1.children.length, 3);
  assert.match(E1.children[2].children[0].textContent, /garten\.rain\.rate/);                    // a curve of a view: the name carries the view
  const card0 = E1.children[0], head0 = card0.children[0];
  assert.match(head0.textContent, /Temperature/);                                    // the preset key shows its text
  assert.match(head0.textContent, /left °C · right %/);                    // axes: left and right unit
  assert.ok(!/@/.test(head0.textContent));
  assert.match(E1.children[1].children[0].textContent, /Temperature/);               // empty title: the automatic title
  head0.onclick();                                                                   // expand
  const open = byId.dashed.children[0];
  const sels = all(open).filter((n) => n.tag === 'select');
  assert.strictEqual(sels.length, 2);
  assert.match(sels[0].innerHTML, /optgroup label="garten \u00b7 Beet"/);                  // grouped by sensor
  assert.match(sels[0].innerHTML, /temp \(\u00b0C\) \(history on\)/);                      // a value without history is marked
  assert.ok(!/junk/.test(sels[0].innerHTML));                                          // a value that cannot be recorded is not offered
  // a curve of a view: the view select next to the value select, only the recordable views of the kind
  E1.children[2].children[0].onclick();
  const vsel = all(byId.dashed.children[2]).filter((n) => n.tag === 'select');
  assert.strictEqual(vsel.length, 2);
  assert.deepStrictEqual(vsel[1].children.map((n) => n.attrs.value), ['', 'rate']);   // a counter: the rate only
  assert.strictEqual(vsel[1].value, 'rate');
  E1.children[2].children[0].onclick();
  const add = all(open).filter((n) => n.attrs && n.attrs.class === 'addbtn')[0];
  add.onclick();                                                                     // + Curve: the next palette colour
  const cols = all(byId.dashed.children[0]).filter((n) => n.attrs && n.attrs.type === 'color').map((n) => n.attrs.value);
  assert.strictEqual(cols.length, 3);
  assert.strictEqual(cols[2], E.dashNextColor([cols[0], cols[1]]));
  byId.dhaddc.onclick();                                                             // + Chart
  assert.strictEqual(byId.dashed.children.length, 4);
  // the post fields: the preset title is stored as its key, the new chart without curves is posted too (the server drops it)
  const form = byId.sform, hidden = [];
  const realAppend = form.appendChild.bind(form);
  form.appendChild = (n) => { hidden.push(n); return realAppend(n); };
  form.querySelectorAll = () => [];
  form.l.submit();
  const f = Object.fromEntries(hidden.map((n) => [n.attrs.name, n.value]));
  assert.strictEqual(f.dhn, 4);
  assert.strictEqual(f.dhcards, '-humidityPct,batteryVolt,-pressureQnh');
  assert.strictEqual(f.dh2c0, '@L3F9A2C.rain.rate');                                   // the view is part of the stored ref ...
  assert.strictEqual(f['vh_L3F9A2C_rain.rate'], '1');                                   // ... and its history is switched on with the save
  assert.strictEqual(f.dh0t, '@temperature');
  assert.strictEqual(f.dh0c0, 'station.temp');
  assert.strictEqual(f.dh0k2, cols[2]);
  assert.strictEqual(f.dh1t, '');
  assert.strictEqual(f.dh1g, 'G');
});

test('Light / radiation preset: offered while station.lux is recordable and in no chart yet', () => {
  const V = [['station.lux', 'lux', 0, 'illuminance', 64 | 0], ['station.uv', 'uv', 0, 'uv', 64]];
  assert.strictEqual(E.dashLightOffer(V, []), true);
  assert.strictEqual(E.dashLightOffer(V, [{ cs: [{ r: 'station.temp' }] }]), true);
  assert.strictEqual(E.dashLightOffer(V, [{ cs: [{ r: '' }, { r: 'station.lux' }] }]), false);   // already there
  assert.strictEqual(E.dashLightOffer([['station.uv', 'uv', 0, 'uv', 64]], []), false);           // no light value
  assert.strictEqual(E.dashLightOffer([['station.lux', 'lux', 0, 'illuminance', 0]], []), false); // not recordable
  assert.ok(/dashLightOffer\(C\.V,ch\)/.test(ed), 'button wired in the editor');
});

test('station light takes illuminance (lx) only: the select hint says so and names the lx-per-W/m2 setting, in every language', () => {
  for (const l of ['en', 'de', 'fr', 'es', 'pt']) {
    const j = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'i18n', l + '.json'), 'utf8'));
    assert.ok(j.set_light_source_hint.includes(j.set_sun_lux_factor), l + ': hint names the setting "' + j.set_sun_lux_factor + '"');
  }
});
