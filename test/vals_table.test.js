// The value list and the station value selects are built in the browser from the page's VALS data (include/vals_table.h,
// PURE-BEGIN .. PURE-END): the rows keep the field names of the form (vq_ / vh_ / va_ / vb_ + <internal ID>_<key>), a
// station select offers the sensors of data-s and the values of its quantity and keeps a stored choice that is not offered.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const src = fs.readFileSync(path.join(__dirname, '..', 'include', 'vals_table.h'), 'utf8');
const ctx = {};
vm.createContext(ctx);
for (const m of src.matchAll(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/g)) vm.runInContext(m[1], ctx);
// the whole scripts parse
for (const m of src.matchAll(/R"JS\(([\s\S]*?)\)JS"/g)) new vm.Script(m[1]);

const S = [['station', 'station'], ['garten', 'garten · Beet'], ['calc0', 'calc0']];
const QN = { temperature: 'Temperature', humidity: 'Humidity' };
const L = { st: 'Station values', cs: 'Computed values', lk: 'always on', bd: 'band', ch: 'chart', gs: 'Sensors', gv: 'Values', off: 'off' };
// [ref, key, sensor index, quantity, flags, cost KB, now, agg, allowed aggregations, note, outputs (a bit per output)]
const stationTemp = ['station.temp', 'temp', 0, 'temperature', 1 | 2 | 64 | 128, 3, '7.4&deg;C', -1, 15, '', 1 | 2 | 4 | 8 | 16];
const gartenTemp = ['@L3F9A2C.temp', 'temp', 1, 'temperature', 1 | 4 | 8 | 16 | 32 | 64, 2, '7.1&deg;C', 3, 15, '', 1 | 4];
const calc = ['@C000001.dew', 'dew', 2, 'temperature', 256 | 64, 2, '&ndash;', -1, 1, ''];
const dir = ['station.dir_text', 'dir_text', 0, 'number', 128 | 512, 0, '&ndash;', -1, 0, 'atan2(a, b)'];

test('ids: the field part of a reference', () => {
  assert.strictEqual(ctx.valsId('@L3F9A2C.temp'), 'L3F9A2C_temp');
  assert.strictEqual(ctx.valsId('station.temp'), 'station_temp');
});

test('a value row: the outputs as read-only badges, quantity select by key, history cell with aggregation, band, chart button and cost', () => {
  const h = ctx.valsRow(gartenTemp, S, QN, L);
  assert.match(h, /<small>MQTT &middot; InfluxDB<\/small>/);                              // read-only: the selection is made in the outputs
  assert.ok(!/name="vo_/.test(h));
  assert.match(h, /<select name="vq_L3F9A2C_temp" class="vqsel" data-v="temperature">/);  // the key, not an index
  assert.match(h, /name="vh_L3F9A2C_temp" checked/);
  assert.match(h, /<select name="va_L3F9A2C_temp" class="hsel" data-a="mean sum min max" data-v="max">/);
  assert.match(h, /name="vb_L3F9A2C_temp" checked/);
  assert.match(h, /name="dhnew" value="@L3F9A2C.temp"/);
  assert.match(h, /2 KB/);
  assert.match(h, /^<div class=\"vr\" data-r=\"@L3F9A2C.temp\"><span class=\"vk\">temp<\/span><span>7\.1&deg;C<\/span>/);
});

test('station rows: badges, always-on history, a formula as code', () => {
  let h = ctx.valsRow(stationTemp, S, QN, L);
  assert.match(h, /<small>MQTT &middot; HA &middot; InfluxDB &middot; \/metrics &middot; Loxone<\/small>/);
  assert.ok(!/name="vo_/.test(h) && !/class="vqsel"/.test(h));
  assert.match(h, /<input type="checkbox" checked disabled title="always on"><input type="hidden" name="vh_station_temp" value="1">/);
  h = ctx.valsRow(dir, S, QN, L);
  assert.match(h, /<code>atan2\(a, b\)<\/code>/);
  assert.ok(!/name="vh_/.test(h));                                                     // not recordable: an empty history cell
});

test('a network value: kind and input unit selects (the unit only where the quantity has several)', () => {
  const L2 = Object.assign({ kn: ['measurement', 'counter', 'direction', 'wind speed'] }, L);
  const net = ['@L3F9A2D.main_temp', 'main_temp', 1, 'temperature', 4 | 8 | 1024, 0, '55&deg;F', -1, 1, '', 0, 0, 1];
  let h = ctx.valsRow(net, S, QN, L2);
  assert.match(h, /<select name="vk_L3F9A2D_main_temp"><option value="0" selected>measurement<\/option><option value="1">counter/);
  assert.match(h, /<select name="vu_L3F9A2D_main_temp" class="vusel"><option value="0">\u00b0C<\/option><option value="1" selected>\u00b0F<\/option><\/select>/);
  const wind = ['@L3F9A2D.w', 'w', 1, 'wind_speed', 4 | 8 | 1024, 0, '3', -1, 1, '', 0, 3, 2];
  h = ctx.valsRow(wind, S, QN, L2);
  assert.match(h, /<option value="2" selected>km\/h<\/option>/);
  assert.match(h, /<option value="3" selected>wind speed<\/option>/);
  const hum = ['@L3F9A2D.h', 'h', 1, 'humidity', 4 | 8 | 1024, 0, '3', -1, 1, '', 0, 0, 0];
  h = ctx.valsRow(hum, S, QN, L2);
  assert.ok(!/vu_/.test(h) && /vk_/.test(h));                                           // a humidity has no other unit
  assert.ok(!/vk_/.test(ctx.valsRow(gartenTemp, S, QN, L2)));                            // radio values: no kind / unit selects
});

test('computed values: the quantity as text with a link, history without an aggregation choice', () => {
  const h = ctx.valsRow(calc, S, QN, L);
  assert.ok(!/class="vqsel"/.test(h));
  assert.match(h, /Temperature <a href="#compsens"/);
  assert.match(h, /<small>&ndash;<\/small>/);                                           // sent nowhere
  assert.ok(!/class="hsel"/.test(h));                                                  // one allowed aggregation: no select
});

test('sub-headers: the station and the sensors with name, source kind and value count', () => {
  const S2 = [['station', 'station'], ['garten', 'garten · Beet', 'r'], ['calc0', 'calc0', 'c']];
  const L2 = Object.assign({ k: { r: 'radio', c: 'computed' } }, L);
  assert.strictEqual(ctx.valsHead(0, S2, L2, 45), '<b>station</b> <span class="dim">Station values</span> <small class="dim tvcnt">45</small>');
  assert.strictEqual(ctx.valsHead(1, S2, L2, 2), '<b>garten</b> Beet <small class="dim">radio</small> <small class="dim tvcnt">2</small>');
  assert.strictEqual(ctx.valsHead(2, S2, L2, 1), '<b>calc0</b> <small class="dim">computed</small> <small class="dim tvcnt">1</small>');
});

test('the value list as a tree: the station open with its sub-groups, every sensor closed; every row is written (a closed node only hides it)', () => {
  const S2 = [['station', 'station'], ['garten', 'garten · Beet', 'r'], ['calc0', 'calc0', 'c']];
  const L2 = Object.assign({ k: { r: 'radio', c: 'computed' }, sg: { th: 'Temperature and humidity', wind: 'Wind' } }, L);
  const T = ctx.valsTree([stationTemp, dir, gartenTemp, calc], S2, QN, L2);
  assert.strictEqual(T.length, 3);
  assert.ok(T[0].open && !T[1].open && !T[2].open);
  assert.deepStrictEqual(JSON.parse(JSON.stringify(T[0].c.map((n) => n.k))), ['v0th', 'v0wind']);                       // temp, dir_text: the sub-groups
  assert.ok(T[0].c.every((n) => n.open));
  assert.strictEqual(T[1].c[0].q, 'garten.temp');                                             // the search text of a row
  const h = ctx.tvHtml(T);
  assert.match(h, /^<ul class="tvt"><li class="tvn" data-k="v0"><div class="tvh"><button type="button" class="tvx" data-k="v0" aria-expanded="true"><\/button><b>station<\/b>/);
  assert.match(h, /data-k="v1" aria-expanded="false"><\/button><b>garten<\/b> Beet <small class="dim">radio<\/small> <small class="dim tvcnt">1<\/small><\/div><ul hidden><li class="tvv tvl" data-q="garten.temp"><div class="vr" data-r="@L3F9A2C.temp">/);
  for (const f of ['vh_station_temp', 'vh_L3F9A2C_temp', 'vq_L3F9A2C_temp', 'vh_C000001_dew']) assert.ok(h.includes(`name="${f}"`), f);   // closed or not: in the form
  assert.match(h, /<li class="tvn tvl" data-k="v2">/);                                        // the last sensor ends the line
});

test('station select: auto, the offered sensors, the values of its quantity, off - and the current choice stays selected', () => {
  const SSEL = { L3F9A2C: '&#9733;1 garten', C000001: 'calc0', L000000: 'other' };
  const V = [stationTemp, gartenTemp, calc, ['@L3F9A2C.hum', 'hum', 1, 'humidity', 0, 0, '60 %', -1, 0, '']];
  let h = ctx.stOptions('@L3F9A2C.temp', 'temperature', ['L3F9A2C', 'C000001'], 'Auto', SSEL, V, S, L, '');
  assert.match(h, /<option value="auto">Auto<\/option>/);
  assert.match(h, /<optgroup label="Sensors"><option value="@L3F9A2C">&#9733;1 garten<\/option><option value="@C000001">calc0<\/option><\/optgroup>/);
  assert.match(h, /<optgroup label="Values: garten · Beet"><option value="@L3F9A2C.temp" selected>garten\.temp &middot; 7\.1&deg;C<\/option><\/optgroup>/);
  assert.ok(!/@L3F9A2C.hum/.test(h) && !/station\.temp/.test(h) && !/other/.test(h));    // other quantity, the station itself, a sensor this row does not offer
  assert.match(h, /<option value="">off<\/option>$/);
  h = ctx.stOptions('auto', '', ['L3F9A2C'], 'Auto', SSEL, V, S, L, '');                 // wind / rain / UV: sensors only
  assert.ok(!/optgroup label="Values/.test(h) && /<option value="auto" selected>/.test(h));
  h = ctx.stOptions('', 'temperature', [], 'Auto', SSEL, V, S, L, '');
  assert.match(h, /<option value="" selected>off<\/option>$/);
  // a stored choice that is not offered any more is kept (the server's text), selected
  h = ctx.stOptions('@GONE123.temp', 'temperature', ['L3F9A2C'], 'Auto', SSEL, V, S, L, 'GONE123.temp (not found)');
  assert.match(h, /<option value="@GONE123.temp" selected>GONE123.temp \(not found\)<\/option>/);
  // a computed group without the natural key: its values are offered, the group as a whole is not (it would read nothing)
  h = ctx.stOptions('auto', 'temperature', ['L3F9A2C', 'C000001'], 'Auto', SSEL, V, S, L, '', ['L3F9A2C']);
  assert.ok(!/value="@C000001"/.test(h) && /value="@L3F9A2C"/.test(h) && /value="@C000001\.[^"]+"/.test(h));
  // ... and a stored whole-group pick stays selected with the server's text
  h = ctx.stOptions('@C000001', 'temperature', ['L3F9A2C', 'C000001'], 'Auto', SSEL, V, S, L, 'calc0', ['L3F9A2C']);
  assert.match(h, /<option value="@C000001" selected>calc0<\/option>/);
});

test('lazy selects: filled from VALS by quantity, the empty option and a stored choice that is not offered stay', () => {
  const sel = (cur, q, opts) => {
    const s = {
      attrs: { 'data-cur': cur, 'data-q': q }, options: opts.map((o) => ({ value: o[0], outerHTML: `<option value="${o[0]}">${o[1]}</option>`, hasAttribute: () => false })), selectedIndex: 0, _h: '',
      getAttribute(k) { return this.attrs[k] === undefined ? null : this.attrs[k]; },
      hasAttribute(k) { return this.attrs[k] !== undefined; },
      set innerHTML(h) { this._h = h; this.options = [...h.matchAll(/<option value="([^"]*)"/g)].map((m) => ({ value: m[1] })); },
      set value(v) { this.selectedIndex = Math.max(0, this.options.findIndex((o) => o.value === v)); }, get value() { return ''; },
    };
    return s;
  };
  const V = [stationTemp, gartenTemp, calc, ['@L3F9A2C.hum', 'hum', 1, 'humidity', 0, 0, '60 %', -1, 0, '']];
  const pushed = [];
  const lctx = { VALS: V, SENS: S, window: { wnAdded: pushed }, document: { addEventListener() {} } };
  vm.createContext(lctx);
  vm.runInContext(src.match(/function valsEsc[^\n]*\n/)[0] + src.match(/R"JS\(\nfunction lazyFill[\s\S]*?\)JS"/)[0].replace('R"JS(', '').replace(')JS"', ''), lctx);
  const a = sel('@L3F9A2C.temp', 'temperature', [['', '&ndash;'], ['@L3F9A2C.temp', 'x']]);
  lctx.lazyFill({ querySelectorAll: () => [a] });
  assert.match(a._h, /^<option value="">&ndash;<\/option>/);                                  // the empty option first
  assert.match(a._h, /<optgroup label="garten · Beet"><option value="@L3F9A2C.temp">garten\.temp &middot; 7\.1&deg;C<\/option><\/optgroup>/);
  assert.ok(!/station/.test(a._h) && !/L3F9A2C.hum/.test(a._h));                              // the station is not offered, nor another quantity
  assert.ok(/value="@C000001.dew"/.test(a._h));                                              // a computed value is a value like the rest
  assert.strictEqual(a.options[a.selectedIndex].value, '@L3F9A2C.temp');
  const b = sel('@GONE123.temp', null, [['@GONE123.temp', 'GONE123.temp (not found)']]);
  lctx.lazyFill({ querySelectorAll: () => [b] });
  assert.match(b._h, /<option value="@GONE123.temp">GONE123.temp \(not found\)<\/option>$/);   // kept, with the server's text
  assert.ok(/L3F9A2C.hum/.test(b._h));                                                        // no quantity filter: every value
  assert.strictEqual(pushed.length, 1);                                                       // also called for a slot made from a template
  const c = sel('', 'temperature', [['', '&ndash;']]);
  c.attrs['data-st'] = '';                                                                    // the virtual sensors: the station's own values are offered too
  lctx.lazyFill({ querySelectorAll: () => [c] });
  assert.match(c._h, /<optgroup label="station"><option value="station\.temp">station\.temp /);
  // an option marked data-keep (the Auto of an output field) stays after the empty one, also when it is not the current choice
  const d = sel('@L3F9A2C.temp', 'temperature', [['', '&ndash;'], ['auto', 'Auto']]);
  d.options[1].hasAttribute = (k) => k === 'data-keep';
  lctx.lazyFill({ querySelectorAll: () => [d] });
  assert.match(d._h, /^<option value="">&ndash;<\/option><option value="auto">Auto<\/option><optgroup/);
});

test('station group: the derived rows are the station values that are not source rows, with their formula or note', () => {
  const dew = ['station.dew', 'dew', 0, 'temperature', 1 | 64 | 128 | 512, 3, '3.1&deg;C', -1, 15, 'dewpoint(station.temp, station.hum)'];
  const bft = ['station.bft', 'bft', 0, 'number', 1 | 64 | 128, 1, '3', -1, 1, 'Beaufort'];
  const h = ctx.stDerived([stationTemp, dew, bft, gartenTemp], S, ['temp', 'hum']);
  assert.ok(!h.includes('<code>station.temp</code>') && !h.includes('garten.temp'));                     // a source row and another sensor's value are not listed
  assert.ok(h.includes('<code>station.dew</code>') && h.includes('<code>dewpoint(station.temp, station.hum)</code>') && h.includes('3.1&deg;C'));
  assert.ok(h.includes('Beaufort') && !h.includes('<code>Beaufort'));                         // a note is plain text, a formula is code
});

test('a corrected value: factor and offset fields (vf_ / vd_), open while one is set, a button opens them otherwise', () => {
  const plain = ctx.valsRow([...gartenTemp.slice(0, 4), gartenTemp[4] | 2048, ...gartenTemp.slice(5), ''], S, QN, L);
  assert.match(plain, /<span class="vc"><button type="button" class="sb vcb"/);
  assert.match(plain, /<span class="vk">temp <span class="vc">/);                             // in the name column: visible in the simple view too
  assert.match(plain, /name="vf_L3F9A2C_temp" size="5" placeholder="1" value=""/);
  assert.match(plain, /name="vd_L3F9A2C_temp" size="5" placeholder="0" value=""/);
  const set = ctx.valsRow([...gartenTemp.slice(0, 4), gartenTemp[4] | 2048, ...gartenTemp.slice(5), '1.02|-0.3'], S, QN, L);
  assert.match(set, /<span class="vc on">/);
  assert.match(set, /name="vf_L3F9A2C_temp"[^>]*value="1\.02"/);
  assert.match(set, /name="vd_L3F9A2C_temp"[^>]*value="-0\.3"/);
  assert.ok(!/name="vf_/.test(ctx.valsRow(gartenTemp, S, QN, L)));                            // a value without a correction has no fields
  // a network value: the correction comes before its kind and unit
  const net = ctx.valsRow(['@L1A2B3C.t', 't', 1, 'temperature', 1024 | 2048 | 8, 0, '1', -1, 0, '', 0, '', 1, 1], S, QN, { ...L, kn: ['measurement', 'counter', 'direction', 'wind speed'] });
  assert.match(net, /<select name="vk_L1A2B3C_t">[\s\S]*value="1" selected/);
});

test('a wind direction: only the alignment in degrees (no factor), with its hint', () => {
  const L2 = { ...L, ca: 'Alignment', cd: 'clockwise, -180 to +180' };
  const row = ['@L3F9A2C.dir', 'dir', 1, 'number', 2048, 2, '172&deg;', -1, 0, '', 0, '1|32'];
  const h = ctx.valsRow(row, S, QN, L2);
  assert.match(h, /<input type="hidden" name="vf_L3F9A2C_dir" value="">/);            // the factor is posted empty (= 1)
  assert.match(h, /Alignment <input name="vd_L3F9A2C_dir" size="4" placeholder="0" value="32" title="clockwise, -180 to \+180">&deg;/);
  assert.ok(!/&times;/.test(h));                                                     // no factor field
  assert.match(h, /class="sb vcb" title="clockwise, -180 to \+180"/);
});

test('the chart button stays at its place: active while recorded, hidden (shown greyed after a tick) while not', () => {
  const rec = ctx.valsRow(gartenTemp, S, QN, L);
  assert.match(rec, /<button class="sb vhc" name="dhnew" value="@L3F9A2C.temp" title="chart" data-rec="1">/);
  assert.match(rec, /<small class="dim vhm" style="display:block"><\/small>/);
  const off = ctx.valsRow(['@L3F9A2C.hum', 'hum', 1, 'humidity', 64, 2, '80 %', -1, 15, '', 0], S, QN, L);
  assert.match(off, /<button class="sb vhc" name="dhnew" value="@L3F9A2C.hum" title="chart" data-rec="0" hidden>/);
  assert.ok(!/name="dhnew"/.test(ctx.valsRow(dir, S, QN, L)));   // not recordable: no button
});

test('station sub-groups: pressure, light and sun, wind run; unlisted station values by base key or quantity', () => {
  const row = (key, q) => ['station.' + key, key, 0, q];
  const want = { press: 'press', qnh: 'press', 'qnh.trend3h': 'press', ptend_text: 'press', weather_trend: 'press',
                 uv: 'light', lux: 'light', solar: 'light', sun: 'light', wind_run: 'wind', 'wind_run.today': 'wind',
                 temp: 'th', 'rain.today': 'rain', 'sun.today': 'stat', warn_frost: 'warn' };
  for (const [k, g] of Object.entries(want)) assert.strictEqual(ctx.tvSgOf(row(k, 'number')), g, k);
  assert.strictEqual(ctx.tvSgOf(row('qnh.trend1h', 'pressure')), 'press');    // a new view: by its base key
  assert.strictEqual(ctx.tvSgOf(row('wbgt', 'temperature')), 'th');           // a new value: by its quantity
  assert.strictEqual(ctx.tvSgOf(row('something', 'number')), null);
  // every sub-group has its place in the order (labels follow TV_SGO)
  for (const g of new Set(Object.values(ctx.TV_SG).concat(Object.values(ctx.TV_SGQ)))) assert.ok(ctx.TV_SGO.includes(g), g);
});

test('a station base row links to the sensor value it takes, where its correction is set (TODO 87)', () => {
  const L2 = { ...L, sr: 'from', sh: 'set there' };
  const row = [...stationTemp.slice(0, 4), stationTemp[4] | 262144, ...stationTemp.slice(5), '@L3F9A2C.temp'];
  const V = [row, gartenTemp];
  const h = ctx.valsRow(row, S, QN, L2, V);
  assert.match(h, /<small class="dim" title="set there">from <a href="#" class="vsrc" data-to="@L3F9A2C.temp">garten · Beet &middot; temp<\/a><\/small>/);
  assert.match(h, /<span class="vk">[^<]*<br><small class="dim" title="set there">/);          // in the name column: visible in the simple view too
  assert.ok(!/name="vf_/.test(h));                                                         // the station row itself has no correction
  assert.ok(!/vsrc/.test(ctx.valsRow(row, S, QN, L2, [row])));                             // the source row is not listed: no link
  assert.ok(!/vsrc/.test(ctx.valsRow(stationTemp, S, QN, L2, V)));                         // a row without a source (derived): none
  assert.match(ctx.valsTree(V, S, QN, L2)[0].c[0].c[0].h, /class="vsrc"/);                 // the tree passes the values on
});
