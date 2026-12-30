// The node's own decoder of the binary payload (src/payload_decode.cpp, used by UWN-Link receive) against chirpstack/decoder.js:
// the same payloads go through both and every field must agree (names, values, nested objects, derived values). Payloads: what the
// firmware's own encoder builds (payload_roundtrip.cpp: metric, imperial, version 5 with custom fields), the golden payloads of
// decoder.test.js (versions 1 to 5, UV, Victron, truncated, unknown version) and a few thousand random ones (also broken ones:
// both must refuse them, or both must decode them to the same fields). Needs a C++ compiler; skipped with a message without.
const assert = require('assert');
const fs = require('fs');
const os = require('os');
const path = require('path');
const vm = require('vm');
const { execFileSync } = require('child_process');
const {hostCxxFlags} = require('./host_cxx');

const root = path.join(__dirname, '..');
const sandbox = { console };
vm.createContext(sandbox);
vm.runInContext(fs.readFileSync(path.join(root, 'chirpstack', 'decoder.js'), 'utf8'), sandbox);

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'uwn-payload-decode-'));
process.on('exit', () => { try { fs.rmSync(tmp, { recursive: true, force: true }); } catch (_) {} });
const flags = ['-std=c++11', '-Wall', '-Wextra', '-Werror', ...hostCxxFlags(), '-I', path.join(root, 'src'), '-I', path.join(root, '.pio/libdeps/heltec_wifi_lora_32_V4/ArduinoJson/src'),
  '-include', 'cstdint'];
function build(sources, exe) {
  for (const cxx of [process.env.CXX, 'c++', 'g++', 'clang++'].filter(Boolean)) {
    try {
      execFileSync(cxx, [...flags, ...sources, '-o', exe], { stdio: 'pipe', cwd: root });
      return true;
    } catch (e) {
      if (e.code !== 'ENOENT') throw new Error(`${cxx} failed:\n${e.stderr}`);
    }
  }
  return false;
}
const tool = path.join(tmp, 'tool'), gen = path.join(tmp, 'gen');
if (!build([path.join(root, 'src/payload_decode.cpp'), path.join(root, 'test/host/payload_decode_tool.cpp')], tool) ||
    !build([path.join(root, 'src/payload_binary.cpp'), path.join(root, 'src/payload_fields.cpp'), path.join(root, 'test/payload_roundtrip.cpp')], gen)) {
  console.log('SKIPPED payload decoder comparison: no C++ compiler found.');
  process.exit(0);
}

const payloads = [];
for (const c of JSON.parse(execFileSync(gen, { encoding: 'utf8' }))) payloads.push({ name: c.name, bytes: c.bytes });
const golden = {
  v1: [0x01, 0x30, 0, 0, 0, 0x00, 0x02, 0x0C, 0x80],
  v2victron: [0x02, 0, 0, 0, 0x04, 0x05, 0x30, 0xFF, 0x85, 0x0E, 0xA6, 0x00, 0x2D, 0x03, 0x00, 0x00, 0x0C, 0xFF, 0xFF],
  v3uv: [3, 0, 0, 0, 0x80, 0x13, 0x87, 0x09, 0xF6, 0x03],
  v3uvCut: [3, 0, 0, 0, 0x80, 0x13, 0x87, 0x09, 0xF6],
  v4field: [...Buffer.from('04ff9e808020002f0243028c000000000000001601b2278524f7000e0015', 'hex')],
  v4cut: [4, 0x03, 0x01, 0x0E],
  v5custom: [5, 0x40, 0, 0x52, 4, 0x04, 0xD2, 19 | 0x80, 0x00, 0x12, 0xD6, 0x44, 99, 0xFF, 0xFE],
  v5remap: [5, 0x40, 0x83],
  v5signed: [5, 0x40, 0, 0x03, 1, 0xFF, 0x38, 10, 0xC3, 0x50],
  v5cut: [5, 0x40, 0, 0x52, 4, 0x04, 0xD2, 19 | 0x80, 0x00, 0x12],
  unknown: [9, 0, 0, 0, 0],
  empty: [],
};
for (const [name, bytes] of Object.entries(golden)) payloads.push({ name, bytes });
// random payloads: a version, a presence mask (versions 4 and 5: 7 bits per byte, the last without the continuation bit), random data
let seed = 20261221;
const rnd = (n) => { seed = (seed * 1664525 + 1013904223) >>> 0; return Math.floor((seed / 4294967296) * n); };
for (let k = 0; k < 4000; k++) {
  const version = 1 + rnd(5);
  const bytes = [version];
  if (version >= 4) {
    const maskBytes = 1 + rnd(6);
    for (let m = 0; m < maskBytes; m++) bytes.push((rnd(256) & 0x7F) | (m < maskBytes - 1 ? 0x80 : 0));
  } else {
    for (let m = 0; m < 4; m++) bytes.push(rnd(256));
  }
  const n = rnd(rnd(3) ? 60 : 130);
  for (let m = 0; m < n; m++) bytes.push(rnd(256));
  payloads.push({ name: 'random' + k, bytes });
}

const hex = (b) => Buffer.from(b).toString('hex');
const out = execFileSync(tool, { input: payloads.map((p) => hex(p.bytes) + '\n').join(''), encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 }).split('\n');

// numbers agree to 1e-6 (the node prints at most 9 digits), everything else exactly
function same(a, b, where) {
  if (typeof a === 'number' && typeof b === 'number') {
    assert.ok(Math.abs(a - b) <= 1e-6 * Math.max(1, Math.abs(a), Math.abs(b)), `${where}: ${a} vs ${b}`);
    return;
  }
  if (a && b && typeof a === 'object' && typeof b === 'object') {
    assert.deepStrictEqual(Object.keys(a).sort(), Object.keys(b).sort(), `${where}: keys`);
    for (const k of Object.keys(a)) same(a[k], b[k], `${where}.${k}`);
    return;
  }
  assert.strictEqual(a, b, where);
}

let decoded = 0, refused = 0;
payloads.forEach((p, i) => {
  const js = sandbox.decodeUplink({ fPort: 3, bytes: p.bytes });
  const cpp = JSON.parse(out[i]);
  const where = `${p.name} (${hex(p.bytes)})`;
  if (js.errors.length) {
    assert.ok(typeof cpp.error === 'string', `${where}: decoder.js refuses (${js.errors[0]}), the node decodes it`);
    refused++;
  } else {
    assert.ok(cpp.error === undefined, `${where}: the node refuses (${cpp.error}), decoder.js decodes it`);
    // the node does not apply the name table of /decoder (an empty one here anyway)
    same(JSON.parse(JSON.stringify(js.data)), cpp, where);
    decoded++;
  }
});
assert.ok(decoded > 500 && refused > 100, `the random payloads cover both outcomes (${decoded} decoded, ${refused} refused)`);
// the same error texts for the cases that have a name
for (const [name, bytes] of [['v3uvCut', golden.v3uvCut], ['v4cut', golden.v4cut], ['v5cut', golden.v5cut], ['unknown', golden.unknown]]) {
  const i = payloads.findIndex((p) => p.name === name);
  assert.strictEqual(JSON.parse(out[i]).error, sandbox.decodeUplink({ fPort: 3, bytes }).errors[0], `${name}: the error text`);
}
console.log(`payload decoder: ${decoded} payloads decoded identically, ${refused} refused by both.`);
