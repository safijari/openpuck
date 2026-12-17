// flash_store.h -- saving small files to InternalFS without losing the old one.
//
// An Arduino library so that OpenPuck/ and ReversePuckFirmware/ share it.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Replace `path` with `head` followed by `body`. Returns false, leaving the old
// file as it was, unless the new contents read back intact. Writes nothing if
// the file already holds them.
bool storeSave(const char *path, const void *head, size_t headLen,
	       const void *body = nullptr, size_t bodyLen = 0);

// The same for data worth a second copy (the pairings). Both carry a checksum,
// and the second lives outside InternalFS: losing power while a page of that is
// being erased can leave it unmountable, and begin() then reformats it.
bool storeSaveBacked(const char *path, const void *data, size_t len);

// Read whichever copy is valid, preferring `path`. A `path` of exactly `len`
// bytes predates the checksum and is accepted. `data` is undefined on failure.
bool storeLoadBacked(const char *path, void *data, size_t len);

// A factory reset must also do this, or the next boot restores the pairings.
void storeEraseBackup();

// Raw flash page for the second copy: above the RF journal, below the lowest
// address a staged firmware update can reach (both checked in fw_update.cpp).
#define STORE_BACKUP_ADDR 0x88000UL
#define STORE_BACKUP_END (STORE_BACKUP_ADDR + 4096UL)
