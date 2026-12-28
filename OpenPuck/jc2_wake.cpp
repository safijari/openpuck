// jc2_wake.cpp -- BLE console wake excursion (see jc2_wake.h for the why).
#include "jc2_wake.h"
#include "config.h"
#include "rf_link.h"
#include "src/libjoycon2/joycon2.h"
#include <string.h>

#if !defined(OPK_HOST_TEST)
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <Arduino.h>
#include <nrf.h>
#include "ble_console.h"
using namespace Adafruit_LittleFS_Namespace;
#define WAKE_LOG(...) Serial.printf(__VA_ARGS__)
#else
#include "src/libjoycon2/jc2_ll_loopback.h"
#define WAKE_LOG(...) ((void)0)
#endif

// The bond IS the puck<->console identity, not a per-mode one, so Joy-Con 2
// mode (mode_joycon2_ble.cpp) and this module share the file: registering in
// either mode arms wake in the other. The two modes never run at once (a mode
// switch reboots), so there is no second writer.
#define JC2_WAKE_BOND_FILE "/jc2_bonds.bin"

static jc2_device_t s_dev;
static bool s_dev_inited;
static bool s_excursion;
static Jc2WakeState s_state = JC2_WAKE_IDLE;
static uint32_t s_deadline_ms;
static uint32_t s_stream_ms;
static uint32_t s_teardown_ms;
static uint8_t s_slot;
static bool s_registered_cached;

#if !defined(OPK_HOST_TEST)
static bool wake_load_bond(jc2_bond_t *out, void *ctx)
{
	(void)ctx;
	if (!out)
		return false;
	File f(InternalFS);
	if (f.open(JC2_WAKE_BOND_FILE, FILE_O_READ)) {
		jc2_bond_t tmp;
		size_t rd = f.read((uint8_t *)&tmp, sizeof(tmp));
		f.close();
		if (rd == sizeof(tmp) && tmp.magic == JC2_BOND_MAGIC) {
			*out = tmp;
			return true;
		}
	}
	return false;
}

static bool wake_save_bond(const jc2_bond_t *bond, void *ctx)
{
	(void)ctx;
	if (!bond)
		return false;
	InternalFS.remove(JC2_WAKE_BOND_FILE);
	File f(InternalFS);
	if (!f.open(JC2_WAKE_BOND_FILE, FILE_O_WRITE))
		return false;
	size_t wr = f.write((const uint8_t *)bond, sizeof(*bond));
	f.close();
	return wr == sizeof(*bond);
}
#else
static jc2_bond_t s_lb_bond;
static bool s_lb_bond_valid;

static bool wake_load_bond(jc2_bond_t *out, void *ctx)
{
	(void)ctx;
	if (!out || !s_lb_bond_valid)
		return false;
	*out = s_lb_bond;
	return true;
}

static bool wake_save_bond(const jc2_bond_t *bond, void *ctx)
{
	(void)ctx;
	if (!bond)
		return false;
	s_lb_bond = *bond;
	s_lb_bond_valid = true;
	return true;
}

void jc2WakeTestSeedBond(const jc2_bond_t *bond)
{
	s_lb_bond_valid = bond != NULL;
	if (bond)
		s_lb_bond = *bond;
}

void jc2WakeTestReset(void)
{
	s_dev_inited = false;
	s_excursion = false;
	s_state = JC2_WAKE_IDLE;
	s_registered_cached = false;
	s_deadline_ms = 0;
	s_stream_ms = 0;
	s_teardown_ms = 0;
	s_slot = 0;
	s_lb_bond_valid = false;
	memset(&s_lb_bond, 0, sizeof s_lb_bond);
	jc2_lb_reset();
}
#endif

static void wake_config(jc2_config_t *cfg)
{
	jc2_config_default(cfg);
	// Right side only: that is the identity the wake advert belongs to, and
	// single-side registration pulses SL+SR instead of the pair's L+R.
	cfg->mode = JC2_MODE_RIGHT_ONLY;
	cfg->cbs.load_bond = wake_load_bond;
	cfg->cbs.save_bond = wake_save_bond;
}

// Loop-context only (never from the WebUSB blob's task): (re)load the bond and
// refresh what jc2WakeRegistered() serves to every caller.
static bool bond_registered(void)
{
	return s_dev_inited && s_dev.proto.bond.has_host != 0u &&
	       s_dev.proto.bond.has_ltk[JC2_SIDE_RIGHT] != 0u;
}

static void sync_registration_cache(void)
{
	s_registered_cached = bond_registered();
}

static void ensure_bond_cache(void)
{
	if (s_dev_inited)
		return;
	jc2_config_t cfg;
	wake_config(&cfg);
	jc2_init(&s_dev, &cfg);
	s_dev_inited = true;
	sync_registration_cache();
}

bool jc2WakeRegistered()
{
	return s_registered_cached;
}

Jc2WakeState jc2WakeState()
{
	return s_state;
}

bool jc2WakeRadioOwned()
{
	return s_excursion;
}

// A fresh device per excursion: jc2_init() reloads the bond (Joy-Con 2 mode may
// have rewritten the file before the reboot into this mode) and clears any FSM
// state the previous excursion left. jc2_start() re-registers the LL callbacks;
// the LL hardware init itself runs once and is otherwise untouched.
static void device_begin(uint32_t now_ms, bool pairing)
{
	jc2_config_t cfg;
#if !defined(OPK_HOST_TEST)
	// The Link Layer serves one host profile at a time: the config console
	// has to be off it before the Joy-Con 2 one is installed.
	bleConsoleYield();
#endif
	wake_config(&cfg);
	jc2_init(&s_dev, &cfg);
	s_dev_inited = true;
	if (jc2_ll_is_connected(JC2_SIDE_RIGHT))
		jc2_ll_disconnect(JC2_SIDE_RIGHT, 0x13u);
	jc2_start(&s_dev, now_ms);
	if (pairing) {
		// Wipes the bond + rotates the MAC epoch: the console must see
		// fresh hardware, or Change Grip/Order will not re-offer it.
		jc2_start_pairing(&s_dev, true, now_ms);
	}
	sync_registration_cache();
#if !defined(OPK_HOST_TEST)
	// Keep OpenPuck's fault-diag timers below the priority-0 BLE radio IRQs
	// (same as Joy-Con 2 mode).
	NVIC_SetPriority(WDT_IRQn, 2);
	NVIC_SetPriority(TIMER4_IRQn, 2);
#endif
}

static void teardown_begin(uint32_t now_ms)
{
	s_teardown_ms = now_ms;
	s_state = JC2_WAKE_TEARDOWN;
	// Stops the advert, drops the link and freezes the FSM; the halted
	// jc2_poll() then drains the disconnect and flushes a dirty bond.
	jc2_halt(&s_dev);
}

static uint8_t wake_slot(void)
{
	int cs = g_curSlot;
	return (cs >= 0 && cs < NSLOT) ? (uint8_t)cs : 0u;
}

// Synthetic unlock report input: the button sequence plus a believable resting
// pad. No sticks/gyro -- the puck is on a desk or in a dock, and the console
// fuses the stationary 1 g accel fine (pair-raught sends no synthetic stick
// either). Battery mirrors the bonded controller's real charge.
static jc2_input_t wake_unlock_input(uint32_t t_ms)
{
	jc2_input_t in;
	memset(&in, 0, sizeof in);
	in.buttons = jc2WakeUnlockButtons(t_ms);
	in.accel_z = (int16_t)JC2_ACCEL_1G;
	uint8_t pct = g_battery[s_slot];
	in.battery_mv = pct ? (uint16_t)(3300u + (uint16_t)pct * 9u) : 4000u;
	in.charge_state = (g_batteryState[s_slot] == 2u) ? 1u : 0u;
	return in;
}

uint32_t jc2WakeUnlockButtons(uint32_t t_ms)
{
	if (t_ms < JC2_WAKE_HOME_MS)
		return JC2_BTN_HOME;
	if (t_ms < JC2_WAKE_DELAY_MS)
		return 0u;
	uint32_t t = t_ms - JC2_WAKE_DELAY_MS;
	uint32_t cycle = JC2_WAKE_DOWN_MS + JC2_WAKE_UP_MS;
	if (t >= JC2_WAKE_PRESSES * cycle)
		return 0u;
	return ((t % cycle) < JC2_WAKE_DOWN_MS) ? JC2_BTN_B : 0u;
}

static bool mode_wake_capable(void)
{
	// Radio ownership is only wired into Switch Pro's pollRadioCoex(); an
	// excursion in any other mode would fight rf_link for NRF_RADIO.
	return g_usbMode == MODE_SW_PRO;
}

void jc2WakeRequest(uint32_t now_ms)
{
	if (s_excursion)
		return;
	if (!mode_wake_capable()) {
		WAKE_LOG("# JC2WAKE: wake is Switch Pro (mode 4) only\n");
		return;
	}
	if (!g_swWakeEn) {
		WAKE_LOG("# JC2WAKE: wake disabled (JC2WAKE_EN 1 / panel)\n");
		return;
	}
	ensure_bond_cache();
	if (!bond_registered()) {
		WAKE_LOG("# JC2WAKE: no console registered -- register first "
			 "(panel or JC2WAKE_REG)\n");
		return;
	}
	s_slot = wake_slot();
	s_stream_ms = 0;
	s_deadline_ms = now_ms + JC2_WAKE_GIVEUP_MS;
	device_begin(now_ms, false);
	// The wake byte must be on the air before the console's next scan, so
	// arm it through the library (restarts the advert with 0x81 set).
	jc2_request_wake(&s_dev, true, now_ms);
	s_excursion = true;
	s_state = JC2_WAKE_ADVERTISING;
	WAKE_LOG("# JC2WAKE: wake -- advertising to the console "
		 "(giveup %us)\n",
		 (unsigned)(JC2_WAKE_GIVEUP_MS / 1000u));
}

void jc2WakeRegisterStart(uint32_t now_ms)
{
	if (s_excursion)
		return;
	if (!mode_wake_capable()) {
		WAKE_LOG("# JC2WAKE: registration is Switch Pro (mode 4) "
			 "only\n");
		return;
	}
	s_slot = wake_slot();
	s_stream_ms = 0;
	s_deadline_ms = now_ms + JC2_WAKE_REG_GIVEUP_MS;
	device_begin(now_ms, true);
	s_excursion = true;
	s_state = JC2_WAKE_REGISTER;
	WAKE_LOG("# JC2WAKE: register -- open Controllers > Change "
		 "Grip/Order on the console (giveup %us)\n",
		 (unsigned)(JC2_WAKE_REG_GIVEUP_MS / 1000u));
}

void jc2WakePoll(uint32_t now_ms)
{
	if (!s_excursion) {
		// Warm the bond cache once, in loop context, so the panel/serial
		// status reads are plain RAM from then on.
		ensure_bond_cache();
		return;
	}
	jc2_status_t st;
	switch (s_state) {
	case JC2_WAKE_ADVERTISING:
		jc2_poll(&s_dev, now_ms);
		jc2_get_status(&s_dev, &st);
		if (st.connected[JC2_SIDE_RIGHT] &&
		    st.streaming[JC2_SIDE_RIGHT]) {
			s_state = JC2_WAKE_UNLOCK;
			s_stream_ms = now_ms;
			WAKE_LOG("# JC2WAKE: console connected -- waking\n");
		} else if ((int32_t)(now_ms - s_deadline_ms) >= 0) {
			WAKE_LOG("# JC2WAKE: no answer -- radio home\n");
			teardown_begin(now_ms);
		}
		break;
	case JC2_WAKE_UNLOCK: {
		jc2_poll(&s_dev, now_ms);
		uint32_t t = now_ms - s_stream_ms;
		jc2_input_t unlock_in = wake_unlock_input(t);
		jc2_set_input(&s_dev, &unlock_in);
		jc2_get_status(&s_dev, &st);
		if (!st.connected[JC2_SIDE_RIGHT]) {
			WAKE_LOG("# JC2WAKE: console dropped the link\n");
			teardown_begin(now_ms);
		} else if (t >= JC2_WAKE_UNLOCK_DONE_MS) {
			WAKE_LOG(
				"# JC2WAKE: unlock done -- releasing console\n");
			teardown_begin(now_ms);
		}
		break;
	}
	case JC2_WAKE_REGISTER:
		jc2_poll(&s_dev, now_ms);
		jc2_get_status(&s_dev, &st);
		if (st.streaming[JC2_SIDE_RIGHT] && s_stream_ms == 0u) {
			s_stream_ms = now_ms;
			WAKE_LOG("# JC2WAKE: stream up -- grip pulse window "
				 "open\n");
		}
		// The library's fresh-sync pulse runs ~0.8 s..5.6 s after the
		// stream opens; give the console that long to land the bond, then
		// go home once it has. Live bond, not the cache: registration
		// starts by WIPING it, and the console re-fills it mid-excursion.
		if (bond_registered() && s_stream_ms != 0u &&
		    (uint32_t)(now_ms - s_stream_ms) >= 6500u) {
			WAKE_LOG("# JC2WAKE: registration complete\n");
			teardown_begin(now_ms);
		} else if ((int32_t)(now_ms - s_deadline_ms) >= 0) {
			WAKE_LOG("# JC2WAKE: registration gave up -- radio "
				 "home\n");
			teardown_begin(now_ms);
		}
		break;
	case JC2_WAKE_TEARDOWN:
		jc2_poll(&s_dev, now_ms);
		jc2_get_status(&s_dev, &st);
		if ((!st.connected[JC2_SIDE_RIGHT] && !s_dev.bond_dirty) ||
		    (uint32_t)(now_ms - s_teardown_ms) >= 3000u) {
			s_excursion = false;
			s_state = JC2_WAKE_IDLE;
			sync_registration_cache();
			WAKE_LOG("# JC2WAKE: radio home -- ESB resumed\n");
		}
		break;
	default:
		s_excursion = false;
		s_state = JC2_WAKE_IDLE;
		break;
	}
}

#if !defined(OPK_HOST_TEST)
static const char *wake_state_name(Jc2WakeState s)
{
	switch (s) {
	case JC2_WAKE_IDLE:
		return "idle";
	case JC2_WAKE_ADVERTISING:
		return "advertising";
	case JC2_WAKE_UNLOCK:
		return "unlocking";
	case JC2_WAKE_REGISTER:
		return "registering";
	case JC2_WAKE_TEARDOWN:
		return "teardown";
	}
	return "?";
}

bool jc2WakeHandleConsoleCmd(const char *line)
{
	if (!line)
		return false;
	if (!strcmp(line, "JC2WAKE_STATUS")) {
		const jc2_bond_t *b = &s_dev.proto.bond;
		Serial.printf(
			"# JC2WAKE state=%s registered=%u enabled=%u slot=%u "
			"console=%02X:%02X:%02X:%02X:%02X:%02X ltkR=%u\n",
			wake_state_name(s_state), (unsigned)s_registered_cached,
			(unsigned)g_swWakeEn, (unsigned)s_slot,
			s_dev_inited ? b->host_addr[5] : 0u,
			s_dev_inited ? b->host_addr[4] : 0u,
			s_dev_inited ? b->host_addr[3] : 0u,
			s_dev_inited ? b->host_addr[2] : 0u,
			s_dev_inited ? b->host_addr[1] : 0u,
			s_dev_inited ? b->host_addr[0] : 0u,
			(unsigned)(s_dev_inited && b->has_ltk[JC2_SIDE_RIGHT]));
		return true;
	}
	if (!strcmp(line, "JC2WAKE_REG")) {
		jc2WakeRegisterStart(millis());
		Serial.println("# JC2WAKE_REG: started (or refused -- see "
			       "above)");
		return true;
	}
	if (!strcmp(line, "JC2WAKE_NOW")) {
		jc2WakeRequest(millis());
		Serial.println("# JC2WAKE_NOW: started (or refused -- see "
			       "above)");
		return true;
	}
	if (!strncmp(line, "JC2WAKE_EN ", 11)) {
		g_swWakeEn = (line[11] == '1') ? 1 : 0;
		saveCfg();
		Serial.printf("# JC2WAKE_EN %u (saved)\n",
			      (unsigned)g_swWakeEn);
		return true;
	}
	return false;
}
#else
bool jc2WakeHandleConsoleCmd(const char *line)
{
	(void)line;
	return false;
}
#endif