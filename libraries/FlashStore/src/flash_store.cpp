#include "flash_store.h"
#include <Arduino.h>
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <flash/flash_nrf5x.h>
#include <string.h>
using namespace Adafruit_LittleFS_Namespace;

// One name for every file, so an interrupted save leaves at most one orphan.
// All saves run in setup() or loop(), never concurrently.
#define TMP_FILE "/save.tmp"

uint32_t storeCrc32(const void *data, size_t len, uint32_t crc)
{
	const uint8_t *p = (const uint8_t *)data;
	crc = ~crc;
	while (len--) {
		crc ^= *p++;
		for (int i = 0; i < 8; i++)
			crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
	}
	return ~crc;
}

static bool nextBytesAre(File &f, const void *want, size_t len)
{
	const uint8_t *p = (const uint8_t *)want;
	uint8_t buf[32];
	while (len) {
		size_t n = len < sizeof buf ? len : sizeof buf;
		if (f.read(buf, (uint16_t)n) != (int)n || memcmp(buf, p, n))
			return false;
		p += n;
		len -= n;
	}
	return true;
}

static bool fileHolds(const char *path, const void *head, size_t headLen,
		      const void *body, size_t bodyLen)
{
	File f(InternalFS);
	if (!f.open(path, FILE_O_READ))
		return false;
	uint8_t extra;
	bool same = nextBytesAre(f, head, headLen) &&
		    nextBytesAre(f, body, bodyLen) && f.read(&extra, 1) == 0;
	f.close();
	return same;
}

static bool writeTmp(const void *head, size_t headLen, const void *body,
		     size_t bodyLen)
{
	// FILE_O_WRITE appends, so a leftover from an interrupted save must go
	InternalFS.remove(TMP_FILE);
	File f(InternalFS);
	if (!f.open(TMP_FILE, FILE_O_WRITE))
		return false;
	bool ok = f.write((const uint8_t *)head, headLen) == headLen;
	if (ok && bodyLen)
		ok = f.write((const uint8_t *)body, bodyLen) == bodyLen;
	f.close();

	// close() commits the data but discards any error, so only reading it
	// back shows whether the save worked.
	return ok && fileHolds(TMP_FILE, head, headLen, body, bodyLen);
}

// The SDK's lfs_rename() corrupts the directory if the new name does not exist
// and adding it spills into another directory block: it then deletes the old
// name's offset from the wrong block. Replacing an existing name is safe.
static bool ensureExists(const char *path)
{
	File f(InternalFS);
	if (!f.open(path, FILE_O_WRITE))
		return false;
	f.close();
	return true;
}

static bool saveFile(const char *path, const void *head, size_t headLen,
		     const void *body = nullptr, size_t bodyLen = 0)
{
	// Every write erases a flash page that other files may share, so a
	// needless one is a needless risk to them.
	if (fileHolds(path, head, headLen, body, bodyLen))
		return true;
	if (writeTmp(head, headLen, body, bodyLen) && ensureExists(path) &&
	    InternalFS.rename(TMP_FILE, path))
		return true;
	InternalFS.remove(TMP_FILE);
	return false;
}

struct BackupHeader {
	uint32_t len;
	uint32_t crc; // of the data that follows
};
#define BACKUP_MAX (4096u - sizeof(BackupHeader))

static void writeBackup(StoreBackup addr, const void *data, size_t len)
{
	BackupHeader h = { (uint32_t)len, storeCrc32(data, len) };
	flash_nrf5x_write(addr, &h, sizeof h);
	flash_nrf5x_write(addr + sizeof h, data, len);
	// The SDK skips the erase and program if the page already matches
	flash_nrf5x_flush();
}

// Returns the length stored, which can exceed the `max` bytes copied out; 0 if
// the backup is blank or damaged.
static size_t readBackup(StoreBackup addr, void *data, size_t max)
{
	BackupHeader h;
	flash_nrf5x_read(&h, addr, sizeof h);
	if (h.len == 0 || h.len > BACKUP_MAX)
		return 0;
	uint32_t crc = 0;
	for (uint32_t off = 0; off < h.len;) {
		uint8_t buf[32];
		uint32_t n = h.len - off;
		if (n > sizeof buf)
			n = sizeof buf;
		flash_nrf5x_read(buf, addr + sizeof h + off, n);
		crc = storeCrc32(buf, n, crc);
		off += n;
	}
	if (crc != h.crc)
		return 0;
	flash_nrf5x_read(data, addr + sizeof h, h.len < max ? h.len : max);
	return h.len;
}

bool storeSave(const char *path, StoreBackup backup, const void *data,
	       size_t len)
{
	// `path` first: loading prefers it, so it must never be the older copy
	if (!saveFile(path, data, len))
		return false;
	writeBackup(backup, data, len);
	return true;
}

size_t storeLoad(const char *path, StoreBackup backup, void *data, size_t max,
		 bool (*valid)(const uint8_t *data, size_t len))
{
	memset(data, 0xFF, max);
	File f(InternalFS);
	if (f.open(path, FILE_O_READ)) {
		int got = f.read(data, (uint16_t)max);
		f.close();
		if (got > 0 && valid((const uint8_t *)data, got)) {
			writeBackup(backup, data, got);
			return got;
		}
	}
	memset(data, 0xFF, max);
	size_t len = readBackup(backup, data, max);
	if (len > max)
		len = max;
	if (!len || !valid((const uint8_t *)data, len))
		return 0;
	saveFile(path, data, len);
	return len;
}

bool storeSaveChecked(const char *path, StoreBackup backup, const void *data,
		      size_t len)
{
	uint32_t crc = storeCrc32(data, len);
	if (!saveFile(path, data, len, &crc, sizeof crc))
		return false;
	writeBackup(backup, data, len);
	return true;
}

static bool loadCheckedFile(const char *path, void *data, size_t len)
{
	File f(InternalFS);
	if (!f.open(path, FILE_O_READ))
		return false;
	uint32_t crc;
	bool ok = false;
	if (f.read(data, (uint16_t)len) == (int)len) {
		int got = f.read(&crc, sizeof crc);
		ok = got == 0 ||
		     (got == (int)sizeof crc && crc == storeCrc32(data, len));
	}
	f.close();
	return ok;
}

bool storeLoadChecked(const char *path, StoreBackup backup, void *data,
		      size_t len)
{
	if (!loadCheckedFile(path, data, len) &&
	    readBackup(backup, data, len) != len)
		return false;
	// Bring a missing, damaged or unchecked copy into line
	storeSaveChecked(path, backup, data, len);
	return true;
}

void storeEraseBackups()
{
	for (uint32_t page = STORE_BACKUP_BASE; page < STORE_BACKUP_END;
	     page += 0x1000)
		flash_nrf5x_erase(page);
}

// InternalFS on the nRF52840, as fixed by the SDK
#define FS_BASE 0xED000UL
#define FS_END 0xF4000UL

// Replaces newlib's, which loops forever. LittleFS asserts when power was lost
// partway through writing a page and that damaged a file in it. setup() reads
// those files before the watchdog runs, so the board would hang on every boot.
// Erase the filesystem instead; the next boot restores it from the backups.
extern "C" __attribute__((noreturn)) void
__assert_func(const char *file, int, const char *, const char *)
{
	size_t len = file ? strlen(file) : 0;
	if (len >= 5 && !strcmp(&file[len - 5], "lfs.c")) {
		for (uint32_t page = FS_BASE; page < FS_END; page += 0x1000)
			flash_nrf5x_erase(page);
		NVIC_SystemReset();
	}
	for (;;) {
	}
}
