// Raw I/Q converter (tools/iq): the Python unit tests.
const test = require('node:test');
const assert = require('node:assert');
const path = require('node:path');
const {spawnSync} = require('node:child_process');
const root = path.join(__dirname, '..');
const py = process.env.PYTHON || 'python3';
const have = spawnSync(py, ['--version']).status === 0;

test('uwn_iq: python unit tests', {skip: !have && 'python3 not found'}, () => {
  const r = spawnSync(py, ['-B', '-m', 'unittest', 'discover', '-s', 'tools/iq/tests'], {cwd: root, encoding: 'utf8'});
  assert.strictEqual(r.status, 0, r.stderr);
});
