#include "ctrl_bonds.h"
#include <flash_store.h>
#include <string.h>

CtrlBond g_bond[NBOND];
volatile bool g_bondDirty = false;

#define CTRLBOND_FILE "/ctrlbond.bin"

// On flash, each slot is [used][rec 24]
#define BOND_LEN 25

bool ctrlRecEmpty(const uint8_t *r)
{
	for (int i = 0; i < 24; i++)
		if (r[i])
			return false;
	return true;
}

void saveCtrlBonds()
{
	uint8_t data[NBOND * BOND_LEN];
	for (int i = 0; i < NBOND; i++) {
		data[i * BOND_LEN] = g_bond[i].used ? 1 : 0;
		memcpy(&data[i * BOND_LEN + 1], g_bond[i].rec, 24);
	}
	storeSaveBacked(CTRLBOND_FILE, data, sizeof data);
}

void loadCtrlBonds()
{
	uint8_t data[NBOND * BOND_LEN];
	if (!storeLoadBacked(CTRLBOND_FILE, data, sizeof data))
		return;
	for (int i = 0; i < NBOND; i++) {
		g_bond[i].used = data[i * BOND_LEN];
		memcpy(g_bond[i].rec, &data[i * BOND_LEN + 1], 24);
	}
	// Restore a missing or damaged copy; writes nothing if both are good
	saveCtrlBonds();
}

int ctrlBondMatch(const uint8_t *proteus_uuid, const uint8_t *ibex_uuid)
{
	for (int i = 0; i < NBOND; i++) {
		if (!g_bond[i].used)
			continue;
		if (memcmp(g_bond[i].rec + 0, proteus_uuid, 4) == 0 &&
		    memcmp(g_bond[i].rec + 4, ibex_uuid, 4) == 0)
			return i;
	}
	return -1;
}

int ctrlBondFindOrAlloc(const uint8_t *rec24)
{
	// re-writing a known puck (same 8-byte uuid key) updates its slot in place
	for (int i = 0; i < NBOND; i++)
		if (g_bond[i].used && memcmp(g_bond[i].rec, rec24, 8) == 0)
			return i;
	// otherwise take the first free slot
	for (int i = 0; i < NBOND; i++)
		if (!g_bond[i].used)
			return i;
	return -1; // bond table full
}

void ctrlBondClear(int slot)
{
	if (slot < 0 || slot >= NBOND)
		return;
	g_bond[slot].used = false;
	memset(g_bond[slot].rec, 0, 24);
	g_bondDirty = true;
}
