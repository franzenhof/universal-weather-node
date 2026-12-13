#pragma once
// WeeWX flash tier on the device (plan C9, step 3): WxFs on Arduino LittleFS, on the
// reserved `files` partition (partitions.csv), mounted at WX_LFS_BASE.
//
// Mounted only while the WeeWX output is on with "keep across restarts" (step 4
// wires it; nothing calls this yet). The first mount of the empty partition
// formats it (a few seconds, once). Not thread-safe: the caller serialises
// append / read / mount (one lock around the WxStore, step 4).
#include "weewx_store.h"

constexpr char WX_LFS_BASE[]  = "/files";
constexpr char WX_LFS_LABEL[] = "files";

bool  wxLfsMount();     // mounts (formats on failure); true when mounted
void  wxLfsUnmount();   // closes an open read and unmounts
bool  wxLfsMounted();
WxFs* wxLfsFs();        // the adapter; valid while mounted
