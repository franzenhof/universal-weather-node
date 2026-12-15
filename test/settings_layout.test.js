// The tab layout of the settings page (src/web_api.cpp renderSettings): Sources = what comes in, Sensors = what I have and what it is
// called, Values = what I make of it, Outputs = where it goes, Display = the dashboard and the OLED, System = the device. Fields that
// moved between tabs are rendered exactly once, in their tab, and still handled by the one settings handler (POST /api/settings):
// a move changes the page, never a field name.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const web = fs.readFileSync(path.join(__dirname, '..', 'src/web_api.cpp'), 'utf8');

function body(src, signature) {
  const start = src.indexOf(signature);
  assert.ok(start >= 0, `${signature} not found`);
  let depth = 0;
  const i = src.indexOf('{', start);
  for (let j = i; j < src.length; j++) {
    if (src[j] === '{') depth++;
    else if (src[j] === '}' && --depth === 0) return src.slice(i, j + 1);
  }
  throw new Error('unbalanced ' + signature);
}

const settings = body(web, 'void renderSettings(');
// the source of each tab: from its <div class='tab' id='...'> to the next one
const TABS = ['basics', 'sources', 'sensors', 'calc', 'station', 'values', 'outputs', 'display', 'system', 'alarms'];
const tabSrc = {};
{
  const at = TABS.map((t) => [t, settings.indexOf(`<div class='tab' id='${t}'>`)]).sort((a, b) => a[1] - b[1]);
  at.forEach(([t, i], k) => {
    assert.ok(i >= 0, `tab ${t} not found`);
    tabSrc[t] = settings.slice(i, k + 1 < at.length ? at[k + 1][1] : settings.length);
  });
}

// the render functions a tab calls (their fields belong to that tab)
const FUNCS = ['renderStationValues', 'renderDashboardEditor', 'addRfSensorTable', 'renderSensorList', 'renderValueList'];
const funcSrc = Object.fromEntries(FUNCS.map((f) => [f, body(web, `void ${f}(HtmlOut& html)\n{`)]));
const calledIn = (f) => TABS.filter((t) => new RegExp(`\\b${f}\\(html\\)`).test(tabSrc[t]));

// a rendered field: field*(html, "name" ... or name='name (a prefix like rfrebind_ matches name='rfrebind_)
const renders = (src, f) => (src.match(new RegExp(`field\\w*\\s*\\(html,\\s*"${f}"`, 'g')) || []).length
  + (src.match(new RegExp(`name='${f}${f.endsWith('_') ? '' : "'"}`, 'g')) || []).length;
// (an action built into a String first: acts += "... name='rfrebind_" counts as well)

const handler = body(web, 'void handleSettingsPost()') + body(web, 'void storeHttpsPair(') + body(web, 'void storeHttps(');

// field -> [tab, render function or null = directly in renderSettings]
const MOVED = {
  // Values -> Measurement / Sensor calibration: the board's Davis inputs, to Sources -> board inputs
  winden: ['sources', null], rainen: ['sources', null], samplesec: ['sources', null],
  windmspp: ['sources', null], windoff: ['sources', null], rainmmtip: ['sources', null], winddirtyp: ['sources', null],
  // Sensor calibration -> the station's pressure (Station tab)
  pressred: ['station', 'renderStationValues'],
  // Basics -> Web access, System -> Web UI / HTTPS / Wi-Fi off: one System section
  webadminpw: ['system', null], uiflash: ['system', null], uiage: ['system', null], httpsen: ['system', null],
  httpport: ['system', null], httpscert: ['system', null], httpskey: ['system', null],
  wifien: ['system', null], webapien: ['system', null], radiooffok: ['system', null],
  // the maintenance of a ★ radio sensor: from the radio table into its row of the sensor list (Sensors)
  rfrebind_: ['sensors', 'renderSensorList'], rfreplace: ['sensors', 'renderSensorList'],
};

test('every moved field is rendered exactly once, in its tab', () => {
  const bad = [];
  for (const [f, [tab, fn]] of Object.entries(MOVED)) {
    const all = renders(settings, f) + FUNCS.reduce((n, g) => n + renders(funcSrc[g], f), 0);
    if (all !== 1) bad.push(`${f}: rendered ${all}x`);
    const here = fn ? renders(funcSrc[fn], f) === 1 && calledIn(fn).join() === tab : renders(tabSrc[tab], f) === 1;
    if (!here) bad.push(`${f}: not in ${tab}`);
  }
  assert.deepStrictEqual(bad, []);
});

test('every moved field is still handled by the settings handler', () => {
  const missing = Object.keys(MOVED).filter((f) => !handler.includes(`"${f}`));
  assert.deepStrictEqual(missing, []);
});

test('Display holds the dashboard editor, Outputs only the data paths out', () => {
  assert.deepStrictEqual(calledIn('renderDashboardEditor'), ['display']);
  assert.ok(!/"dashboard"\)/.test(body(web, 'void renderOutputsOverview(')), 'no dashboard row in the outputs overview');
  assert.ok(tabSrc.display.indexOf('renderDashboardEditor(html)') < tabSrc.display.indexOf('T_set_disp_title'), 'dashboard before the OLED');
});

test('no calibration section; the web settings are one System section, Wi-Fi off keeps its anchor and confirm', () => {
  assert.ok(!settings.includes('"calibration"'));
  assert.ok(!tabSrc.basics.includes('T_set_web_access'));
  assert.ok(tabSrc.system.includes('T(T_set_web_access)'));
  assert.ok(tabSrc.system.includes("id='radiooff'"));
  assert.ok(handler.includes('radioOffCheck('), 'Wi-Fi off is still refused unless confirmed');
  assert.ok(tabSrc.basics.includes('T_set_units_default'));
});

test('the radio table is intake in Sources, under the receiver; Sensors keeps the list and a notice of new sensors', () => {
  assert.deepStrictEqual(calledIn('addRfSensorTable'), ['sources']);
  assert.deepStrictEqual(calledIn('renderSensorList'), ['sensors']);
  const src = tabSrc.sources;
  assert.ok(src.indexOf('"receiver"') < src.indexOf('addRfSensorTable(html)') && src.indexOf('addRfSensorTable(html)') < src.indexOf('renderNetworkSensors(html)'));
  assert.ok(src.includes("'/api/settings/rfsensors'"), 'the live refresh goes along');
  const table = funcSrc.addRfSensorTable, list = funcSrc.renderSensorList;
  for (const t of ['T_set_rebind', 'T_set_replaces_q']) {
    assert.ok(!table.includes(t), `${t} left the radio table`);
    assert.ok(list.includes(t), `${t} in the sensor list`);
  }
  assert.ok(list.includes('T_set_rf_twin_hint') && list.includes('TF(T_set_rf_new_notice'));
  assert.ok(/ls < 0 && rfTwinIndex\(id\)/.test(table), 'the radio table warns of a shared ID only for a sensor that is not ★');
});

test('the Station section has its own tab between Calculations and Values (anchor #stationder), Calculations holds only the own formulas', () => {
  assert.deepStrictEqual(calledIn('renderStationValues'), ['station']);
  const st = tabSrc.station;
  assert.ok(st.indexOf('"stationder"') >= 0 && st.indexOf('"stationder"') < st.indexOf('renderStationValues(html)'), 'the section opens with the stationder anchor');
  assert.ok(settings.indexOf("<div class='tab' id='calc'>") < settings.indexOf("<div class='tab' id='station'>")
    && settings.indexOf("<div class='tab' id='station'>") < settings.indexOf("<div class='tab' id='values'>"), 'Calculations -> Station -> Values');
  assert.ok(!tabSrc.calc.includes('stationder') && !tabSrc.outputs.includes('stationder'));
  assert.ok(/renderComputedSensors\(html\)/.test(tabSrc.calc));
});

test('the derived fields (dew, feels, vpd, cloudbase, qnh): one row each under Station, posted as dfo_<key> / dfi_<key>_<input>, saved through dfRefCheck', () => {
  const st = funcSrc.renderStationValues, df = body(web, 'void renderDerivedFields(HtmlOut& html)');
  assert.ok(st.includes('renderDerivedFields(html)'));
  assert.ok(!st.includes('T_set_vals_station'), 'no second heading above the section\'s own title');
  for (const k of ['"dfo_%s"', '"dfi_%s_%s"']) assert.ok(df.includes(k) || handler.includes(k), k);
  assert.ok(/capture\(oname,/.test(df) && /capture\(name,/.test(df), 'the references are in the settings backup (captured fields)');
  assert.ok(df.includes('T_cs_df_qff') && /df == DF_QNH && qff/.test(df), 'QNH with QFF is read-only');
  assert.ok(df.includes("class='dfmode'") && df.includes('1u << f.inQuantity[i]') && df.includes('1u << f.quantity'), 'a mode select; inputs and own value offer values of their quantity');
  assert.ok(!/name='dfmode|name=\\'dfmode/.test(df), 'the mode select is not posted');
  assert.ok(/dfRefCheck\(df, in, v\.c_str\(\), why, path/.test(handler) && /dfSetRef\(df, in, v\.c_str\(\)\)/.test(handler), 'a restore checks like a save');
  assert.ok(/T_set_sv_rej_cycle, label, String\(path\)/.test(handler.slice(handler.indexOf('dfRefCheck'))) && handler.includes('gDfRefusalOf = (int8_t)df'), 'a refusal with its reason, shown under the field');
  assert.ok(df.includes('gDfRefusalOf == df'));
  assert.ok(web.includes("data-defmap='sv_,dfo_,dfi_'"), 'Default mapping resets the derived fields too');
});
