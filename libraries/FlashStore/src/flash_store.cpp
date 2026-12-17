#include "flash_store.h"
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <flash/flash_nrf5x.h>
#include <string.h>
using namespace Adafruit_LittleFS_Namespace;

// One name for every file, so an interrupted save leaves at most one orphan.
// All saves run in setup() or loop(), never concurrently.
#define TMP_FILE "/save.tmp"

static uint32_t crc32(const uint8_t *p, size_t len)
{
	uint32_t crc = 0xFFFFFFFFu;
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

bool storeSave(const char *path, const void *head, size_t headLen,
	       const void *body, size_t bodyLen)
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

bool storeSaveBacked(const char *path, const void *data, size_t len)
{
	uint32_t crc = crc32((const uint8_t *)data, len);
	// `path` first: loading prefers it, so it must never be the older copy
	if (!storeSave(path, data, len, &crc, sizeof crc))
		return false;
	// The SDK skips the erase and program if the page already matches
	flash_nrf5x_write(STORE_BACKUP_ADDR, data, len);
	flash_nrf5x_write(STORE_BACKUP_ADDR + len, &crc, sizeof crc);
	flash_nrf5x_flush();
	return true;
}

static bool loadFile(const char *path, void *data, size_t len)
{
	File f(InternalFS);
	if (!f.open(path, FILE_O_READ))
		return false;
	uint32_t crc;
	bool ok = false;
	if (f.read(data, (uint16_t)len) == (int)len) {
		int got = f.read(&crc, sizeof crc);
		ok = got == 0 || (got == (int)sizeof crc &&
				  crc == crc32((const uint8_t *)data, len));
	}
	f.close();
	return ok;
}

bool storeLoadBacked(const char *path, void *data, size_t len)
{
	if (loadFile(path, data, len))
		return true;
	uint32_t crc;
	flash_nrf5x_read(data, STORE_BACKUP_ADDR, len);
	flash_nrf5x_read(&crc, STORE_BACKUP_ADDR + len, sizeof crc);
	return crc == crc32((const uint8_t *)data, len);
}

void storeEraseBackup()
{
	flash_nrf5x_erase(STORE_BACKUP_ADDR);
}
