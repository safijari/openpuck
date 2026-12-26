// Only in the SeriousPuck XS build (make xs-nrf).
#if SERIOUSPUCK
#include "xs_config.h"

#include <Adafruit_LittleFS.h>
#include <Arduino.h>
#include <InternalFileSystem.h>

using namespace Adafruit_LittleFS_Namespace;
namespace sp = seriouspuck;

#define XS_FILE "/xs.bin"
// A slider drag sends a value per step; write the flash once it settles.
#define XS_SAVE_DELAY_MS 1000u

static sp::XsSettings s_cfg = sp::XsSettings::defaults();
static uint32_t s_generation = 1;
static bool s_dirty = false;
static unsigned long s_changedMs = 0;

void xsConfigLoad()
{
	File f(InternalFS);
	if (!f.open(XS_FILE, FILE_O_READ))
		return;
	uint8_t hdr[2];
	if (f.read(hdr, sizeof hdr) == (int)sizeof hdr &&
	    hdr[0] == sp::kXsSettingsVersion) {
		// Older files are shorter: the missing fields keep their defaults.
		const int n = hdr[1] < sp::XsFieldCount ? hdr[1] :
							  sp::XsFieldCount;
		f.read(s_cfg.v, n);
		s_cfg.sanitize();
	}
	f.close();
	s_generation++;
}

static void save()
{
	InternalFS.remove(XS_FILE);
	File f(InternalFS);
	if (!f.open(XS_FILE, FILE_O_WRITE))
		return;
	const uint8_t hdr[2] = { sp::kXsSettingsVersion, sp::XsFieldCount };
	f.write(hdr, sizeof hdr);
	f.write(s_cfg.v, sizeof s_cfg.v);
	f.close();
}

const sp::XsSettings &xsConfig()
{
	return s_cfg;
}

uint32_t xsConfigGeneration()
{
	return s_generation;
}

bool xsConfigSet(uint8_t field, uint8_t value)
{
	if (field == XS_CONFIG_RESET)
		s_cfg = sp::XsSettings::defaults();
	else if (!s_cfg.set(field, value))
		return false;
	s_generation++;
	s_dirty = true;
	s_changedMs = millis();
	return true;
}

void xsConfigTask()
{
	if (s_dirty && millis() - s_changedMs >= XS_SAVE_DELAY_MS) {
		s_dirty = false;
		save();
	}
}

#endif // SERIOUSPUCK
