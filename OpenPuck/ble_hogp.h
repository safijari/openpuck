#pragma once

#include <stddef.h>
#include <stdint.h>

struct BlePadReport {
	uint16_t axes[4];
	uint16_t triggers[2];
	uint16_t buttons;
	uint8_t hat;
} __attribute__((packed));

struct BlePadLayout {
	uint16_t offsets[19];
	uint8_t id;
	uint8_t size;
};

constexpr BlePadReport BLE_PAD_NEUTRAL = { { 32768, 32768, 32768, 32768 },
					   { 0, 0 },
					   0,
					   0 };

bool blePadParseMap(const uint8_t *map, size_t length, BlePadLayout &layout);
bool blePadDecode(const BlePadLayout &layout, const uint8_t *data,
		  size_t length, BlePadReport &report);
