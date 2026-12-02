#pragma once
// History backup and restore, device part (format: history_backup.h).
#include <stddef.h>
#include <stdint.h>
#include <WString.h>

// The backup file in a PSRAM buffer (free() it); nullptr = the clock is not
// set yet (the history blobs carry wall-clock times) or no memory.
uint8_t* historyBackupBuild(size_t& len, const char* firmware);

enum HistoryRestoreResult : uint8_t { HR_OK = 0, HR_INVALID, HR_NEWER, HR_EMPTY };
// Checks every section first; only a file that is valid as a whole is written:
// storage sealed (no store saves its RAM copy over it any more), the
// sections written to their flash places (a tier / part missing in the file
// is deleted: the file replaces what is there), the rain record also to RTC
// RAM. The caller restarts the node right after (the seal stays until then).
// restored / failed: bit (1 << HbTag) per part written / whose write failed.
HistoryRestoreResult historyBackupRestore(const uint8_t* in, size_t n, uint8_t& restored, uint8_t& failed);
