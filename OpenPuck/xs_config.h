// xs_config.h -- persisted settings of the SeriousPuck XS mode (/xs.bin), edited from the WebUSB
// panel in Steam mode and applied by mode_xbone. See SeriousPuck/README.md.
#pragma once
#include <stdint.h>

#include "src/seriouspuck/xs_settings.hpp"

void xsConfigLoad();
const seriouspuck::XsSettings &xsConfig();
// Changes on every edit, so the mode can re-apply the settings.
uint32_t xsConfigGeneration();
// Field that restores every setting to its default instead.
#define XS_CONFIG_RESET 0xFF
bool xsConfigSet(uint8_t field, uint8_t value);
// From loop(): writes the file once the panel has stopped changing values.
void xsConfigTask();
