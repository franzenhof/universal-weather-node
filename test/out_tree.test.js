// The selection trees of the free outputs (include/out_tree.h, PURE-BEGIN .. PURE-END): the state comes from the output bits of VALS,
// a group box is "all / none / some", only the changed boxes are posted (ob_<output>_<owner>_<key>).
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const inc = (f) => fs.readFileSync(path.join(__dirname, '..', 'include', f), 'utf8');
const ctx = {};
const plain = (x) => JSON.parse(JSON.stringify(x));   // the context's objects have another prototype
vm.createContext(ctx);
for (const f of ['vals_table.h', 'out_tree.h'])
  for (const m of inc(f).matchAll(/\/\/ PURE-BEGIN([\s\S]*?)\/\/ PURE-END/g)) vm.runInContext(m[1], ctx);
for (const m of inc('out_tree.h').matchAll(/R"JS\(([\s\S]*?)\)JS"/g)) new vm.Script(m[1]);   // the whole script parses

const S = [['station', 'station'], ['garten', 'garten · Beet']];
// [ref, key, sensor index, quantity, flags, cost KB, now, agg, allowed, note, outputs]
const V = [
  ['station.temp', 'temp', 0, 'temperature', 128, 0, '', -1, 0, '', 1 | 2 | 4 | 8 | 16],
  ['station.rain.year', 'rain.year', 0, 'precipitation', 128, 0, '', -1, 0, '', 1 | 2 | 16],
  ['@L3F9A2C.temp', 'temp', 1, 'temperature', 0, 0, '', -1, 0, '', 1 | 2 | 4 | 8 | 16],
  ['@L3F9A2C.wetness', 'wetness', 1, 'number', 0, 0, '', -1, 0, '', 0],
];

test('the state of an output from the output bits of the values', () => {
  assert.deepStrictEqual(plain(ctx.obState(V, 0)), { station_temp: true, 'station_rain.year': true, L3F9A2C_temp: true, L3F9A2C_wetness: false });
  assert.deepStrictEqual(plain(ctx.obState(V, 2)), { station_temp: true, 'station_rain.year': false, L3F9A2C_temp: true, L3F9A2C_wetness: false });
});

test('only the boxes that changed are posted, with the field part of their id', () => {
  const init = ctx.obState(V, 2), cur = Object.assign({}, init, { station_temp: false, L3F9A2C_wetness: true });
  assert.deepStrictEqual(plain(ctx.obChanged(V, init, cur, 'influx')), [['influx_station_temp', '0'], ['influx_L3F9A2C_wetness', '1']]);
  assert.deepStrictEqual(plain(ctx.obChanged(V, init, init, 'influx')), []);                          // nothing changed: nothing posted
});

const L = { g: 'all values', c: '{0} of {1}', sg: { th: 'Temperature and humidity', wind: 'Wind', rain: 'Rain', stat: 'Statistics', warn: 'Warnings' } };
// the station's values sorted into sub-groups, a second sensor, a unit-less value and a current value
const V2 = [
  ['station.temp', 'temp', 0, 'temperature', 128, 0, '-1,5 &deg;C', -1, 0, '', 31],
  ['station.hum', 'hum', 0, 'humidity', 128, 0, '', -1, 0, '', 31],
  ['station.wind', 'wind', 0, 'wind_speed', 128, 0, '', -1, 0, '', 1],
  ['station.rain.year', 'rain.year', 0, 'precipitation', 128, 0, '', -1, 0, '', 0],
  ['station.warn_frost', 'warn_frost', 0, 'number', 128, 0, '', -1, 0, '', 0],
  ['station.press', 'press', 0, 'pressure', 128, 0, '', -1, 0, '', 1],
  ['@L3F9A2C.temp', 'temp', 1, 'temperature', 0, 0, '4,2 &deg;C', -1, 0, '', 1],
  ['@L3F9A2C.wetness', 'wetness', 1, 'number', 0, 0, '', -1, 0, '', 0],
];

test('a node is all, none or some; the count counts the leaves of the whole subtree', () => {
  const cur = ctx.obState(V2, 0);
  assert.strictEqual(ctx.obIdxState(V2, cur, [6, 7]), 2);
  assert.deepStrictEqual(plain(ctx.obCount(V2, cur, [6, 7])), [1, 2]);
  cur.L3F9A2C_wetness = true; assert.strictEqual(ctx.obIdxState(V2, cur, [6, 7]), 1);
  cur.L3F9A2C_wetness = false; cur.L3F9A2C_temp = false; assert.strictEqual(ctx.obIdxState(V2, cur, [6, 7]), 0);
});

test('the station is sorted into sub-groups in the table order (pressure has its own); a station value never stays without a group', () => {
  const T = plain(ctx.obTree(V2, S));
  assert.strictEqual(T.length, 2);
  assert.deepStrictEqual(T[0].kids.map((k) => k.name), ['th', 'press', 'wind', 'rain', 'warn']);
  assert.deepStrictEqual(T[0].kids[0].all, [0, 1]);
  assert.deepStrictEqual(T[0].kids[1].all, [5]);                                               // press: the pressure group
  assert.deepStrictEqual(T[0].items, []);
  assert.deepStrictEqual(T[0].all, [0, 1, 2, 3, 4, 5]);
  assert.deepStrictEqual(T[1].kids, []);                                                       // a sensor has no sub-groups
});

test('collapsed by default with the count visible; a click opens; the tri-state box shows the partial state', () => {
  const cur = ctx.obState(V2, 0);                                                              // mqtt: temp, hum, wind, press, L..temp
  let h = ctx.obTreeHtml(V2, S, cur, {}, '', L);
  assert.match(h, /<li class="tvn" data-k="s0"><div class="tvh"><button type="button" class="tvx" data-k="s0" aria-expanded="false"><\/button>/);
  assert.match(h, /<small class="dim tvcnt">4 of 6<\/small><\/div><ul hidden>/);              // a closed node: its children hidden
  assert.match(h, /<small class="dim tvcnt">1 of 2<\/small>/);
  assert.match(h, /class="obg" data-k="s0" data-mix="1"/);
  h = ctx.obTreeHtml(V2, S, cur, { s0: true }, '', L);
  assert.match(h, /data-k="s0" aria-expanded="true">.*?<\/div><ul>/);
  assert.match(h, /<b>Temperature and humidity<\/b>/);
  assert.match(h, /<small class="dim tvcnt">2 of 2<\/small>/);                                  // the group is all
  assert.match(h, /class="obc" data-i="5" checked> press/);                                    // an ungrouped row of the station
  assert.match(h, /data-k="s0th" aria-expanded="false">.*?<ul hidden><li class="tvv"><label><input type="checkbox" class="obc" data-i="0"/);   // the group is still closed
  h = ctx.obTreeHtml(V2, S, cur, { s0: true, s0th: true }, '', L);
  assert.match(h, /class="obc" data-i="0" checked> temp <small class="dim">-1,5 &deg;C<\/small>/);
});

test('the search filters the values by sensor.key and opens what matches', () => {
  const cur = ctx.obState(V2, 0);
  let h = ctx.obTreeHtml(V2, S, cur, {}, 'wet', L);
  assert.match(h, /data-i="7"/);
  assert.ok(!/data-i="6"/.test(h) && !/<b>station<\/b>/.test(h));                              // no match in the station: the node is gone
  h = ctx.obTreeHtml(V2, S, cur, {}, 'STATION.RAIN', L);
  assert.match(h, /data-i="3"/);
  assert.ok(!/data-i="2"/.test(h) && !/<b>garten<\/b>/.test(h));
});

test('a tree of nested lists: a node is one row (expander, box, name, count), its children in a <ul>, the last child of each level marked', () => {
  const cur = ctx.obState(V2, 0);
  let h = ctx.obTreeHtml(V2, S, cur, { s1: true }, '', L);
  assert.ok(h.startsWith('<ul class="tvt"><li class="tvn" data-k="s0">') && h.endsWith('</ul>'));
  const row = h.match(/<li class="tvn tvl" data-k="s1"><div class="tvh">(.*?)<\/div><ul>(.*?)<\/ul><\/li><\/ul>$/);
  assert.ok(row, 'garten: the last top-level node, header row, then its children');
  assert.match(row[1], /^<button type="button" class="tvx" data-k="s1" aria-expanded="true"><\/button><label[^>]*><input type="checkbox" class="obg" data-k="s1"[^>]*> <b>garten<\/b><\/label> <small class="dim">Beet<\/small> <small class="dim tvcnt">1 of 2<\/small>$/);
  assert.match(row[2], /^<li class="tvv"><label><input type="checkbox" class="obc" data-i="6" checked> temp .*<\/li><li class="tvv tvl"><label><input type="checkbox" class="obc" data-i="7"> wetness<\/label><\/li>$/);
  // the station open: its sub-groups (an expander each; every station value has one now); only the very last item ends the line
  h = ctx.obTreeHtml(V2, S, cur, { s0: true }, '', L);
  const st = h.match(/<li class="tvn" data-k="s0">.*?<\/div><ul>(.*)<\/ul><\/li><li class="tvn tvl" data-k="s1">/)[1];
  const top = st.replace(/<ul hidden>.*?<\/ul>/g, '');                                           // the station's own level
  assert.deepStrictEqual([...top.matchAll(/<li class="(tv[nv][^"]*)"/g)].map((m) => m[1]), ['tvn', 'tvn', 'tvn', 'tvn', 'tvn tvl']);
  assert.strictEqual((top.match(/class="tvx"/g) || []).length, 5);
  // the search hides what does not match: the last visible item is the last child
  h = ctx.obTreeHtml(V2, S, cur, {}, 'temp', L);
  assert.match(h, /<li class="tvv tvl"><label><input type="checkbox" class="obc" data-i="6" checked> temp/);
});

test('every sensor of VALS is a node of the tree, a radio sensor with only temp / hum too', () => {
  const S3 = [['station', 'station'], ['h48innen', 'h48innen'], ['h48aussen', 'h48aussen · Aussen'], ['battery', 'battery']];
  const V3 = [
    ['station.temp', 'temp', 0, 'temperature', 128, 0, '', -1, 0, '', 31],
    ['@L111111.temp', 'temp', 1, 'temperature', 0, 0, '', -1, 0, '', 0],
    ['@L222222.temp', 'temp', 2, 'temperature', 0, 0, '', -1, 0, '', 31],
    ['@L222222.hum', 'hum', 2, 'humidity', 0, 0, '', -1, 0, '', 31],
    ['@L333333.volt', 'volt', 3, 'voltage', 0, 0, '', -1, 0, '', 0],
  ];
  for (const bit of [0, 1]) {
    const h = ctx.obTreeHtml(V3, S3, ctx.obState(V3, bit), {}, '', L);
    assert.deepStrictEqual([...h.matchAll(/data-k="s\d+"><div class="tvh">.*?<b>([^<]*)<\/b>/g)].map((m) => m[1]), ['station', 'h48innen', 'h48aussen', 'battery']);
  }
});

test('the views of a value are its children; a view box is posted as <id>.<view>', () => {
  const VW = [['avg10m', 1, 1, '10-min mean'], ['today', 2, 0, 'today']];
  const V3 = [['@L3F9A2C.temp', 'temp', 1, 'temperature', 32768, 0, '', -1, 0, '', 1], ['@L3F9A2C.rain', 'rain', 1, 'precipitation', 32768 | (1 << 12), 0, '', -1, 0, '', 0]];
  const cur = ctx.obState(V3, 0, { 'L3F9A2C_temp.avg10m': 1 });
  assert.strictEqual(cur['L3F9A2C_temp.avg10m'], true);
  const closed = ctx.obLeaf(V3, 0, cur, {}, VW);
  assert.ok(closed.k === 'x0' && closed.c.length === 0 && !closed.open);                                        // lazy: nothing built while closed
  const open = ctx.obLeaf(V3, 0, cur, { x0: true }, VW);
  assert.strictEqual(open.c.length, 1);                                                                         // the kind's views only (avg10m, not today)
  assert.ok(open.c[0].h.includes('data-v="L3F9A2C_temp.avg10m" checked') && open.c[0].h.includes('10-min mean'));
  assert.strictEqual(ctx.obLeaf(V3, 1, cur, { x1: true }, VW).c[0].h.includes('data-v="L3F9A2C_rain.today"'), true);
  assert.ok(!('k' in ctx.obLeaf([['station.rain.today', 'rain.today', 0, 'precipitation', 128, 0, '', -1, 0, '', 0]], 0, {}, {}, VW)));   // not offering views: a plain leaf
  const init = Object.assign({}, cur), now = Object.assign({}, cur, { 'L3F9A2C_temp.avg10m': false, 'L3F9A2C_rain.today': true });
  assert.deepStrictEqual(JSON.parse(JSON.stringify(ctx.obChanged(V3, init, now, 'mqtt'))), [['mqtt_L3F9A2C_temp.avg10m', '0'], ['mqtt_L3F9A2C_rain.today', '1']]);
});

test('a base row without a number of its own (station.sun, flag 524288) has no box and counts in no group; its views stay', () => {
  const V4 = [
    ['station.temp', 'temp', 0, 'temperature', 128, 0, '', -1, 0, '', 1],
    ['station.sun', 'sun', 0, 'number', 128 | 524288 | 32768 | (1 << 12), 0, '', -1, 0, '', 0],
  ];
  const T = plain(ctx.obTree(V4, [['station', 'station']]));
  const all = T[0].all.concat(...T[0].kids.map((k) => k.all));
  assert.ok(!all.includes(1), 'the base row counts in no group box');
  const h = ctx.obTreeHtml(V4, [['station', 'station']], ctx.obState(V4, 0), { s0: true }, '', L);
  assert.ok(!h.includes('data-i="1"'), 'no box of its own');
  assert.ok(h.includes('>sun<'), 'the row is listed (its views open from it)');
});
