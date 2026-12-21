#pragma once

#include <Arduino.h>

// The spectrum page (/spectrum, handleSpectrumPage() in web_api.cpp): this is its style and script. The page itself
// (navigation, controls, texts in the visitor's language) comes from the handler; the script expects
//   var L = { current, maxhold, markFo, markLw, legend, noise, waiting, failed }   (texts, set before it)
// and polls GET /api/rf/spectrum?since=<next> (docs/api.md): the new sweeps only, [tMs, dBm per point ...] per row. It draws one
// canvas: a line chart (current sweep, max hold) over a waterfall (newest sweep on top, at least 4 px per row; colour from the
// noise floor = the median of the shown values up to the session's highest level, at least 20 dB above the floor), both on one frequency axis. The levels are relative values of the radio chip.
static const char SPECTRUM_PAGE_STYLE[] PROGMEM = R"HTML(<style>
#cv{width:100%;display:block;background:var(--panel);border:1px solid var(--border);border-radius:10px;}
.spf{display:flex;flex-wrap:wrap;gap:0.6rem 1rem;align-items:end;margin:0.6rem 0;}
.spf label{display:block;border:0;padding:0;}
.spf select,.spf input{width:auto;}
#spst{margin:0.4rem 0 0;}
#sperr{color:var(--bad);font-weight:600;}
</style>)HTML";

static const char SPECTRUM_PAGE_SCRIPT[] PROGMEM = R"HTML(<script>
(function () {
var C = document.getElementById('cv'), X = C.getContext('2d');
var KEEP = 150, NONE = -128, RAMP = [[5, 10, 40], [30, 70, 200], [245, 220, 40], [230, 50, 30], [255, 255, 255]];
var rows = [], hold = null, vmin = 0, vmax = 0, have = false, meta = { start: 0, step: 10, points: 0 };
var next = 0, session = -1, running = false, busy = false, timer = 0, waitUntil = 0, stText = '', wf = document.createElement('canvas');
var el = function (id) { return document.getElementById(id); };
function css(n) { return getComputedStyle(document.documentElement).getPropertyValue(n).trim() || '#888'; }
function ramp(t) {
  t = Math.max(0, Math.min(1, t)) * (RAMP.length - 1);
  var i = Math.min(RAMP.length - 2, Math.floor(t)), f = t - i, a = RAMP[i], b = RAMP[i + 1];
  return [a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f];
}
function reset() { rows = []; hold = null; have = false; next = 0; }
function take(r) {
  var v = r.slice(1), i;
  if (!hold || hold.length !== v.length) hold = v.slice();
  for (i = 0; i < v.length; i++) {
    if (v[i] === NONE) continue;
    if (hold[i] === NONE || v[i] > hold[i]) hold[i] = v[i];
    if (!have) { vmin = vmax = v[i]; have = true; }
    if (v[i] < vmin) vmin = v[i];
    if (v[i] > vmax) vmax = v[i];
  }
  rows.push(v);
  if (rows.length > KEEP) rows.shift();
}
function apply(j) {
  if (j.session !== session) {   // a new session (or the first answer): start over with its first sweep
    var first = session === -1;
    session = j.session; reset();
    if (!first) { next = 0; setTimeout(poll, 0); return; }   // after this poll has ended (it still holds busy)
  }
  meta = { start: j.startKHz, step: j.stepKHz, points: j.points };
  for (var k = 0; k < (j.rows || []).length; k++) if (j.rows[k].length - 1 === j.points) take(j.rows[k]);
  next = j.next; running = j.running;
  stText = (j.stateText || '') + (j.info ? ' ' + j.info : '');
  el('spst').textContent = stText;
  el('spstart').disabled = running; el('spstop').disabled = !running;
  draw();
  if (j.more) poll();
}
function poll() {
  if (busy) return;
  busy = true; clearTimeout(timer);
  fetch('/api/rf/spectrum?since=' + next).then(function (r) { return r.json(); }).then(apply).catch(function (e) {
    el('spst').textContent = L.failed + ' ' + e;
  }).then(function () { busy = false; if (running || Date.now() < waitUntil) timer = setTimeout(poll, 1000); });   // after Start: the loop task starts the session a moment later
}
function act(body) {
  el('sperr').textContent = '';
  fetch('/api/rf/spectrum', { method: 'POST', body: new URLSearchParams(body) }).then(function (r) { return r.json(); }).then(function (j) {
    if (j.error) el('sperr').textContent = j.error;
    else if (body.action === 'start') waitUntil = Date.now() + 8000;   // the answer still says "not running": keep asking
    poll();
  }).catch(function (e) { el('sperr').textContent = L.failed + ' ' + e; });
}
el('spstart').addEventListener('click', function () {
  act({ action: 'start', step: el('sps').value, minutes: el('spd').value });
});
el('spstop').addEventListener('click', function () { act({ action: 'stop' }); });

function draw() {
  var W = C.clientWidth, dpr = window.devicePixelRatio || 1, LM = 48, RM = 74, TM = 20, CH = 180, GAP = 36, WH = 300, H = TM + CH + GAP + WH + 34;
  C.style.height = H + 'px'; C.width = Math.round(W * dpr); C.height = Math.round(H * dpr);
  X.setTransform(dpr, 0, 0, dpr, 0, 0);
  var n = meta.points, text = css('--text'), dim = css('--dim'), bord = css('--border'), acc = css('--accent');
  X.font = '11px sans-serif'; X.textBaseline = 'middle';
  if (!n || !rows.length) { X.fillStyle = dim; X.textAlign = 'center'; X.fillText(L.waiting, W / 2, H / 2); return; }
  var PW = W - LM - RM, cw = PW / n, cur = rows[rows.length - 1], i, k;
  var lo = Math.floor(vmin / 10) * 10, hi = Math.max(Math.ceil(vmax / 10) * 10, lo + 10);
  var xc = function (idx) { return LM + (idx + 0.5) * cw; };
  var yv = function (v) { return TM + (hi - v) / (hi - lo) * CH; };
  // chart: grid + labels every 10 dB
  X.textAlign = 'right';
  for (var g = lo; g <= hi; g += (hi - lo > 60 ? 20 : 10)) {
    X.strokeStyle = bord; X.beginPath(); X.moveTo(LM, yv(g)); X.lineTo(LM + PW, yv(g)); X.stroke();
    X.fillStyle = dim; X.fillText(g, LM - 6, yv(g));
  }
  function line(v, col, w) {
    X.strokeStyle = col; X.lineWidth = w; X.beginPath();
    var pen = false;
    for (var q = 0; q < v.length; q++) {
      if (v[q] === NONE) { pen = false; continue; }
      if (pen) X.lineTo(xc(q), yv(v[q])); else { X.moveTo(xc(q), yv(v[q])); pen = true; }
    }
    X.stroke(); X.lineWidth = 1;
  }
  line(hold, css('--warn'), 1); line(cur, acc, 1.5);
  X.textAlign = 'left'; X.fillStyle = css('--warn'); X.fillText('— ' + L.maxhold, LM + PW - 150, TM + 8);
  X.fillStyle = acc; X.fillText('— ' + L.current, LM + PW - 70, TM + 8);
  // waterfall: one pixel per cell in a small canvas, scaled up without smoothing; newest row on top. Colour: the noise floor
  // (median of all shown values) is dark, the top is the session's maximum (at least floor + 20 dB). A row is at least 4 px high
  // (30 px at most); few sweeps fill the height, many show only the newest ones.
  var hist = {}, cnt = 0, acc = 0, floor = vmin, ceil;
  for (k = 0; k < rows.length; k++) for (i = 0; i < n; i++) if (rows[k][i] !== NONE) { hist[rows[k][i]] = (hist[rows[k][i]] || 0) + 1; cnt++; }
  for (var dv = -127; dv <= 0 && cnt; dv++) { acc += hist[dv] || 0; if (acc * 2 >= cnt) { floor = dv; break; } }
  ceil = Math.max(vmax, floor + 20);
  var rowH = Math.max(4, Math.min(30, WH / rows.length)), vis = Math.min(rows.length, Math.floor(WH / rowH));
  wf.width = n; wf.height = KEEP;
  var wx = wf.getContext('2d'), img = wx.createImageData(n, KEEP), span = ceil - floor;
  for (k = 0; k < vis; k++) {
    var row = rows[rows.length - 1 - k];
    for (i = 0; i < n; i++) {
      var o = (k * n + i) * 4, v = row[i], c = v === NONE ? RAMP[0] : ramp((v - floor) / span);
      img.data[o] = c[0]; img.data[o + 1] = c[1]; img.data[o + 2] = c[2]; img.data[o + 3] = 255;
    }
  }
  wx.putImageData(img, 0, 0);
  var WT = TM + CH + GAP;
  X.imageSmoothingEnabled = false;
  X.drawImage(wf, 0, 0, n, vis, LM, WT, PW, vis * rowH);
  // colour legend
  var lx = LM + PW + 16;
  for (k = 0; k < WH; k++) { var cc = ramp(1 - k / WH); X.fillStyle = 'rgb(' + (cc[0] | 0) + ',' + (cc[1] | 0) + ',' + (cc[2] | 0) + ')'; X.fillRect(lx, WT + k, 12, 1); }
  X.fillStyle = dim; X.textAlign = 'left';
  X.fillText(ceil, lx + 16, WT + 6); X.fillText(Math.round((floor + ceil) / 2), lx + 16, WT + WH / 2); X.fillText(floor + ' ' + L.noise, lx + 16, WT + WH - 6);
  X.fillText(L.legend, lx - 4, WT - 8);
  // frequency axis: a tick every 100 kHz under both plots; markers
  var endK = meta.start + (n - 1) * meta.step, f, every = Math.max(1, Math.ceil(34 / (PW * 100 / (n * meta.step))));
  X.textAlign = 'center';
  for (f = Math.ceil(meta.start / 100) * 100, k = 0; f <= endK; f += 100, k++) {
    var x = xc((f - meta.start) / meta.step);
    X.strokeStyle = dim; X.beginPath();
    X.moveTo(x, TM + CH); X.lineTo(x, TM + CH + 4); X.moveTo(x, WT + WH); X.lineTo(x, WT + WH + 4); X.stroke();
    if (k % every === 0) { X.fillStyle = dim; X.fillText((f / 1000).toFixed(1), x, TM + CH + 14); X.fillText((f / 1000).toFixed(1), x, WT + WH + 14); }
  }
  X.textAlign = 'left'; X.fillStyle = dim; X.fillText('MHz', LM + PW + 6, WT + WH + 14);
  var eu = meta.start < 900000, marks = eu ? [[868100, L.markLw], [868300, L.markFo + ' / ' + L.markLw], [868500, L.markLw]] : [[915000, L.markFo]];
  X.setLineDash([4, 3]);
  for (k = 0; k < marks.length; k++) {
    if (marks[k][0] < meta.start || marks[k][0] > endK) continue;
    var mx = xc((marks[k][0] - meta.start) / meta.step);
    X.strokeStyle = text; X.globalAlpha = 0.55;
    X.beginPath(); X.moveTo(mx, TM); X.lineTo(mx, TM + CH); X.moveTo(mx, WT); X.lineTo(mx, WT + WH); X.stroke();
    X.globalAlpha = 1; X.fillStyle = text; X.textAlign = 'center';
    if (PW > 420 || marks[k][0] === (eu ? 868300 : 915000)) X.fillText(marks[k][1], mx, WT - 8);
  }
  X.setLineDash([]);
}
window.addEventListener('resize', draw);
poll();
})();
</script>)HTML";
