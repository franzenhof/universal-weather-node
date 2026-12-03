// Dashboard tile sparkline hover: the pure nearest-point helper, taken from include/chart_page.h
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const src = fs.readFileSync(path.join(__dirname, '..', 'include', 'chart_page.h'), 'utf8');
const m = src.match(/function sparkNearest\([\s\S]*?\n}\n/);
assert.ok(m, 'sparkNearest found');
const ctx = {};
vm.createContext(ctx);
vm.runInContext(m[0], ctx);
const near = ctx.sparkNearest;

test('nearest point, gaps and range', () => {
  const pts = [[0, 1], [300, null], [600, 3], [900, 4]];
  assert.strictEqual(near(pts, 0, 900), 0);
  assert.strictEqual(near(pts, 140, 900), 0);
  assert.strictEqual(near(pts, 160, 900), 1);        // nearest is the gap point (null value, no dot)
  assert.strictEqual(near(pts, 880, 900), 3);
  assert.strictEqual(near(pts, -1, 900), -1);        // outside the window
  assert.strictEqual(near(pts, 901, 900), -1);
  assert.strictEqual(near(pts, null, 900), -1);
  assert.strictEqual(near([], 5, 900), -1);
});
