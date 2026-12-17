#pragma once
#include <stddef.h>
#include <stdint.h>

// CRC-32 without the usual inversion before and after
extern "C" void lfs_crc(uint32_t *crc, const void *buffer, size_t size);
