// Only in the SeriousPuck XS build (make xs-nrf).
#if SERIOUSPUCK
#include "xs_config.h"

#include <Adafruit_LittleFS.h>
#include <Arduino.h>
#include <InternalFileSystem.h>

using namespace Adafruit_LittleFS_Namespace;
namespace sp = seriouspuck;

// The first profile keeps the name from before there were profiles.
static const char *const kFiles[sp::kXsProfiles] = { "/xs.bin", "/xs2.bin",
						     "/xs3.bin", "/xs4.bin" };
#define XS_PROFILE_FILE "/xsprof.bin"
// A slider drag sends a value per step; write the flash once it settles.
#define XS_SAVE_DELAY_MS 1000u

static sp::XsSettings s_cfg[sp::kXsProfiles] = { sp::XsSettings::defaults(),
						 sp::XsSettings::defaults(),
						 sp::XsSettings::defaults(),
						 sp::XsSettings::defaults() };
static uint8_t s_profile = 0;
static uint32_t s_generation = 1;
static uint8_t s_dirty = 0; // bit per profile
static bool s_profileDirty = false;
static unsigned long s_changedMs = 0;

static void load(uint8_t profile)
{
	sp::XsSettings &cfg = s_cfg[profile];
	File f(InternalFS);
	if (!f.open(kFiles[profile], FILE_O_READ))
		return;
	uint8_t hdr[2];
	if (f.read(hdr, sizeof hdr) == (int)sizeof hdr &&
	    hdr[0] == sp::kXsSettingsVersion) {
		// Older files are shorter: the missing fields keep their defaults.
		const int n = hdr[1] < sp::XsFieldCount ? hdr[1] :
							  sp::XsFieldCount;
		f.read(cfg.v, n);
		// Firmware without the remap fields had the gyro's vertical
		// direction the wrong way round, and this bit was the cure.
		if (n <= sp::XsRemapFirst)
			cfg.v[sp::XsGyroInvert] &= ~2u;
		cfg.sanitize();
	}
	f.close();
}

void xsConfigLoad()
{
	for (uint8_t i = 0; i < sp::kXsProfiles; i++)
		load(i);
	File f(InternalFS);
	uint8_t profile;
	if (f.open(XS_PROFILE_FILE, FILE_O_READ)) {
		if (f.read(&profile, 1) == 1 && profile < sp::kXsProfiles)
			s_profile = profile;
		f.close();
	}
	s_generation++;
}

static void save(uint8_t profile)
{
	InternalFS.remove(kFiles[profile]);
	File f(InternalFS);
	if (!f.open(kFiles[profile], FILE_O_WRITE))
		return;
	const uint8_t hdr[2] = { sp::kXsSettingsVersion, sp::XsFieldCount };
	f.write(hdr, sizeof hdr);
	f.write(s_cfg[profile].v, sizeof s_cfg[profile].v);
	f.close();
}

static void saveProfile()
{
	InternalFS.remove(XS_PROFILE_FILE);
	File f(InternalFS);
	if (!f.open(XS_PROFILE_FILE, FILE_O_WRITE))
		return;
	f.write(&s_profile, 1);
	f.close();
}

const sp::XsSettings &xsConfig()
{
	return s_cfg[s_profile];
}

uint8_t xsConfigProfile()
{
	return s_profile;
}

uint32_t xsConfigGeneration()
{
	return s_generation;
}

bool xsConfigSet(uint8_t field, uint8_t value)
{
	switch (field) {
	case XS_CONFIG_RESET:
		s_cfg[s_profile] = sp::XsSettings::defaults();
		s_dirty |= 1u << s_profile;
		break;
	case XS_CONFIG_PROFILE:
		if (value >= sp::kXsProfiles)
			return false;
		s_profile = value;
		s_profileDirty = true;
		break;
	case XS_CONFIG_COPY:
		if (value >= sp::kXsProfiles)
			return false;
		s_cfg[value] = s_cfg[s_profile];
		s_dirty |= 1u << value;
		break;
	default:
		if (!s_cfg[s_profile].set(field, value))
			return false;
		s_dirty |= 1u << s_profile;
	}
	s_generation++;
	s_changedMs = millis();
	return true;
}

void xsConfigTask()
{
	if ((!s_dirty && !s_profileDirty) ||
	    millis() - s_changedMs < XS_SAVE_DELAY_MS)
		return;
	for (uint8_t i = 0; i < sp::kXsProfiles; i++)
		if (s_dirty & (1u << i))
			save(i);
	if (s_profileDirty)
		saveProfile();
	s_dirty = 0;
	s_profileDirty = false;
}

#endif // SERIOUSPUCK
