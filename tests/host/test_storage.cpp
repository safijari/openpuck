#include "host.h"
#include <cstring>
#include "lizard_map.h"

using host::Bytes;

TEST(config_round_trips_through_flash)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	g_type[ET_DS5].back[0] = 17;
	g_type[ET_DS5].abSwap = 1;
	g_padStickCfg[ET_DS5][1] = PS_RIGHT;
	saveCfg();
	g_persistMode = false;
	g_usbMode = MODE_STEAM;
	g_type[ET_DS5].back[0] = 0;
	g_type[ET_DS5].abSwap = 0;
	g_padStickCfg[ET_DS5][1] = PS_OFF;

	loadCfg();
	CHECK(g_persistMode);
	CHECK_EQ(g_usbMode, MODE_PS5);
	// The live mirrors must follow the booted mode's type
	CHECK_EQ(g_back[0], 17);
	CHECK_EQ(g_abSwap, 1);
	CHECK_EQ(g_padStick[1], PS_RIGHT);
}

TEST(unpersisted_mode_switch_lasts_one_boot)
{
	saveMode(MODE_XBOX);
	loadCfg();
	CHECK_EQ(g_usbMode, MODE_XBOX);
	loadCfg();
	CHECK_EQ(g_usbMode, MODE_STEAM);
}

TEST(config_from_before_the_tail_keeps_its_settings)
{
	g_persistMode = true;
	g_usbMode = MODE_SINPUT;
	g_chordDpad[0] = MODE_DINPUT;
	saveCfg();
	// The shipped 0xCF layout ended here: 15 header bytes + 4 TypeCfg
	InternalFS.files.at("/cfg.bin").resize(15 + ET_COUNT * sizeof(TypeCfg));
	g_chordDpad[0] = MODE_PS3;

	loadCfg();
	CHECK_EQ(g_usbMode, MODE_SINPUT);
	CHECK_EQ(g_chordDpad[0], MODE_PS3);
}

TEST(config_with_stale_magic_is_ignored)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	saveCfg();
	InternalFS.files.at("/cfg.bin")[0] ^= 0xFF;
	g_persistMode = false;
	g_usbMode = MODE_STEAM;
	loadCfg();
	CHECK(!g_persistMode);
	CHECK_EQ(g_usbMode, MODE_STEAM);
}

TEST(bonds_round_trip_and_resave_without_growing)
{
	g_slot[2].used = true;
	for (int i = 0; i < 24; i++)
		g_slot[2].rec[i] = (uint8_t)(i + 1);
	saveBonds();
	saveBonds();
	CHECK_EQ(InternalFS.files.at("/bonds.bin").size(), NSLOT * 25);
	memset(g_slot, 0, sizeof g_slot);

	loadBonds();
	CHECK_EQ(bondedSlotCount(), 1);
	CHECK(g_slot[2].used);
	CHECK_EQ(g_slot[2].rec[23], 24);
	CHECK(recEmpty(g_slot[0].rec));
}

TEST(lizard_map_v1_migrates_stick_bits)
{
	// One v1 binding: Enter on A or (bit 31) left stick up, no hold mask
	InternalFS.files["/lizard_map.bin"] = { 0xB1, 1, 1, 1, 0, 0x28, 0,
						0,    0, 0, 0, 1, 0,	0,
						0x80, 0, 0, 0, 0 };
	loadLizardMap();
	CHECK_EQ(g_lizardMap.count, 1);
	CHECK_EQ(g_lizardMap.bindings[0].outData[1], 0x28);
	CHECK_EQ(g_lizardMap.bindings[0].trigMask, TB_A | LZ_BTN_LSTICK_UP);
	CHECK_EQ(InternalFS.files.at("/lizard_map.bin")[1], 2);
}
