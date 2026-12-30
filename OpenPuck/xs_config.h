// xs_config.h -- persisted settings of the SeriousPuck XS mode (/xs*.bin), edited from the WebUSB
// panel in Steam mode and applied by mode_xbone. See SeriousPuck/README.md.
#pragma once
#include <stdint.h>

#include "src/seriouspuck/xs_settings.hpp"

void xsConfigLoad();
const seriouspuck::XsSettings &xsConfig();
// Changes on every edit, so the mode can re-apply the settings.
uint32_t xsConfigGeneration();
// Profile in use, 0..kXsProfiles - 1; xsConfig() and xsConfigSet() work on it.
uint8_t xsConfigProfile();
// Fields that are commands instead: restore the profile's defaults, switch to
// profile `value`, copy the profile in use over profile `value`.
#define XS_CONFIG_RESET 0xFF
#define XS_CONFIG_PROFILE 0xFE
#define XS_CONFIG_COPY 0xFD
bool xsConfigSet(uint8_t field, uint8_t value);
// From loop(): writes the file once the panel has stopped changing values.
void xsConfigTask();
