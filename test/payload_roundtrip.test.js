// Encoder/decoder round trip for the binary format (FPort 3): compiles the
// firmware's src/payload_binary.cpp for the host, encodes known values and
// checks that chirpstack/decoder.js decodes them back. Needs a C++ compiler
// (c++/g++/clang++, CXX overrides); skipped with a message if none exists.
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { execFileSync } = require('child_process');
const {hostCxxFlags} = require('./host_cxx');

const root = path.join(__dirname, '..');
const sandbox = { console };
vm.createContext(sandbox);
vm.runInContext(fs.readFileSync(path.join(root, 'chirpstack', 'decoder.js'), 'utf8'), sandbox);

const exe = path.join(root, '.payload-roundtrip-test');
process.on('exit', () => { try { fs.unlinkSync(exe); } catch (_) {} });
let compiled = false;
for (const cxx of [process.env.CXX, 'c++', 'g++', 'clang++'].filter(Boolean)) {
  try {
    execFileSync(cxx, ['-std=c++11', '-Wall', '-Werror', ...hostCxxFlags(), '-I', path.join(root, 'src'),
      path.join(root, 'src', 'payload_binary.cpp'), path.join(root, 'src', 'payload_fields.cpp'), path.join(__dirname, 'payload_roundtrip.cpp'),
      '-o', exe], { stdio: 'pipe' });
    compiled = true;
    break;
  } catch (e) {
    if (e.code !== 'ENOENT') throw new Error(`${cxx} failed:\n${e.stderr}`);
  }
}
if (!compiled) {
  console.log('SKIPPED payload round trip: no C++ compiler found.');
  process.exit(0);
}

const cases = {};
const v5cases = [];
for (const c of JSON.parse(execFileSync(exe, { encoding: 'utf8' }))) { cases[c.name] = c.bytes; if (c.name === 'v5') v5cases.push(c); }
const decode = (name) => sandbox.decodeUplink({ fPort: 3, bytes: cases[name] }).data;

function eq(actual, expected, message) {
  assert.strictEqual(actual, expected, `${message}: got ${actual}, expected ${expected}`);
}

for (const [name, imp] of [['metric', false], ['imperial', true]]) {
  const d = decode(name);
  eq(d.proto_version, 4, `${name} version`);
  eq(d.wind_direction_deg, 338, `${name} wind dir`);
  eq(d.wind_speed_avg, 7, `${name} wind speed`);
  eq(d.wind_gust, 10.42, `${name} wind gust`);
  eq(d.rain_rate_mmh, 2.4, `${name} rain rate`);
  eq(d.rain_cycle_mm, imp ? 0.008 : 0.2, `${name} rain cycle (single tip)`);
  eq(d.rain_since_start_mm, imp ? 315.354 : 8010, `${name} rain since start (beyond uint16)`);
  eq(d.status.rain_unit, imp ? 'in' : 'mm', `${name} unit`);
  eq(d.battery_v, 3.97, `${name} battery`);
  eq(d.bme280_humidity_pct, 49.5, `${name} humidity`);
  eq(d.bme280_pressure_qnh_hpa, imp ? 29.99 : 1015.8, `${name} QNH`);
  eq(d.bme280_pressure_abs_hpa, imp ? 28.06 : 950.1, `${name} abs pressure`);
  eq(d.bme280_temperature_c, imp ? 82.9 : 28.3, `${name} temp`);
  eq(d.ds18b20_0_c, 10.5, `${name} ds18b20 0`);
  eq(d.ds18b20_2_c, 12.5, `${name} ds18b20 2`);
  eq(d.debug_cycle_counter, 42, `${name} debug cycle`);
  eq(d.debug_cpu_temperature_c, 41.2, `${name} debug cpu temp`);
  eq(d.debug_send_fail_count, 1, `${name} debug fail`);
  eq(d.debug_free_heap_kib, 122, `${name} debug heap`);
  eq(d.debug_uptime_h, 1234.6, `${name} debug uptime`);
}

eq(cases.minimal.length, 3, 'minimal size (version + 1 mask byte + status)');
eq(decode('minimal').status.bme280_present, false, 'minimal status');

const clamp = decode('clamp');
eq(clamp.wind_speed_avg, 327.67, 'wind clamps at int16 max');
eq(clamp.wind_gust, -327.68, 'gust clamps at int16 min');
eq(clamp.rain_cycle_mm, 0, 'unsigned rain clamps at 0');

const io = decode('io');
eq(io.io_status.heater_on, true, 'io heater on');
eq(io.io_status.fan_stalled, true, 'io fan stalled');
eq(io.io_status.fan_on, false, 'io fan bit');
eq(io.aux_analog_v, 4.321, 'io AUX analog');
eq(io.aux_pulses, 65535, 'io AUX pulses clamp at uint16');
eq(io.aux_pulses_total, 123456789, 'io AUX total');
eq(io.heater_duty_pct, 60, 'io heater duty');
eq(io.fan_duty_pct, 100, 'io fan duty');
eq(io.fan_rpm, 2950, 'io fan rpm');
eq(io.victron_battery_v, 13.28, 'io Victron battery V');
eq(io.victron_battery_a, -1.23, 'io Victron battery A');
eq(io.victron_pv_v, 37.5, 'io Victron PV V');
eq(io.victron_pv_w, 45, 'io Victron PV W');
eq(io.victron_charge_state_text, 'bulk', 'io Victron CS');
eq(io.victron_error, 0, 'io Victron error');
eq(io.victron_yield_today_kwh, 0.12, 'io Victron yield');
eq(io.victron_soc_pct, undefined, 'io Victron SOC not sent by an MPPT');
eq(io.victron_load_a, 0.31, 'io Victron load current');
eq(io.proto_version, 4, 'io uses protocol version 4');
eq(io.victron_soc_pct, undefined, 'io: SOC not sent takes no space');
eq(io.wind2_direction_deg, 271, 'io wind 2 direction');
eq(io.wind2_speed_avg, 4.56, 'io wind 2 speed');
eq(io.wind2_gust, 9.87, 'io wind 2 gust');

const uv = decode('uv');
eq(uv.proto_version, 4, 'UV in binary v4');
eq(uv.uv_sensor_voltage_v, 4.999, 'UV sensor voltage millivolt precision');
eq(uv.uv_index, 327.67, 'binary UV index clamps to signed centi-unit ceiling');
eq(uv.uv_index_calibrated, true, 'UV calibration flag');
const uvUncalibrated = decode('uv_uncalibrated');
eq(uvUncalibrated.uv_sensor_voltage_v, 3.3, 'uncalibrated UV voltage remains available');
eq(uvUncalibrated.uv_index, undefined, 'uncalibrated UV index omitted');
eq(uvUncalibrated.uv_index_calibrated, false, 'uncalibrated UV flag');
eq(uvUncalibrated.proto_version, 4, 'uncalibrated UV in v4');
const uvOutOfRange = decode('uv_out_of_range');
eq(uvOutOfRange.uv_sensor_enabled, undefined, 'invalid UV reading emits no UV field');
eq(uvOutOfRange.uv_sensor_voltage_v, undefined, 'out-of-range UV reading omitted');

const radio = decode('radio');
eq(radio.proto_version, 4, 'binary v4');
eq(radio.uv_sensor_enabled, false, 'wireless UV: no board voltage flag');
eq(radio.bme280_temperature_c, 4.5, 'wireless temperature');
eq(radio.bme280_humidity_pct, undefined, 'no humidity from a thermo-only source');
eq(radio.bme280_pressure_qnh_hpa, undefined, 'no pressure without the BME280');
eq(radio.uv_sensor_voltage_v, undefined, 'wireless UV has no terminal voltage');
eq(radio.uv_index, 3.4, 'wireless UV index');
eq(radio.light_lux, 98765, 'illuminance');
eq(radio.sources.temp_humidity, 'wireless', 'source temp/hum');
eq(radio.sources.rain, 'board', 'source rain');
eq(radio.sources.light, 'wireless', 'source light');
eq(radio.wireless_battery_low, true, 'wireless battery low');

// Fitting into the data-rate limit: least important groups go first.
eq(cases.all.length > 51, true, 'everything incl. v2.0 block exceeds 51 bytes');
eq(cases.all.length <= 96, true, 'everything fits the encoder buffer');
eq(decode('all').light_lux, 120000, 'all: illuminance beyond uint16');
const f51 = decode('fit51');
eq(cases.fit51.length <= 51, true, `fit51 within 51 bytes (got ${cases.fit51.length})`);
eq(f51.debug_cycle_counter, undefined, 'fit51 drops debug first');
eq(f51.aux_pulses, undefined, 'fit51 drops AUX pulses');
eq(f51.uv_sensor_voltage_v, undefined, 'fit51 sheds UV group when needed');
eq(f51.proto_version, 4, 'fitted packet stays version 4');
eq(f51.wind2_speed_avg, undefined, 'fit51 drops wind 2 before Victron');
eq(f51.wind_speed_avg, 7, 'fit51 keeps wind');
eq(f51.rain_rate_mmh, 2.4, 'fit51 keeps rain');
eq(f51.bme280_temperature_c, 28.3, 'fit51 keeps the BME280');
eq(f51.status.bme280_present, true, 'fit51 keeps the status byte');
const f11 = decode('fit11');
eq(cases.fit11.length <= 11, true, `fit11 within 11 bytes (got ${cases.fit11.length})`);
eq(f11.status.bme280_present, true, 'fit11 keeps at least the status byte');

const bad = decode('nonfinite');
eq(bad.wind_direction_deg, 90, 'nonfinite: wind direction kept');
eq(bad.wind_speed_avg, undefined, 'nonfinite: NAN wind speed left out');
eq(bad.wind_gust, undefined, 'nonfinite: INF gust left out');
eq(bad.rain_rate_mmh, 1, 'nonfinite: rain rate kept');
eq(bad.rain_cycle_mm, undefined, 'nonfinite: NAN rain left out');
eq(bad.rain_since_start_mm, undefined, 'nonfinite: -INF rain total left out');
eq(bad.bme280_temperature_c, undefined, 'nonfinite: NAN temperature left out');
eq(bad.bme280_humidity_pct, undefined, 'nonfinite: NAN humidity left out');
eq(bad.bme280_pressure_qnh_hpa, undefined, 'nonfinite: NAN pressure left out');
eq(bad.bme280_pressure_abs_hpa, 950, 'nonfinite: valid pressure kept');
eq(bad.light_lux, undefined, 'nonfinite: NAN light left out');

// ---- version 5 ----
// the decoder's quantity table is the firmware's wire table (exp10, mul, signed per code)
const wire = cases.quantities;
eq(sandbox.UWN_QUANTITIES.length, wire.length / 3, 'decoder knows every quantity code');
sandbox.UWN_QUANTITIES.forEach((q, i) => {
  eq(q.exp10, wire[3 * i], `quantity ${i} (${q.key}) exp10`);
  eq(q.mul, wire[3 * i + 1], `quantity ${i} (${q.key}) mul`);
  eq(q.signed ? 1 : 0, wire[3 * i + 2], `quantity ${i} (${q.key}) signed`);
});
// every code, 2 and 4 bytes: the value comes back rounded to the step and clamped to the width, never wrapped
for (const c of v5cases) {
  const q = sandbox.UWN_QUANTITIES[c.code & 0x7f];
  const wide = (c.code & 0x80) !== 0;
  const d = sandbox.decodeUplink({ fPort: 3, bytes: c.bytes });
  eq(d.errors.length, 0, `v5 code ${c.code} input ${c.input}: decodes`);
  const f = d.data['custom' + c.slot];
  eq(f.quantity, q.key, `v5 code ${c.code}: quantity key`);
  eq(f.unit, q.unit, `v5 code ${c.code}: unit`);
  const step = q.mul / Math.pow(10, q.exp10);
  const bits = wide ? 32 : 16;
  const hi = (q.signed ? Math.pow(2, bits - 1) - 1 : Math.pow(2, bits) - 1) * step;
  const lo = q.signed ? -Math.pow(2, bits - 1) * step : 0;
  const want = Math.min(hi, Math.max(lo, c.input));
  assert.ok(Math.abs(f.value - want) <= step / 2 + 1e-9, `v5 code ${c.code} input ${c.input}: got ${f.value}, expected ${want} +- ${step / 2}`);
}
// remap-only: the v4 content under version 5, no custom keys
const ro = decode('remap_only');
eq(ro.proto_version, 5, 'remap-only version');
eq(ro.wind_speed_avg, 7, 'remap-only wind speed');
eq(ro.bme280_temperature_c, 28.3, 'remap-only temperature');
eq(Object.keys(ro).filter((k) => k.indexOf('custom') === 0).length, 0, 'remap-only: no custom keys');
eq(cases.remap_only.length, cases.metric.length, 'remap-only costs no bytes');

console.log(`Payload round trip passed (full binary payload: ${cases.metric.length} bytes).`);
