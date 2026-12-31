// LoRaWAN end to end: the firmware's v4 / v5 payload (host encoder) -> chirpstack/decoder.js (with and without the names block) ->
// wrapped as TTN delivers it (storage line, live MQTT message) -> the receiving node's extraction (net_sensor.cpp, host binary):
// fixed values, custom fields with their names and quantities. Needs a C++ compiler; skipped with a message if none exists.
const assert = require('assert');
const fs = require('fs');
const os = require('os');
const path = require('path');
const vm = require('vm');
const { execFileSync } = require('child_process');
const {hostCxxFlags} = require('./host_cxx');

const root = path.join(__dirname, '..');
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'uwn-e2e-'));
process.on('exit', () => { try { fs.rmSync(tmp, { recursive: true, force: true }); } catch (_) {} });

// the host program list of the receive side = the runtime tests' common list + net_sensor.cpp
const runtime = fs.readFileSync(path.join(__dirname, 'firmware_runtime.test.js'), 'utf8');
const common = [...runtime.match(/const common = \[([\s\S]*?)\];/)[1].matchAll(/'([^']+)'/g)].map((m) => m[1]);
const includes = ['test/host', 'src', 'include', 'lib/TfaWeatherSensorReceiver/src', 'lib/FineOffsetSensorReceiver/src', 'lib/VevorSensorReceiver/src', 'lib/DavisSensorReceiver/src',
  '.pio/libdeps/heltec_wifi_lora_32_V4/ArduinoJson/src'].flatMap((i) => ['-I', i]);
function build(name, sources, std) {
  const exe = path.join(tmp, name);
  for (const cxx of [process.env.CXX, 'c++', 'g++', 'clang++'].filter(Boolean)) {
    try {
      execFileSync(cxx, [`-std=${std}`, '-pthread', '-Wall', '-Wextra', '-Werror', ...hostCxxFlags(), '-DUWN_HOST_TEST_ACCESS', '-DUWN_LOCK_CHECK', ...includes,
        '-include', 'cstdint', ...sources, '-o', exe], { cwd: root, stdio: 'pipe' });
      return exe;
    } catch (e) {
      if (e.code !== 'ENOENT') throw new Error(`${cxx} failed:\n${e.stderr}`);
    }
  }
  return null;
}
const enc = build('enc', ['src/payload_fields.cpp', 'src/payload_binary.cpp', 'test/lorawan_e2e_enc.cpp'], 'c++11');
if (!enc) { console.log('SKIPPED LoRaWAN end to end: no C++ compiler found.'); process.exit(0); }
const rx = build('rx', [...common, 'src/net_sensor.cpp', 'test/lorawan_e2e_rx.cpp'], 'c++11');
const payloads = JSON.parse(execFileSync(enc, { encoding: 'utf8' }));

const source = fs.readFileSync(path.join(root, 'chirpstack', 'decoder.js'), 'utf8');
function decoder(names) {
  const sb = { console };
  vm.createContext(sb);
  vm.runInContext(names ? source.replace(/var UWN_NAMES = \{\};/, `var UWN_NAMES = ${JSON.stringify(names)};`) : source, sb);
  return (bytes) => sb.decodeUplink({ fPort: 3, bytes }).data;
}

function uplink(decoded) {
  return {
    received_at: '2026-12-10T10:00:00.5Z',
    uplink_message: { f_cnt: 7, decoded_payload: decoded, rx_metadata: [{ rssi: -91, snr: 7.5 }] },
  };
}
function receive(decoded, via) {
  const file = path.join(tmp, `uplink-${via}.json`);
  const msg = uplink(decoded);
  fs.writeFileSync(file, JSON.stringify(via === 'storage' ? { result: msg } : msg));
  return JSON.parse(execFileSync(rx, [file, via === 'storage' ? 'wrapped' : 'live'], { encoding: 'utf8' }));
}
const extra = (r, key) => r.extra.find((e) => e.key === key);
const Q = { number: 0, temperature: 1, voltage: 4, energy: 19, count: 20 };   // VpQuantity ordinals

// ---- v5: remapped slot + custom fields, with the names table ----
const names = { ds18b20_2_c: 'garten_temp', custom2: 'batt_v' };
for (const via of ['storage', 'live']) {
  const r = receive(decoder(names)(payloads.v5), via);
  assert.strictEqual(r.err, 0, `${via}: no error`);
  assert.ok(Math.abs(r.v[0] - 4.2) < 1e-4, `${via}: the fixed temperature arrives as before`);     // VF_TEMP
  const ds = extra(r, 'ds18b20_2_c');
  assert.ok(ds && Math.abs(ds.v - 25.1) < 1e-4 && ds.q === Q.temperature, `${via}: the remapped slot is a temperature value`);
  const b = extra(r, 'batt_v');
  assert.ok(b && Math.abs(b.v - 12.34) < 1e-4 && b.q === Q.voltage, `${via}: custom 2 under its name, a voltage`);
  assert.ok(!extra(r, 'custom2'), `${via}: a named custom field has no custom<n> key`);
  const y = extra(r, 'custom5');
  assert.ok(y && Math.abs(y.v - 1234.5) < 1e-3 && y.q === Q.energy, `${via}: custom 5 without a name keeps custom5, 4 bytes`);
  const t = extra(r, 'custom7');
  assert.ok(t && Math.abs(t.v + 3.5) < 1e-4 && t.q === Q.temperature, `${via}: custom 7, negative`);
}
// without the names block the values arrive under custom<n>
{
  const r = receive(decoder(null)(payloads.v5), 'live');
  assert.ok(extra(r, 'custom2') && extra(r, 'custom2').q === Q.voltage && !extra(r, 'batt_v'), 'no names: custom2');
}
// a stale entry of the table (a field that is not in this uplink) changes nothing
{
  const r = receive(decoder({ custom3: 'gone', custom2: 'batt_v' })(payloads.v5), 'live');
  assert.ok(!extra(r, 'gone') && extra(r, 'batt_v'), 'stale table entry ignored');
}

// ---- v4: as today, no custom keys ----
{
  const r = receive(decoder(names)(payloads.v4), 'storage');
  assert.strictEqual(r.err, 0, 'v4: no error');
  assert.ok(r.extra.every((e) => !/^custom/.test(e.key)), 'v4: no custom keys');
  assert.ok(Math.abs(r.v[0] - 4.2) < 1e-4 && Math.abs(r.v[1] - 81.5) < 1e-4, 'v4: fixed values as today');
  assert.ok(extra(r, 'battery_v') && extra(r, 'battery_v').q === Q.voltage, 'v4: the battery is a value now');
}

// ---- an unknown quantity string is a number ----
{
  const r = receive(decoder(null)(payloads.unknown), 'live');
  const u = extra(r, 'custom1');
  assert.ok(u && u.q === Q.number, 'unknown quantity code: a number');
}

// ---- the served decoder = the file with the block replaced; the markers exist once ----
assert.strictEqual(source.split('// UWN-NAMES-BEGIN').length, 2);
assert.strictEqual(source.split('// UWN-NAMES-END').length, 2);
console.log('LoRaWAN end to end passed.');
