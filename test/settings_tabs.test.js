// One settings page per tab (TODO 68, include/settings_pages.h): GET /api/settings?tab=<id> renders one page, its form posts only
// that page's fields, and POST /api/settings changes only the fields it gets. Saving one page therefore leaves every other page's
// settings alone as long as (1) every field is read by the handler only when it is posted, and (2) where one field decides how
// others are read (a gate: dispmode -> dispbat, dhn -> dh*, vh_ -> va_ / vb_ ...), the gate and its fields are on the same page.
// (1) is the handler's rule (storeText / storeInt / applyNum / applyCheck / formHas); (2) is checked here, against the page that
// renders each group. Also: every section anchor of the page table is on its page, and every settings link in the firmware, the
// dashboard, the texts and the docs names a page or an anchor of the table.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const root = path.join(__dirname, '..');
const read = (f) => fs.readFileSync(path.join(root, f), 'utf8');
const web = read('src/web_api.cpp');
const pagesH = read('include/settings_pages.h');

function body(src, start) {
  let depth = 0;
  const i = src.indexOf('{', start);
  for (let j = i; j < src.length; j++) {
    if (src[j] === '{') depth++;
    else if (src[j] === '}' && --depth === 0) return src.slice(i, j + 1);
  }
  throw new Error('unbalanced at ' + start);
}
// the definition of a render function (not a declaration): "void name(HtmlOut& html ...)\n{"
function defOf(name) {
  const m = new RegExp(`\\nvoid ${name}\\(HtmlOut& html[^)]*\\)\\n\\{`).exec(web);
  return m ? body(web, m.index) : null;
}

// the pages of the table, in its order
const PAGES = pagesH.match(/SP_IDS\[SP_COUNT\] = \{([^}]*)\}/)[1].match(/"(\w+)"/g).map((s) => s.slice(1, -1));
const ENUM = pagesH.match(/enum SettingsPage[^{]*\{([^}]*)\}/)[1].match(/SP_\w+/g).filter((e) => e !== 'SP_COUNT');
const ANCHORS = Object.fromEntries([...pagesH.matchAll(/\{ "([\w-]+)", (SP_\w+) \}/g)].filter((m) => m[1] !== "sources").map((m) => [m[1], PAGES[ENUM.indexOf(m[2])]]));

// each page's source: its `if (on(SP_X)) { ... }` block of renderSettings with every render function it calls, recursively
const settings = body(web, web.indexOf('void renderSettings('));
const pageSrc = {};
for (const [k, e] of ENUM.entries()) {
  const at = settings.indexOf(`if (on(${e})) {`);
  assert.ok(at >= 0, `no block for ${e}`);
  let src = body(settings, at);
  const seen = new Set();
  for (let more = true; more;) {
    more = false;
    for (const m of src.matchAll(/\b([A-Za-z]\w*)\(html\b/g)) {
      if (seen.has(m[1])) continue;
      seen.add(m[1]);
      const b = defOf(m[1]);
      if (b) { src += b; more = true; }
    }
  }
  pageSrc[PAGES[k]] = src;
}
const pagesWith = (needle) => PAGES.filter((p) => pageSrc[p].includes(needle));

test('the page table: ten pages by enum, the ids of the old one-page tabs', () => {
  assert.deepStrictEqual(PAGES, ['basics', 'reception', 'station', 'sensors', 'calc', 'values', 'outputs', 'alarms', 'display', 'system']);
  assert.ok(Object.keys(ANCHORS).length >= 20);
});

test('only the page asked for is rendered; a backup renders all of them; the form posts back to its page', () => {
  assert.match(settings, /const bool allPages = !gCapture\.isNull\(\);/);
  assert.match(settings, /auto on = \[&\]\(SettingsPage p\) \{ return allPages \|\| p == page; \};/);
  assert.match(settings, /action='\/api\/settings\?tab="; html \+= SP_IDS\[page\]/);
  // no field outside a page block: the settings form holds the `form` marker and the page's own fields only
  let outside = settings;
  for (const e of ENUM) outside = outside.replace(body(settings, settings.indexOf(`if (on(${e})) {`)), '');
  assert.ok(!/field(Text|Check|Select|Secret|TimeZone)\s*\(html/.test(outside), 'a field outside the page blocks');
  assert.deepStrictEqual([...outside.matchAll(/<input[^>]*name='(\w+)'/g)].map((m) => m[1]), ['form'], 'only the form marker outside the pages');
});

test('every field group the handler reads as a whole (a gate and its fields) is on one page', () => {
  const GROUPS = [
    ['display', ['"dispmode"', '"dispbat"']],                         // dispbat only with dispmode (no hidden 0)
    ['display', ['"dsp%d"']],                                          // dsp0 gates the screen mask dsp0..n
    ['values', ['dashEditor(']],                                      // dhn / dh<i>t / g / c / k: the whole chart list
    ['outputs', ['"lww%d"']],                                          // lww1 gates the 4-byte choice
    ['outputs', ['"vsen"', '"vs%dt"', '"vs%de"', '"vs%dc"', '"vs%d_%s"']],   // vsen gates the virtual sensors
    ['calc', ['"cg%don"', '"cv%dk"', '"cv%df"', '"cg%did"']],         // the computed section: saved as a whole
    ['values', ['valsTable(']],                                        // vh_ -> va_ / vb_, vq_ -> vo_ / vk_ / vu_, vf_ -> vd_, dhnew
    ['values', ['"rainweek"', '"_o"']],                                // a rain start value only when it differs from rainweek_o
    ['reception', ["name='rfst_", "name='rfso_"]],                       // a state select only when it differs from the shown one
    ['reception', ["name='rfco_", "' name='rfc", "name='rfcp_"]],        // a correction row only when it differs from its snapshot
    ['reception', ['totalField("rftotr_"']],                             // a start total only when it differs from rftotr_o_
    ['reception', ['"ns%dt"', '"ns%df"', '"ns%da"']],                    // a network slot only with its type
    ['system', ['"wifissid"', '"wifipass"', '"wifinotest"']],         // the Wi-Fi change: SSID, password, test
    ['system', ['"wifien"', '"webapien"', "name='radiooffok'"]],           // Wi-Fi / web interface off: only with the confirmation
  ];
  const bad = [];
  for (const [page, needles] of GROUPS)
    for (const n of needles) {
      const at = pagesWith(n);
      if (at.join() !== page) bad.push(`${n}: on ${at.join(', ') || 'no page'}, expected ${page}`);
    }
  assert.deepStrictEqual(bad, []);
  // the vals table builds those names (include/vals_table.h) and is started only on the Values page
  const vt = read('include/vals_table.h');
  for (const n of ['name="vh_', 'name="va_', 'name="vb_', 'name="vq_', 'name="vk_', 'name="vu_', 'name="vf_', 'name="vd_', 'name="dhnew"']) assert.ok(vt.includes(n), n);
});

test('the Alarms page has its own form; the settings form is not on it', () => {
  const alarms = body(settings, settings.indexOf('if (on(SP_ALARMS)) {'));
  assert.ok(alarms.includes("<form id='aform' method='POST' action='/api/alarms/save?tab=alarms'>"));
  assert.match(settings, /if \(page != SP_ALARMS \|\| allPages\) \{\s+\/\/ the Alarms page has its own form/);
  assert.match(web, /"Location", "\/api\/settings\?tab=alarms&saved=1"/);
});

test('each anchor of the page table is rendered on its page', () => {
  const bad = [];
  for (const [id, page] of Object.entries(ANCHORS)) {
    const at = PAGES.filter((p) => new RegExp(`sectionStart\\([^;]*"${id}"[,)]|id='${id}'`).test(pageSrc[p]));
    if (at.join() !== page) bad.push(`${id}: on ${at.join(', ') || 'no page'}, table says ${page}`);
  }
  assert.deepStrictEqual(bad, []);
});

test('every link to a settings section names a page or an anchor of the table (firmware, dashboard, texts, docs)', () => {
  const docs = fs.readdirSync(path.join(root, 'docs')).filter((f) => f.endsWith('.md')).map((f) => 'docs/' + f);
  const files = ['src/web_api.cpp', 'include/chart_page.h', 'include/vals_table.h', 'README.md', ...docs,
    ...['en', 'de', 'fr', 'nl'].map((l) => `i18n/${l}.json`)];
  const bad = [];
  for (const f of files) {
    const src = read(f);
    for (const m of src.matchAll(/\/api\/settings(?:\?tab=(\w+)[^#'"\s)]*)?#([\w-]+)/g)) {
      const [, tab, hash] = m;
      const page = PAGES.includes(hash) ? hash : ANCHORS[hash];
      if (!page) bad.push(`${f}: #${hash} unknown`);
      else if (tab && tab !== page) bad.push(`${f}: ?tab=${tab}#${hash} is on ${page}`);
    }
    for (const m of src.matchAll(/\/api\/settings\?tab=(\w+)/g)) if (!PAGES.includes(m[1])) bad.push(`${f}: ?tab=${m[1]} unknown`);
  }
  // the in-page links of the settings (href='#x' in a section, the value list's "-> computed"): a section of some page
  for (const src of [...Object.values(pageSrc), read('include/vals_table.h')])
    for (const m of src.matchAll(/href=\\?["']#([a-z][\w-]*)/g))
      if (!PAGES.includes(m[1]) && !ANCHORS[m[1]]) bad.push(`href='#${m[1]}' unknown`);
  assert.deepStrictEqual([...new Set(bad)], []);
});

test('Values table: a simple view by default, Details remembered per browser, the hidden columns still posted', () => {
  const vl = defOf('renderValueList');
  assert.ok(vl.includes("<div id='vtab' class='vsim'>") && vl.includes("id='vdet'"));
  assert.ok(vl.includes("localStorage.getItem('wnValsDetails')") && vl.includes("localStorage.setItem('wnValsDetails'"));
  assert.ok(!/id='vdet'[^>]*name=/.test(vl), 'the switch itself is not posted');
  const css = web.slice(web.indexOf('.vsim .vr,'), web.indexOf('\n', web.indexOf('.vsim .vr>')));
  assert.ok(css.includes('display:none') && !css.includes('disabled') && !css.includes('visibility'), 'hidden by display:none only (still posted)');
});
