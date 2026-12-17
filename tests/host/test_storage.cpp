#include "host.h"
#include <cstring>
#include "lizard_map.h"
#include "../../ReversePuckFirmware/ctrl_bonds.h"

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
	CHECK_EQ(InternalFS.files.at("/bonds.bin").size(), NSLOT * 25 + 4);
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

// Interrupt `save` at every step in turn, in every way up to and including
// `worst`. `check` runs after each with the flash working again; it is told
// whether the save finished.
template <typename Save, typename Check>
static void interruptEveryStep(int worst, Save save, Check check)
{
	const auto files = InternalFS.files;
	const Bytes backup = host::backupPage;
	unsigned start = InternalFS.steps;
	save();
	const int total = (int)(InternalFS.steps - start);
	CHECK(total > 0);
	for (int failure = 0; failure <= worst; failure++)
		for (int i = 0; i <= total; i++) {
			InternalFS.files = files;
			host::backupPage = backup;
			InternalFS.failure =
				(decltype(InternalFS.failure))failure;
			InternalFS.stepsBeforeFailure = i;
			save();
			InternalFS.stepsBeforeFailure = -1;
			// Only a step inside InternalFS can damage it
			if (failure == InternalFS.POWER_CUT_MID_ERASE &&
			    i < total && host::backupPage == backup)
				InternalFS.files.clear();
			check(i == total);
			// The next save must not trip over what was left behind
			save();
			check(true);
			CHECK(!InternalFS.files.count("/save.tmp"));
		}
}

TEST(interrupted_config_save_keeps_old_or_new)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	saveCfg();
	interruptEveryStep(
		InternalFS.POWER_CUT,
		[] {
			g_persistMode = true;
			g_usbMode = MODE_SINPUT;
			saveCfg();
		},
		[](bool finished) {
			const auto files = InternalFS.files;
			g_persistMode = false;
			g_usbMode = MODE_STEAM;
			loadCfg();
			CHECK(g_persistMode);
			CHECK(g_usbMode == MODE_SINPUT ||
			      (!finished && g_usbMode == MODE_PS5));
			InternalFS.files = files;
		});
}

TEST(interrupted_lizard_save_keeps_old_or_new)
{
	defaultLizardMap();
	// Not the default count, which a lost file would also load as
	g_lizardMap.count = 7;
	saveLizardMap();
	interruptEveryStep(
		InternalFS.POWER_CUT,
		[] {
			defaultLizardMap();
			g_lizardMap.count = 5;
			saveLizardMap();
		},
		[](bool finished) {
			const auto files = InternalFS.files;
			g_lizardMap.count = 0;
			loadLizardMap();
			CHECK(g_lizardMap.count == 5 ||
			      (!finished && g_lizardMap.count == 7));
			InternalFS.files = files;
		});
}

TEST(interrupted_switch_pro_save_keeps_the_old_file)
{
	g_swGyroLegacy = 1;
	swProSaveCfg();
	interruptEveryStep(
		InternalFS.POWER_CUT,
		[] {
			g_swGyroLegacy = 0;
			swProSaveCfg();
		},
		[](bool finished) {
			const Bytes &file =
				InternalFS.files.at("/swprocfg.bin");
			CHECK(file == Bytes({ 2, 0 }) ||
			      (!finished && file == Bytes({ 2, 1 })));
		});
}

TEST(interrupted_bond_save_keeps_old_or_new)
{
	g_slot[0].used = true;
	memset(g_slot[0].rec, 0x11, 24);
	saveBonds();
	interruptEveryStep(
		InternalFS.POWER_CUT_MID_ERASE,
		[] {
			g_slot[0].used = true;
			memset(g_slot[0].rec, 0x22, 24);
			saveBonds();
		},
		[](bool finished) {
			const auto files = InternalFS.files;
			memset(g_slot, 0, sizeof g_slot);
			loadBonds();
			CHECK(g_slot[0].used);
			CHECK(g_slot[0].rec[23] == 0x22 ||
			      (!finished && g_slot[0].rec[23] == 0x11));
			CHECK_EQ(g_slot[0].rec[0], g_slot[0].rec[23]);
			InternalFS.files = files;
		});
}

TEST(interrupted_dongle_bond_save_keeps_old_or_new)
{
	g_bond[7].used = true;
	memset(g_bond[7].rec, 0x11, 24);
	saveCtrlBonds();
	interruptEveryStep(
		InternalFS.POWER_CUT_MID_ERASE,
		[] {
			g_bond[7].used = true;
			memset(g_bond[7].rec, 0x22, 24);
			saveCtrlBonds();
		},
		[](bool finished) {
			const auto files = InternalFS.files;
			memset(g_bond, 0, sizeof g_bond);
			loadCtrlBonds();
			CHECK(g_bond[7].used);
			CHECK(g_bond[7].rec[23] == 0x22 ||
			      (!finished && g_bond[7].rec[23] == 0x11));
			InternalFS.files = files;
		});
}

TEST(damaged_bond_copy_is_restored_from_the_other)
{
	g_slot[1].used = true;
	memset(g_slot[1].rec, 0x33, 24);
	saveBonds();
	const Bytes good = InternalFS.files.at("/bonds.bin");
	const Bytes backup = host::backupPage;

	Bytes flipped = good;
	flipped[30] ^= 1;
	const Bytes torn(good.begin(), good.begin() + 60);
	for (const Bytes &damage :
	     { flipped, torn, Bytes(), Bytes(good.size(), 0xFF) }) {
		InternalFS.files["/bonds.bin"] = damage;
		memset(g_slot, 0, sizeof g_slot);
		loadBonds();
		CHECK(g_slot[1].used);
		CHECK_EQ(g_slot[1].rec[23], 0x33);
		CHECK(InternalFS.files.at("/bonds.bin") == good);
	}
	host::backupPage.assign(4096, 0xFF);
	loadBonds();
	CHECK(host::backupPage == backup);
}

TEST(no_bonds_load_from_blank_or_damaged_flash)
{
	loadBonds();
	CHECK_EQ(bondedSlotCount(), 0);
	InternalFS.files["/bonds.bin"] = Bytes(60, 1);
	host::backupPage.assign(4096, 1);
	loadBonds();
	CHECK_EQ(bondedSlotCount(), 0);
}

TEST(factory_reset_forgets_both_bond_copies)
{
	g_slot[0].used = true;
	saveBonds();
	factoryErase();
	memset(g_slot, 0, sizeof g_slot);
	loadBonds();
	CHECK_EQ(bondedSlotCount(), 0);
}

TEST(bonds_from_before_the_checksum_load_and_gain_a_backup)
{
	// A stale backup, as left by downgrading the firmware and re-pairing
	g_slot[0].used = true;
	memset(g_slot[0].rec, 0x44, 24);
	saveBonds();
	Bytes old(NSLOT * 25, 0);
	old[50] = 1;
	memset(&old[51], 0x55, 24);
	InternalFS.files["/bonds.bin"] = old;

	for (int boot = 0; boot < 2; boot++) {
		memset(g_slot, 0, sizeof g_slot);
		loadBonds();
		CHECK_EQ(bondedSlotCount(), 1);
		CHECK(g_slot[2].used);
		CHECK_EQ(g_slot[2].rec[23], 0x55);
		// Second time round, only the backup is left
		InternalFS.files.clear();
	}
}

TEST(saving_unchanged_data_does_not_touch_flash)
{
	saveCfg();
	saveBonds();
	unsigned steps = InternalFS.steps;
	saveCfg();
	saveBonds();
	loadBonds();
	CHECK_EQ(InternalFS.steps, steps);
}
