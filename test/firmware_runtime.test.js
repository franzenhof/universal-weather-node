// Runs real firmware modules with deterministic hardware fakes. No flashing.
const {execFile, execFileSync} = require('node:child_process');
const {promisify} = require('node:util');
const run = promisify(execFile);
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {hostCxxFlags} = require('./host_cxx');
const root = path.join(__dirname, '..');
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'weathernode-runtime-'));
const common = ['src/sensors.cpp', 'src/board_io.cpp', 'src/vedirect.cpp', 'src/sources.cpp', 'src/rf_sensors_data.cpp', 'src/rf_schedule.cpp', 'src/reception_window.cpp', 'src/derived.cpp', 'src/derived_now.cpp', 'src/calibration.cpp', 'src/calibration_corr.cpp', 'src/rf_stats.cpp', 'src/rf_names.cpp', 'src/rf_idmap.cpp', 'src/rf_minrssi.cpp',
  'src/lsensors.cpp', 'src/names.cpp', 'src/board_table.cpp', 'src/value_pool.cpp', 'src/value_meta.cpp', 'src/view_meta.cpp', 'src/out_names.cpp', 'src/value_out.cpp', 'src/value_read.cpp', 'src/net_uwn.cpp', 'src/rf_keys.cpp', 'src/station_ref.cpp', 'src/station_table.cpp', 'src/station_derived.cpp', 'src/formula.cpp', 'src/views.cpp', 'src/value_ref.cpp', 'src/counter_legacy.cpp', 'src/counter_store.cpp', 'src/counter.cpp', 'src/rain_stats.cpp', 'src/series_def.cpp', 'src/series_store.cpp', 'src/placeholders.cpp', 'test/host/runtime.cpp'];
(async () => {
try {
  // generated translation headers (include/i18n_*.h, also done by every PlatformIO build)
  execFileSync(process.env.PYTHON || 'python3', ['-B', 'tools/i18n_gen.py', root], {cwd: root, stdio: 'pipe'});
  const JOBS = [
    ['sensors', common],
    ['stationtable', common],
    ['io', [...common, 'src/params.cpp']],
    ['lora', ['src/lora_transport.cpp', 'src/out_status.cpp', 'src/conn_error.cpp', 'src/i18n.cpp', 'test/host/runtime.cpp']],
    ['lora_restart', ['src/lora_transport.cpp', 'src/out_status.cpp', 'src/conn_error.cpp', 'src/i18n.cpp', 'test/host/runtime.cpp']],
    ['historybackup', ['src/history_backup.cpp']],
    ['windows', ['src/wind_window.cpp']],
    ['derived', ['src/derived.cpp']],
    ['rainstats', ['src/rain_stats.cpp', 'src/counter.cpp']],
    ['counter', ['src/counter.cpp', 'src/rain_stats.cpp']],
    ['views', [...common, 'src/units.cpp']],
    ['viewwindow', ['src/view_window.cpp']],
    ['viewread', [...common, 'src/view_state.cpp', 'src/view_window.cpp', 'src/units.cpp', 'src/computed.cpp', 'src/formula.cpp']],
    ['timesource', ['src/time_source.cpp']],
    ['gnss', ['src/nmea.cpp', 'src/time_source.cpp']],
    ['qr', ['src/qr_code.cpp', 'src/wifi_ap_logic.cpp', 'src/time_source.cpp']],
    ['wifiap', ['src/wifi_ap_logic.cpp', 'src/qr_code.cpp', 'src/time_source.cpp']],
    ['rfauto', [...common, 'src/params.cpp']],
    ['rfphases', [...common, 'src/params.cpp']],
    ['loxone', ['src/loxone_lines.cpp']],
    ['syslog', ['src/syslog_fmt.cpp']],
    ['updatestate', []],
    ['connerror', ['src/conn_error.cpp', 'src/i18n.cpp']],
    ['davis', ['lib/DavisSensorReceiver/src/DavisDecoder.cpp', 'lib/DavisSensorReceiver/src/DavisHopper.cpp', 'lib/DavisSensorReceiver/src/DavisMulti.cpp']],
    ['itplus', ['lib/TfaWeatherSensorReceiver/src/ItPlusDecoder.cpp', 'lib/TfaWeatherSensorReceiver/src/ItPlusEncoder.cpp']],
    ['fineoffset', ['lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp', 'lib/TfaWeatherSensorReceiver/src/ItPlusDecoder.cpp',
      'src/rf_sensors_data.cpp', 'src/rf_schedule.cpp', 'src/reception_window.cpp', 'src/calibration.cpp', 'src/rf_stats.cpp', 'src/rf_names.cpp', 'src/rf_idmap.cpp', 'src/rf_minrssi.cpp', 'src/lsensors.cpp', 'src/counter_legacy.cpp', 'src/counter_store.cpp', 'src/counter.cpp', 'src/rain_stats.cpp', 'src/value_pool.cpp', 'src/rf_keys.cpp', 'test/host/psram_host.cpp']],
    ['bresser_map', ['src/rf_sensors_data.cpp', 'src/rf_schedule.cpp', 'src/reception_window.cpp', 'src/calibration.cpp', 'src/rf_stats.cpp', 'src/rf_names.cpp', 'src/rf_idmap.cpp', 'src/rf_minrssi.cpp', 'src/lsensors.cpp', 'src/counter_legacy.cpp', 'src/counter_store.cpp', 'src/counter.cpp', 'src/rain_stats.cpp', 'src/value_pool.cpp', 'src/rf_keys.cpp', 'test/host/psram_host.cpp']],
    ['netids', []],
    ['otacheck', []],
    ['configsave', []],
    ['rollbackguard', []],
    ['settingspages', []],
    ['otaupload', ['src/ota_upload.cpp']],
    ['telemetry', [...common, 'src/json_payload.cpp', 'src/units.cpp', 'src/loxone_lines.cpp']],
    ['textescape', []],
    ['metrics', [...common, 'src/metrics.cpp']],
    ['influx', [...common, 'src/influx.cpp']],
    ['influxqueue', ['src/influx_queue.cpp']],
    ['httpdeadline', []],
    ['loranonces', []],
    ['weewxrec', ['src/weewx_rec.cpp']],
    ['weewxstore', ['src/weewx_rec.cpp', 'src/weewx_store.cpp']],
    ['weewxcfg', [...common, 'src/out_fields.cpp', 'src/payload_fields.cpp', 'src/weewx_rec.cpp', 'src/weewx_free.cpp', 'src/weewx_cfg.cpp']],
    ['weewxfree', [...common, 'src/weewx_free.cpp']],
    ['rfiq', ['src/rf_iq.cpp']],
    ['weewxlive', [...common, 'src/out_fields.cpp', 'src/payload_fields.cpp', 'src/weewx_rec.cpp', 'src/weewx_free.cpp', 'src/weewx_cfg.cpp', 'src/weewx_live.cpp']],
    ['srclive', [...common, 'src/params.cpp']],
    ['srcbind', [...common, 'src/params.cpp']],
    ['records_store', [...common, 'src/params.cpp', 'src/records_store.cpp', 'src/records.cpp', 'src/units.cpp', 'src/storage_write.cpp', 'src/storage_blob.cpp', 'src/storage_migrate.cpp', 'src/history_migrate.cpp']],
    ['netsensor', [...common, 'src/net_sensor.cpp']],
    ['vsensor', ['src/vsensor.cpp', 'lib/VevorSensorReceiver/src/VevorDecoder.cpp', 'src/vs_store.cpp', 'src/storage_migrate.cpp', 'src/history_migrate.cpp', 'test/host/psram_host.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetEncoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp',
      'lib/TfaWeatherSensorReceiver/src/ItPlusEncoder.cpp', 'lib/TfaWeatherSensorReceiver/src/ItPlusDecoder.cpp']],
    ['vsdavis', ['src/vsensor.cpp', 'lib/VevorSensorReceiver/src/VevorDecoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetEncoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp',
      'lib/TfaWeatherSensorReceiver/src/ItPlusEncoder.cpp', 'lib/TfaWeatherSensorReceiver/src/ItPlusDecoder.cpp']],
    ['uwnlink', ['src/uwn_link.cpp', 'src/rf_schedule.cpp', 'src/vsensor.cpp', 'lib/VevorSensorReceiver/src/VevorDecoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetEncoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp',
      'lib/TfaWeatherSensorReceiver/src/ItPlusEncoder.cpp', 'lib/TfaWeatherSensorReceiver/src/ItPlusDecoder.cpp']],
    ['fwupdate', ['src/fw_update.cpp']],
    ['ghupdate', ['src/derived.cpp']],
    ['battery_guard', []],
    ['boardsensors', []],
    ['formula', ['src/formula.cpp', 'src/derived.cpp']],
    ['computed', [...common, 'src/computed.cpp', 'src/formula.cpp']],
    ['computedrun', [...common, 'src/computed.cpp', 'src/formula.cpp', 'src/computed_run.cpp', 'src/ph_live.cpp', 'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/settings_backup.cpp']],
    ['vevor', ['lib/VevorSensorReceiver/src/VevorDecoder.cpp']],
    ['foencode', ['lib/FineOffsetSensorReceiver/src/FineOffsetEncoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp']],
    ['rf', [...common, 'src/params.cpp']],
    ['i18n', [...common, 'src/params.cpp', 'src/i18n.cpp']],
    ['wizard', [...common, 'src/params.cpp', 'src/setup_wizard.cpp']],
    ['firstsetup', []],
    ['awekas', ['src/awekas.cpp', 'src/derived.cpp']],
    ['calibration', [...common]],
    ['tzlist', []],
    ['records', ['src/records.cpp', 'src/units.cpp']],
    ['astro', ['src/astro.cpp']],
    ['backup', [...common, 'src/settings_backup.cpp', 'src/settings_backup_values.cpp', 'src/hist_cfg.cpp', 'src/dash_cfg.cpp', 'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/formula.cpp', 'src/computed.cpp']],
    ['placeholders', ['src/placeholders.cpp']],
    ['oledcustom', ['src/oled_custom.cpp']],
    ['seriesdef', ['src/value_pool.cpp', 'src/series_def.cpp', 'src/series_store.cpp', 'src/placeholders.cpp']],
    ['screensaver', ['src/screensaver.cpp']],
    ['statusled', ['src/status_led.cpp']],
    ['button', []],
    ['httputil', ['src/http_util.cpp']],
    ['rfstats', ['src/rf_stats.cpp', 'test/host/runtime.cpp']],
    ['rfconfirm', []],
    ['counterstore', [...common, 'src/storage_migrate.cpp', 'src/history_migrate.cpp']],
    ['counternvs', [...common, 'src/counter_store_nvs.cpp', 'src/storage_write.cpp', 'src/storage_blob.cpp', 'src/storage_migrate.cpp', 'src/history_migrate.cpp']],
    ['rfnames', [...common, 'src/settings_backup.cpp', 'src/config_migrate_ivo.cpp']],
    ['lsensors', [...common]],
    ['names', [...common, 'src/formula.cpp', 'src/config_migrate_names.cpp', 'src/settings_backup.cpp', 'src/ph_live.cpp', 'src/computed.cpp', 'src/computed_run.cpp', 'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/units.cpp', 'src/net_sensor.cpp']],
    ['unify', [...common, 'src/json_payload.cpp', 'src/units.cpp', 'src/loxone_lines.cpp', 'src/metrics.cpp', 'src/influx.cpp', 'src/ph_live.cpp', 'src/computed.cpp', 'src/formula.cpp', 'src/computed_run.cpp', 'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/settings_backup.cpp', 'src/net_sensor.cpp', 'src/out_filter.cpp']],
    ['outputs_golden', [...common, 'src/json_payload.cpp', 'src/units.cpp', 'src/loxone_lines.cpp', 'src/metrics.cpp', 'src/influx.cpp', 'src/net_sensor.cpp', 'src/out_filter.cpp',
      'src/ha_rf.cpp', 'src/value_ha.cpp', 'src/ha_discovery.cpp', 'src/ha_announced.cpp', 'src/ha_entities.cpp', 'src/out_status.cpp', 'src/ph_live.cpp', 'src/computed.cpp', 'src/formula.cpp', 'src/computed_run.cpp',
      'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/settings_backup.cpp']],
    ['seqlock', []],
    ['units', ['src/units.cpp']],
    ['corr_units', ['src/units.cpp', 'src/value_pool.cpp']],
    ['valuekeys', [...common]],
    ['freshness', [...common, 'src/ph_live.cpp', 'src/computed.cpp', 'src/formula.cpp', 'src/computed_run.cpp', 'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/settings_backup.cpp', 'src/units.cpp', 'src/net_sensor.cpp']],
    ['oldkeys', ['src/config_oldkeys.cpp', 'src/storage_write.cpp', 'test/host/runtime.cpp']],
    ['storageblob', ['src/storage_blob.cpp', 'src/storage_migrate.cpp', 'src/history_migrate.cpp', 'test/host/runtime.cpp']],
    ['lockorder', [...common]],
    ['valuepool', ['src/value_pool.cpp']],
    ['boardtable', [...common]],
    ['valuemeta', [...common]],
    ['viewmeta', [...common]],
    ['outnames', [...common]],
    ['outfilter', [...common, 'src/out_filter.cpp']],
    ['valueread', [...common]],
    ['stationref', [...common]],
    ['srcrefs', [...common, 'src/params.cpp']],
    ['configmigrate_views', [...common, 'src/config_migrate_views.cpp', 'src/formula.cpp']],
    ['configmigrate', [...common, 'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/formula.cpp', 'src/computed.cpp', 'src/settings_backup.cpp']],
    ['valueref', [...common]],
    ['configmigratehistory', [...common, 'src/config_migrate_history.cpp', 'src/hist_cfg.cpp', 'src/dash_cfg.cpp', 'src/history_migrate.cpp', 'src/computed.cpp', 'src/formula.cpp']],
    ['historymigrate', ['src/history_migrate.cpp', 'src/storage_migrate.cpp']],
    ['historymigratereal', [...common, 'src/config_migrate_history.cpp', 'src/hist_cfg.cpp', 'src/dash_cfg.cpp', 'src/history_migrate.cpp', 'src/computed.cpp', 'src/formula.cpp']],
    ['histcfg', [...common, 'src/hist_cfg.cpp', 'src/computed.cpp', 'src/formula.cpp']],
    ['settingsvals', [...common, 'src/settings_vals.cpp', 'src/hist_cfg.cpp', 'src/computed.cpp', 'src/formula.cpp', 'src/computed_run.cpp', 'src/ph_live.cpp', 'src/config_migrate_ivo.cpp',
      'src/config_migrate_computed.cpp', 'src/settings_backup.cpp', 'src/units.cpp', 'src/i18n.cpp', 'src/net_sensor.cpp', 'src/view_state.cpp', 'src/view_window.cpp', 'src/records.cpp']],
    ['dashcfg', [...common, 'src/hist_cfg.cpp', 'src/dash_cfg.cpp', 'src/dash_issue.cpp', 'src/i18n.cpp', 'src/computed.cpp', 'src/formula.cpp']],
    ['mappingdefaults', [...common, 'src/mapping_defaults.cpp', 'src/out_fields.cpp']],
    ['poolnames', [...common, 'src/pool_names.cpp']],
    ['rfminrssi', [...common, 'src/settings_backup.cpp', 'src/config_migrate_ivo.cpp']],
    ['supportreport', [...common, 'src/support_report.cpp', 'src/settings_backup.cpp', 'src/config_migrate_ivo.cpp']],
    ['netcheck', ['src/net_check.cpp']],
    ['wxtargets', []],
    ['mqttsession', []],
    ['alarmqueue', []],
    ['hagroups', []],
    ['haann', ['src/ha_announced.cpp', 'src/views.cpp']],
    ['storage', ['src/storage_migrate.cpp', 'src/history_migrate.cpp']],
    ['configsanitize', ['src/config_sanitize.cpp', 'src/loxone_lines.cpp']],
    ['lwinterval', []],
    ['configmerge', ['src/config_merge.cpp']],
    ['settingsreset', ['src/settings_reset.cpp', 'src/storage_write.cpp']],
    ['restart', []],
    ['resethistory', ['src/reset_history.cpp', 'src/storage_migrate.cpp', 'src/history_migrate.cpp']],
    ['tlsgate', ['src/tls_gate.cpp']],
    ['backoff', []],
    ['https', ['src/https_cert.cpp', 'src/storage_migrate.cpp', 'src/history_migrate.cpp']],
    ['rfautosearch', ['src/rf_autosearch.cpp']],
    ['rfschedule', ['src/rf_schedule.cpp']],
    ['rfplan', ['src/rf_plan.cpp']],
    ['rfspectrum', ['src/rf_spectrum.cpp']],
    ['rfprobe', ['src/rf_probe.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp']],
    ['httpchunked', []],
    ['reception', ['src/reception_window.cpp', 'src/rf_schedule.cpp']],
    ['manifest', ['src/web_manifest.cpp', 'src/i18n.cpp']],
    ['alarms', ['src/alarms.cpp', 'src/placeholders.cpp', 'src/units.cpp', 'src/value_pool.cpp']],
    ['notify', ['src/notify.cpp', 'src/placeholders.cpp']],
    ['hashutil', ['src/uwn_link.cpp', 'src/rf_schedule.cpp', 'src/vsensor.cpp', 'lib/VevorSensorReceiver/src/VevorDecoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetEncoder.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp',
      'lib/TfaWeatherSensorReceiver/src/ItPlusEncoder.cpp', 'lib/TfaWeatherSensorReceiver/src/ItPlusDecoder.cpp']],
    ['rfidmap', ['src/rf_idmap.cpp']],
    ['wxformats', ['src/wx_formats.cpp', 'src/derived.cpp']],
    ['cmxjson', ['src/cmx_json.cpp']],
    ['overviewrows', []],
    ['outfields', [...common, 'src/out_fields.cpp', 'src/payload_fields.cpp']],
    ['lwapply', [...common, 'src/out_fields.cpp', 'src/payload_fields.cpp', 'src/lw_apply.cpp']],
    ['lwnames', [...common, 'src/out_fields.cpp', 'src/payload_fields.cpp', 'src/lw_names.cpp']],
    ['outfieldsrun', [...common, 'src/out_fields.cpp', 'src/out_fields_run.cpp', 'src/wx_fields.cpp', 'src/ph_live.cpp', 'src/computed.cpp', 'src/formula.cpp', 'src/computed_run.cpp', 'src/config_migrate_ivo.cpp', 'src/config_migrate_computed.cpp', 'src/settings_backup.cpp', 'src/units.cpp', 'src/net_sensor.cpp']],
    ['outrefsstore', [...common, 'src/out_fields.cpp', 'src/out_refs_store.cpp']],
    ['outwindow', [...common, 'src/out_fields.cpp']],
    ['configmigrate_net', [...common, 'src/config_migrate_net.cpp', 'src/out_refs_store.cpp', 'src/out_fields.cpp']],
    ['configmigrate_outputs', [...common, 'src/config_migrate_outputs.cpp', 'src/out_fields.cpp']],
    ['wxfields', [...common, 'src/wx_fields.cpp', 'src/out_fields.cpp', 'src/wx_requests.cpp', 'src/wx_formats.cpp', 'src/awekas.cpp', 'src/cmx_json.cpp']],
    ['wxrequests', ['src/wx_requests.cpp', 'src/wx_formats.cpp', 'src/awekas.cpp', 'src/derived.cpp', 'test/host/psram_host.cpp']],
    ['outstatus', ['src/out_status.cpp', 'test/host/runtime.cpp']],
    ['health', ['src/health.cpp', 'src/out_status.cpp', 'src/tls_gate.cpp', 'test/host/runtime.cpp']],
    ['rftrace', [...common, 'src/rf_trace.cpp', 'lib/FineOffsetSensorReceiver/src/FineOffsetDecoder.cpp',
      'lib/TfaWeatherSensorReceiver/src/ItPlusDecoder.cpp']],
    ['valueha', [...common, 'src/value_ha.cpp', 'src/ha_announced.cpp', 'src/ha_entities.cpp', 'src/units.cpp']],
    ['pvtopics', [...common, 'src/pv_topics.cpp', 'src/units.cpp', 'src/station_table.cpp', 'src/computed.cpp', 'src/formula.cpp']],
    ['haentities', [...common, 'src/ha_entities.cpp', 'src/units.cpp']],
    ['harf', [...common, 'src/json_payload.cpp', 'src/units.cpp', 'src/ha_rf.cpp', 'src/ha_announced.cpp', 'src/out_filter.cpp', 'src/ha_entities.cpp']],
    ['history', [...common.filter((f) => f !== 'test/host/runtime.cpp'), 'src/units.cpp']],   // includes runtime.cpp + history.cpp
    ['history_remove', [...common.filter((f) => f !== 'test/host/runtime.cpp'), 'src/units.cpp', 'src/records.cpp']],   // includes runtime.cpp + history.cpp
    ['board', [...common, 'src/params.cpp']],
    ['rf_band', [...common, 'src/params.cpp', 'src/config_sanitize.cpp', 'src/loxone_lines.cpp']],
    ['payloadfields', ['src/payload_fields.cpp', 'src/payload_binary.cpp', 'test/payload_v4_oracle.cpp']],
    ['payload', [...common, 'src/lora_payload.cpp', 'src/payload_binary.cpp', 'src/payload_fields.cpp', 'src/units.cpp',
      '.pio/libdeps/heltec_wifi_lora_32_V4/CayenneLPP/src/CayenneLPP.cpp',
      '.pio/libdeps/heltec_wifi_lora_32_V4/CayenneLPP/src/CayenneLPPPolyline.cpp']],
  ];
  // Every program compiles and runs on its own (its own sources, its own binary): a pool of workers, one per core
  // (UWN_JOBS overrides), the output collected and printed in the table's order. The first failure stops the
  // workers from starting more and is reported with its compiler / program output.
  const list = JOBS.filter(([name]) => !process.env.UWN_ONLY || new RegExp(process.env.UWN_ONLY).test(name));   // e.g. UWN_ONLY='^src'
  const width = Math.max(1, Number(process.env.UWN_JOBS) || (os.availableParallelism ? os.availableParallelism() : os.cpus().length));
  const out = new Array(list.length);
  let next = 0, failed = null;
  const flags = [
    '-std=c++11', '-pthread', '-Wall', '-Wextra', '-Werror', '-DUWN_HOST_TEST_ACCESS', '-DUWN_LOCK_CHECK',
    '-I', 'test/host', '-I', 'src', '-I', 'include', '-I', 'lib/TfaWeatherSensorReceiver/src', '-I', 'lib/FineOffsetSensorReceiver/src', '-I', 'lib/VevorSensorReceiver/src',
    '-I', 'lib/DavisSensorReceiver/src',
    '-I', '.pio/libdeps/heltec_wifi_lora_32_V4/ArduinoJson/src',
    '-I', '.pio/libdeps/heltec_wifi_lora_32_V4/CayenneLPP/src',
    '-include', 'cstdint',   // CayenneLPPPolyline.h includes <stdint.h> only under ESP-IDF; GCC 15's <vector> no longer brings it
    ...hostCxxFlags(),   // sanitizers (host_cxx.js)
  ];
  const BUF = 64 * 1024 * 1024;
  async function worker() {
    while (!failed && next < list.length) {
      const i = next++;
      const [name, sources] = list[i];
      const exe = path.join(tmp, name);
      try {
        await run(process.env.CXX || 'c++', [...flags, ...new Set(sources), `test/firmware_${name}.cpp`, '-o', exe], {cwd: root, maxBuffer: BUF});
        const r = await run(exe, [], {cwd: root, maxBuffer: BUF});
        out[i] = r.stdout + r.stderr + `Firmware ${name} regressions passed.\n`;
      } catch (error) {
        if (!failed) failed = {name, error};
      }
    }
  }
  await Promise.all(Array.from({length: width}, worker));
  for (const o of out) if (o) process.stdout.write(o);
  if (failed) {
    const e = failed.error;
    process.stderr.write(`Firmware ${failed.name} FAILED\n` + (e.stdout || '') + (e.stderr || '') + (e.stdout || e.stderr ? '' : String(e)) + '\n');
    process.exitCode = 1;
  }
} catch (error) {
  if (error.stderr) process.stderr.write(error.stderr);
  throw error;
} finally {
  fs.rmSync(tmp, {recursive: true, force: true});
}
})();
