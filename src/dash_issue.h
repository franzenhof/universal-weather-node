#pragma once
// The plain sentence for a refused dashboard (DashIssue of dashCheck): which chart (its title as the editor shows it, or its
// number), which value (by its name, not the internal ID), why and what to do. Host-tested (test/firmware_dashcfg.cpp).
#include "dash_cfg.h"
#include "i18n_keys.h"

// A value's readable name for the user ("garten.press (BME280)"); empty when it cannot be resolved (then the key is used).
typedef void (*DashNameFn)(const char* ref, char* out, size_t len);

// The preset charts of the dashboard page: a title "@key" is shown as text.
struct DashPreset { const char* key; TextId text; };
extern const DashPreset DASH_PRESETS[];
extern const int        DASH_PRESETS_N;

void dashIssueText(const DashIssue& is, const DashCfg& d, DashNameFn name, char* out, size_t len, HcResolveFn fn = hcResolve);
