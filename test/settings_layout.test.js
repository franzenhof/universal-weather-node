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
  return bodyAt(src, start);
}
function bodyAt(src, start) {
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
const TABS = ['basics', 'reception', 'sensors', 'calc', 'station', 'values', 'outputs', 'display', 'system', 'alarms'];
const tabSrc = {};
{
  const at = TABS.map((t) => [t, settings.indexOf(`<div class='tab' id='${t}'>`)]).sort((a, b) => a[1] - b[1]);
  at.forEach(([t, i], k) => {
    assert.ok(i >= 0, `tab ${t} not found`);
    tabSrc[t] = settings.slice(i, k + 1 < at.length ? at[k + 1][1] : settings.length);
  });
}

// the render functions a tab calls (their fields belong to that tab)
const FUNCS = ['renderAdminPasswordField', 'renderStationValues', 'renderDashboardEditor', 'addRfSensorTable', 'renderSensorList', 'renderValueList'];
const defStart = (f) => { const m = new RegExp(`\\nvoid ${f}\\(HtmlOut& html[^;{]*\\)\\n\\{`).exec(web); assert.ok(m, `${f} not defined`); return m.index; };
const funcSrc = Object.fromEntries(FUNCS.map((f) => [f, bodyAt(web, defStart(f) + 1)]));
const calledIn = (f) => TABS.filter((t) => new RegExp(`\\b${f}\\(html[,)]`).test(tabSrc[t]));

// a rendered field: field*(html, "name" ... or name='name (a prefix like rfrebind_ matches name='rfrebind_)
const renders = (src, f) => (src.match(new RegExp(`field\\w*\\s*\\(html,\\s*"${f}"`, 'g')) || []).length
  + (src.match(new RegExp(`name='${f}${f.endsWith('_') ? '' : "'"}`, 'g')) || []).length;
// (an action built into a String first: acts += "... name='rfrebind_" counts as well)

const handler = body(web, 'void handleSettingsPost()') + body(web, 'void storeHttpsPair(') + body(web, 'void storeHttps(');

// field -> [tab, render function or null = directly in renderSettings]
const MOVED = {
  // Values -> Measurement / Sensor calibration: the board's Davis inputs, to Sources -> board inputs
  winden: ['reception', null], rainen: ['reception', null], samplesec: ['reception', null],
  windmspp: ['reception', null], windoff: ['reception', null], rainmmtip: ['reception', null], winddirtyp: ['reception', null],
  // Sensor calibration -> the station's pressure (Station tab)
  pressred: ['station', 'renderStationValues'],
  // Basics -> Web access, System -> Web UI / HTTPS / Wi-Fi off: one System section
  webadminpw: ['system', 'renderAdminPasswordField'], uiflash: ['system', null], uiage: ['system', null], httpsen: ['system', null],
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

const OUTFUNCS = ['renderWeewxSection', 'renderCustomUploads', 'renderUwnLinkSend', 'renderVirtualSensors'];
const outSrc = () => tabSrc.outputs + OUTFUNCS.map((n) => body(web, `void ${n}(HtmlOut& html`)).join('\n');

test('Values holds the measurement cycle first, then the value list and the dashboard editor; Display is the OLED only', () => {
  assert.deepStrictEqual(calledIn('renderDashboardEditor'), ['values']);
  const v = tabSrc.values;
  assert.ok(v.indexOf('T_set_measurement') < v.indexOf('renderValueList(html)') && v.indexOf('renderValueList(html)') < v.indexOf('renderDashboardEditor(html)'));
  assert.ok(!tabSrc.display.includes('renderDashboardEditor'));
  assert.ok(!web.includes('void renderOutputsOverview('), 'the outputs say their state in the section summary');
});

test('Outputs: groups by use, every section folded and closed by default, with a status in its summary', () => {
  const o = tabSrc.outputs;
  const at = (n) => o.indexOf(n);
  assert.ok(at('T_set_og_common') < at('renderWeewxSection') && at('renderWeewxSection') < at('"mqtt"') && at('"mqtt"') < at('"wxnets"') && at('"wxnets"') < at('renderCustomUploads'));
  assert.ok(at('renderCustomUploads') < at('T_set_og_db') && at('T_set_og_db') < at('"influx"') && at('"influx"') < at('"metrics"') && at('"metrics"') < at('"loxone"'));
  assert.ok(at('"loxone"') < at('T_set_og_radio') && at('T_set_og_radio') < at('"lorawan"') && at('"lorawan"') < at('renderUwnLinkSend') && at('renderUwnLinkSend') < at('renderVirtualSensors'));
  const src = outSrc().replace(/\s+/g, ' ');
  for (const id of ['mqtt', 'loxone', 'influx', 'metrics', 'wxnets', 'lorawan', 'weewx', 'uploads', 'uwnlink', 'vsens'])
    assert.match(src, new RegExp(`"${id}", true, false, (ovState|ovState\\()`), `${id}: folded, closed, with a status`);
  assert.ok(!/"\w+", true, (true|gCfg|wx|vs |anyUrl)/.test(src.replace(/"(radiooff)"/, '')), 'no output section starts open');
});

test('System: four groups in order, every section once', () => {
  const s = tabSrc.system;
  const at = (n) => s.indexOf(n);
  assert.ok(at('T_set_sg_net') < at('T(T_set_network)') && at('T(T_set_network)') < at('T(T_set_ap)') && at('T(T_set_ap)') < at('T(T_set_web_access)'));
  assert.ok(at('T(T_set_web_access)') < at('T_set_sg_update') && at('T_set_sg_update') < at('T(T_set_firmware_update_check)') && at('T(T_set_firmware_update_check)') < at('T(T_ota_title)'));
  assert.ok(at('T(T_ota_title)') < at('T_set_sg_backup') && at('T_set_sg_backup') < at('T(T_set_bk_title)') && at('T(T_set_bk_title)') < at('T(T_set_hb_title)'));
  assert.ok(at('T(T_set_hb_title)') < at('T_set_sg_maint') && at('T_set_sg_maint') < at('T(T_set_hardware)') && at('T(T_set_hardware)') < at('T(T_wz_title)') && at('T(T_wz_title)') < at('T(T_set_diagnostics)'));
  for (const t of ['T_set_network', 'T_set_ap', 'T_set_web_access', 'T_set_firmware_update_check', 'T_ota_title', 'T_set_bk_title', 'T_set_hb_title', 'T_set_hardware', 'T_set_records', 'T_set_reset_title', 'T_set_diagnostics'])
    assert.strictEqual(s.split(`T(${t})`).length - 1, 1, t);
});

test('the tab row: Basics, Reception, Station, Values, Outputs, Alarms, Display, System; Values has the row Values, Sensors, Calculations; the old tab id sources still opens Reception', () => {
  const h = fs.readFileSync(path.join(__dirname, '..', 'include/settings_pages.h'), 'utf8');
  assert.match(h, /SP_ORDER\[\] = \{ SP_BASICS, SP_SOURCES, SP_STATION, SP_VALUES, SP_OUTPUTS, SP_ALARMS, SP_DISPLAY, SP_SYSTEM \}/);
  assert.match(h, /SP_GROUP\[\] = \{ SP_VALUES, SP_SENSORS, SP_CALC \}/);
  assert.match(h, /SP_ALIASES\[\] = \{ \{ "sources", SP_SOURCES \} \}/);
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
  assert.deepStrictEqual(calledIn('addRfSensorTable'), ['reception']);
  assert.deepStrictEqual(calledIn('renderSensorList'), ['sensors']);
  const src = tabSrc.reception;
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

test('F10: the fields the wizard and the settings share are rendered by one function each, called from both', () => {
  const wizard = body(web, 'void renderWizard(');
  const SHARED = { renderLanguageField: ['uilang'], renderAdminPasswordField: ['webadminpw'], renderWifiJoinFields: ['wifissid', 'wifipass'],
    renderApNameFields: ['apssid', 'appass'], renderDeviceNameField: ['devname'], renderLocationFields: ['altitude', 'lat', 'lon'],
    renderTimeZoneField: ['tz'], renderUnitFields: ['unitsys', 'windunit'] };
  for (const [fn, names] of Object.entries(SHARED)) {
    assert.ok(new RegExp(`\\b${fn}\\(html`).test(settings), `${fn} in the settings`);
    assert.ok(new RegExp(`\\b${fn}\\(html`).test(wizard), `${fn} in the wizard`);
    const def = body(web, `\nvoid ${fn}(HtmlOut& html`);
    for (const n of names) {
      assert.strictEqual(renders(def, n), 1, `${n} rendered by ${fn}`);
      assert.strictEqual(renders(settings, n) + renders(wizard, n), 0, `${n} not rendered a second time`);
    }
  }
});
