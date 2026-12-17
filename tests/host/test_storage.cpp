#include "host.h"
#include <algorithm>
#include <cstring>
#include <flash_store.h>
#include "lizard_map.h"
#include "mode_switch_pro.h"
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
	// A format change leaves the backup just as stale
	host::backups.assign(host::backups.size(), 0xFF);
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
	const Bytes backup = host::backups;
	unsigned start = InternalFS.steps;
	save();
	const int total = (int)(InternalFS.steps - start);
	CHECK(total > 0);
	for (int failure = 0; failure <= worst; failure++)
		for (int i = 0; i <= total; i++) {
			InternalFS.files = files;
			host::backups = backup;
			InternalFS.failure =
				(decltype(InternalFS.failure))failure;
			InternalFS.stepsBeforeFailure = i;
			save();
			InternalFS.stepsBeforeFailure = -1;
			// Only a step inside InternalFS can damage it
			if (failure == InternalFS.POWER_CUT_MID_ERASE &&
			    i < total && host::backups == backup)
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

TEST(interrupted_switch_pro_save_keeps_old_or_new)
{
	g_swGyroLegacy = 1;
	swProSaveCfg();
	interruptEveryStep(
		InternalFS.POWER_CUT_MID_ERASE,
		[] {
			g_swGyroLegacy = 0;
			swProSaveCfg();
		},
		[](bool finished) {
			const auto files = InternalFS.files;
			g_swGyroLegacy = 2;
			swProLoadCfg();
			CHECK(g_swGyroLegacy == 0 ||
			      (!finished && g_swGyroLegacy == 1));
			InternalFS.files = files;
		});
}

// What the Switch writes when calibrating: one byte at 0x8026
static void calibrate(uint8_t slot, uint8_t value)
{
	uint8_t cmd[17] = { 0x01 };
	cmd[10] = 0x11;
	cmd[11] = 0x26;
	cmd[12] = 0x80;
	cmd[15] = 1;
	cmd[16] = value;
	host::hidAt(slot).hostSet(0, HID_REPORT_TYPE_OUTPUT, cmd, sizeof cmd);
	// Longer than the delay that groups these writes
	host::run(300);
}

TEST(interrupted_calibration_save_spares_its_shared_backup_page)
{
	host::link(0);
	host::link(1);
	host::boot(g_switchPro, MODE_SW_PRO);
	g_swGyroLegacy = 1;
	swProSaveCfg();
	calibrate(0, 0x11);
	calibrate(1, 0x33);
	interruptEveryStep(
		InternalFS.POWER_CUT_MID_ERASE,
		[] {
			swProLoadCfg();
			calibrate(0, 0x22);
		},
		[](bool finished) {
			g_swGyroLegacy = 0;
			swProLoadCfg();
			CHECK_EQ(g_swGyroLegacy, 1);
			const auto &files = InternalFS.files;
			uint8_t cal = files.at("/swimucal0.bin")[0x26];
			CHECK(cal == 0x22 || (!finished && cal == 0x11));
			CHECK_EQ(files.at("/swimucal1.bin")[0x26], 0x33);
			// The whole page was written back, so it can restore
			// everything on its own
			const auto before = files;
			InternalFS.files.clear();
			swProLoadCfg();
			for (const char *name :
			     { "/swprocfg.bin", "/swimucal0.bin",
			       "/swimucal1.bin" })
				CHECK(files.at(name) == before.at(name));
		});
}

TEST(damaged_calibration_is_restored)
{
	host::link(0);
	host::boot(g_switchPro, MODE_SW_PRO);
	calibrate(0, 0x11);
	const Bytes good = InternalFS.files.at("/swimucal0.bin");
	CHECK_EQ(good.size(), 260);
	InternalFS.files.at("/swimucal0.bin")[0x26] = 0xFF;
	swProLoadCfg();
	CHECK(InternalFS.files.at("/swimucal0.bin") == good);
	// One from before the checksum
	InternalFS.files.at("/swimucal0.bin").resize(256);
	host::backups.assign(host::backups.size(), 0xFF);
	swProLoadCfg();
	CHECK(InternalFS.files.at("/swimucal0.bin") == good);
}

TEST(store_crc_is_standard_crc32)
{
	CHECK_EQ(storeCrc32("123456789", 9), 0xCBF43926u);
	CHECK_EQ(storeCrc32("56789", 5, storeCrc32("1234", 4)), 0xCBF43926u);
}

TEST(partly_written_config_is_restored)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	g_type[ET_DS5].back[0] = 17;
	saveCfg();
	const Bytes good = InternalFS.files.at("/cfg.bin");
	// Flash is programmed in words, so power loss leaves the rest erased
	for (size_t kept = 0; kept < good.size(); kept += 4) {
		Bytes &file = InternalFS.files.at("/cfg.bin");
		std::fill(file.begin() + kept, file.end(), 0xFF);
		g_usbMode = MODE_STEAM;
		g_type[ET_DS5].back[0] = 0;
		loadCfg();
		CHECK_EQ(g_usbMode, MODE_PS5);
		CHECK_EQ(g_type[ET_DS5].back[0], 17);
		CHECK(InternalFS.files.at("/cfg.bin") == good);
	}
}

TEST(config_checksum_does_not_look_like_settings)
{
	saveCfg();
	Bytes &file = InternalFS.files.at("/cfg.bin");
	CHECK_EQ(file.size(), 128);
	// 79 bytes of settings as of this format; any added later start here and
	// must read as unset
	const Bytes good = file;
	for (size_t i = 79; i < 124; i++)
		CHECK_EQ(file[i], 0xFF);

	// As written by firmware from before the checksum
	file.resize(79);
	host::backups.assign(host::backups.size(), 0xFF);
	loadCfg();
	CHECK(InternalFS.files.at("/cfg.bin") == good);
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
	const Bytes backup = host::backups;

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
	host::backups.assign(host::backups.size(), 0xFF);
	loadBonds();
	CHECK(host::backups == backup);
}

TEST(no_bonds_load_from_blank_or_damaged_flash)
{
	loadBonds();
	CHECK_EQ(bondedSlotCount(), 0);
	InternalFS.files["/bonds.bin"] = Bytes(60, 1);
	host::backups.assign(host::backups.size(), 1);
	loadBonds();
	CHECK_EQ(bondedSlotCount(), 0);
}

TEST(settings_survive_a_reformatted_filesystem)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	saveCfg();
	defaultLizardMap();
	g_lizardMap.count = 7;
	saveLizardMap();
	g_swGyroLegacy = 1;
	swProSaveCfg();
	const auto files = InternalFS.files;

	InternalFS.format();
	g_persistMode = false;
	g_usbMode = MODE_STEAM;
	g_swGyroLegacy = 0;
	loadCfg();
	// As setup() does outside desktop mode
	CHECK(syncLizardBackup());
	swProLoadCfg();
	CHECK_EQ(g_usbMode, MODE_PS5);
	CHECK_EQ(g_swGyroLegacy, 1);
	CHECK(InternalFS.files == files);
}

TEST(settings_from_before_backups_gain_one_unchanged)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	saveCfg();
	defaultLizardMap();
	saveLizardMap();
	swProSaveCfg();
	const auto files = InternalFS.files;
	const Bytes backups = host::backups;
	host::backups.assign(host::backups.size(), 0xFF);

	loadCfg();
	syncLizardBackup();
	swProLoadCfg();
	CHECK(InternalFS.files == files);
	CHECK(host::backups == backups);
}

TEST(short_config_backup_leaves_the_tail_at_its_defaults)
{
	g_persistMode = true;
	g_usbMode = MODE_SINPUT;
	g_chordDpad[0] = MODE_DINPUT;
	saveCfg();
	const Bytes full = InternalFS.files.at("/cfg.bin");
	const size_t shortLen = 15 + ET_COUNT * sizeof(TypeCfg);
	storeSave("/cfg.bin", STORE_CFG, full.data(), shortLen);
	// Unusable, but its tail must not show through the shorter backup
	InternalFS.files["/cfg.bin"] = full;
	InternalFS.files["/cfg.bin"][0] ^= 0xFF;
	g_usbMode = MODE_STEAM;
	g_chordDpad[0] = MODE_PS3;

	loadCfg();
	CHECK_EQ(g_usbMode, MODE_SINPUT);
	CHECK_EQ(g_chordDpad[0], MODE_PS3);
}

extern "C" void __assert_func(const char *file, int line, const char *func,
			      const char *expr);

TEST(littlefs_assertion_recovers_from_the_backups)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	saveCfg();
	g_slot[0].used = true;
	saveBonds();
	const auto files = InternalFS.files;

	bool reset = false;
	host::expectReset = true;
	try {
		__assert_func("/sdk/littlefs/lfs.c", 18, "lfs_cache_read", "");
	} catch (const host::Reset &) {
		reset = true;
	}
	CHECK(reset);
	CHECK(InternalFS.files.empty());

	g_usbMode = MODE_STEAM;
	memset(g_slot, 0, sizeof g_slot);
	loadCfg();
	loadBonds();
	CHECK_EQ(g_usbMode, MODE_PS5);
	CHECK_EQ(bondedSlotCount(), 1);
	CHECK(InternalFS.files == files);
}

TEST(damaged_lizard_map_is_restored_not_backed_up)
{
	defaultLizardMap();
	g_lizardMap.count = 7;
	saveLizardMap();
	const Bytes good = InternalFS.files.at("/lizard_map.bin");
	// One 128-byte block lost, with the header intact
	Bytes &file = InternalFS.files.at("/lizard_map.bin");
	std::fill(file.begin() + 40, file.begin() + 168, 0xFF);

	CHECK(syncLizardBackup());
	CHECK(InternalFS.files.at("/lizard_map.bin") == good);
	loadLizardMap();
	CHECK_EQ(g_lizardMap.count, 7);
}

TEST(lizard_map_from_before_the_checksum_gains_one)
{
	defaultLizardMap();
	saveLizardMap();
	const Bytes good = InternalFS.files.at("/lizard_map.bin");
	InternalFS.files["/lizard_map.bin"].resize(good.size() - 4);
	host::backups.assign(host::backups.size(), 0xFF);
	CHECK(syncLizardBackup());
	CHECK(InternalFS.files.at("/lizard_map.bin") == good);
}

TEST(factory_reset_forgets_settings_and_backups)
{
	g_persistMode = true;
	g_usbMode = MODE_PS5;
	saveCfg();
	defaultLizardMap();
	saveLizardMap();
	factoryErase();
	g_persistMode = false;
	g_usbMode = MODE_STEAM;
	loadCfg();
	CHECK(!g_persistMode);
	CHECK(!syncLizardBackup());
	CHECK(host::backups == Bytes(host::backups.size(), 0xFF));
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
