// flash_store.h -- saving small files to InternalFS without losing the old one.
//
// Most files have a second copy in a raw flash page of its own. Losing power while
// a page of InternalFS is being erased can leave it unmountable, and begin() then
// reformats it, so a second copy inside it would be lost too.
//
// An Arduino library so that OpenPuck/ and ReversePuckFirmware/ share it.
#pragma once
#include <stddef.h>
#include <stdint.h>

// The backup pages: above the RF journal, below the lowest address a staged
// firmware update can reach (both checked in fw_update.cpp). They fill that gap.
#define STORE_BACKUP_BASE 0x88000UL
#define STORE_BACKUP_END 0x8C000UL
enum StoreBackup : uint32_t {
	STORE_BONDS = STORE_BACKUP_BASE,
	STORE_CFG = STORE_BACKUP_BASE + 0x1000,
	STORE_LIZARD = STORE_BACKUP_BASE + 0x2000,
	STORE_SWPRO = STORE_BACKUP_BASE + 0x3000,
};

// Replace `path`, then its backup. Returns false, leaving both as they were,
// unless the new file reads back intact. Writes nothing that is already there.
bool storeSave(const char *path, StoreBackup backup, const void *data,
	       size_t len);

// Just the file, for data that has no backup page. `tail` follows `data`.
bool storeSaveFile(const char *path, const void *data, size_t len,
		   const void *tail = nullptr, size_t tailLen = 0);

// CRC-32. Chainable: pass the previous result to continue over more data.
uint32_t storeCrc32(const void *data, size_t len, uint32_t crc = 0);

// Read up to `max` bytes of whichever copy `valid` accepts, preferring `path`,
// and bring the other into line. `valid` must notice damage to a file of more
// than one 128-byte block, or that is copied over a good backup. Returns the length read, or 0 if neither is
// valid. Bytes past it are 0xFF.
size_t storeLoad(const char *path, StoreBackup backup, void *data, size_t max,
		 bool (*valid)(const uint8_t *data, size_t len));

// The same for fixed-size data that cannot be recognised by its contents (the
// pairings): the file ends in a checksum. One of exactly `len` bytes predates
// that and is accepted. `data` is undefined on failure.
bool storeSaveChecked(const char *path, StoreBackup backup, const void *data,
		      size_t len);
bool storeLoadChecked(const char *path, StoreBackup backup, void *data,
		      size_t len);

// A factory reset must also do this, or the next boot restores everything.
void storeEraseBackups();
