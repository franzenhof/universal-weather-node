// WeeWX driver (tools/weewx): the Python unit tests, no network, no WeeWX needed.
const test = require('node:test');
const assert = require('node:assert');
const path = require('node:path');
const {spawnSync} = require('node:child_process');
const root = path.join(__dirname, '..');
const py = process.env.PYTHON || 'python3';
const have = spawnSync(py, ['--version']).status === 0;

test('weewx driver: python unit tests', {skip: !have && 'python3 not found'}, () => {
  const r = spawnSync(py, ['-B', '-m', 'unittest', 'discover', '-s', 'tools/weewx/tests'], {cwd: root, encoding: 'utf8'});
  assert.strictEqual(r.status, 0, r.stderr);
});

test('weewx driver: --help runs without weewx', {skip: !have && 'python3 not found'}, () => {
  const r = spawnSync(py, ['-B', 'tools/weewx/bin/user/uwn.py', '--help'], {cwd: root, encoding: 'utf8'});
  assert.strictEqual(r.status, 0, r.stderr);
  assert.match(r.stdout, /--records-only/);
});
