#include "bonds.h"
#include <flash_store.h>
#include <string.h>

Slot g_slot[NSLOT];
unsigned long g_connReplyMs[NSLOT] = { 0 };
volatile bool g_dirty = false;
bool g_pairing = false;

#define BOND_FILE "/bonds.bin"

// On flash, each slot is [used][rec 24]
#define BOND_LEN 25

bool recEmpty(const uint8_t *r)
{
	for (int i = 0; i < 24; i++)
		if (r[i])
			return false;
	return true;
}

void saveBonds()
{
	uint8_t data[NSLOT * BOND_LEN];
	for (int i = 0; i < NSLOT; i++) {
		data[i * BOND_LEN] = g_slot[i].used ? 1 : 0;
		memcpy(&data[i * BOND_LEN + 1], g_slot[i].rec, 24);
	}
	storeSaveBacked(BOND_FILE, data, sizeof data);
}

void loadBonds()
{
	uint8_t data[NSLOT * BOND_LEN];
	if (!storeLoadBacked(BOND_FILE, data, sizeof data))
		return;
	for (int i = 0; i < NSLOT; i++) {
		g_slot[i].used = data[i * BOND_LEN];
		memcpy(g_slot[i].rec, &data[i * BOND_LEN + 1], 24);
	}
	// Restore a missing or damaged copy; writes nothing if both are good
	saveBonds();
}

int bondedSlotCount()
{
	int n = 0;
	for (int i = 0; i < NSLOT; i++)
		if (g_slot[i].used)
			n++;
	return n;
}
