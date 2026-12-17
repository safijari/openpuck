#pragma once
#include <stdint.h>

// Raw flash, backed by host::backupPage.
void flash_nrf5x_flush(void);
int flash_nrf5x_write(uint32_t dst, void const *src, uint32_t len);
int flash_nrf5x_read(void *dst, uint32_t src, uint32_t len);
bool flash_nrf5x_erase(uint32_t addr);
