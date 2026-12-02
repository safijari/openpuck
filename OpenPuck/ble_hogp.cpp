#include "ble_hogp.h"

namespace
{
struct Field {
	uint16_t page;
	uint16_t usage;
	uint8_t width;
};

// Xbox 1914 firmware 5.x uses Simulation Controls for its two triggers
// and Consumer Record for Share.
constexpr Field fields[] = {
	{ 1, 0x30, 16 }, { 1, 0x31, 16 }, { 1, 0x32, 16 },  { 1, 0x35, 16 },
	{ 2, 0xC5, 10 }, { 2, 0xC4, 10 }, { 1, 0x39, 4 },   { 9, 1, 1 },
	{ 9, 2, 1 },	 { 9, 4, 1 },	  { 9, 5, 1 },	    { 9, 7, 1 },
	{ 9, 8, 1 },	 { 9, 11, 1 },	  { 9, 12, 1 },	    { 9, 13, 1 },
	{ 9, 14, 1 },	 { 9, 15, 1 },	  { 0xC, 0xB2, 1 },
};

constexpr size_t fieldCount = sizeof(fields) / sizeof(fields[0]);
static_assert(fieldCount == sizeof(BlePadLayout::offsets) / sizeof(uint16_t),
	      "HOGP layout must hold every mapped field");

uint32_t readBits(const uint8_t *data, uint16_t offset, uint8_t width)
{
	uint32_t value = 0;
	for (uint8_t i = 0; i < width; i++) {
		const uint16_t bit = offset + i;
		value |= uint32_t((data[bit / 8] >> (bit % 8)) & 1) << i;
	}
	return value;
}
}

bool blePadParseMap(const uint8_t *map, size_t length, BlePadLayout &layout)
{
	if (!length || length > 512)
		return false;

	BlePadLayout candidate = {};
	uint16_t inputBits[16] = {};
	uint32_t found = 0;
	uint32_t page = 0, width = 0, count = 0, id = 0;
	uint32_t usages[32] = {};
	uint8_t usageCount = 0;
	uint32_t minimum = 0, maximum = 0;
	bool range = false;
	for (size_t pos = 0; pos < length;) {
		const uint8_t item = map[pos++];
		const unsigned size = (item & 3) == 3 ? 4 : (item & 3);
		if (item == 0xFE || size > length - pos)
			return false;
		uint32_t value = 0;
		for (unsigned i = 0; i < size; i++)
			value |= uint32_t(map[pos++]) << (8 * i);
		switch (item & 0xFC) {
		case 0x04:
			page = value;
			break;
		case 0x74:
			width = value;
			break;
		case 0x84:
			if (!value ||
			    value >= sizeof(inputBits) / sizeof(inputBits[0]))
				return false;
			id = value;
			break;
		case 0x94:
			count = value;
			break;
		case 0xA4:
		case 0xB4:
		case 0xA8:
			return false;
		case 0x08:
			if (usageCount == sizeof(usages) / sizeof(usages[0]))
				return false;
			usages[usageCount++] = value;
			break;
		case 0x18:
			minimum = value;
			range = true;
			break;
		case 0x28:
			maximum = value;
			break;
		case 0x80:
			if (!id || !width || width > 32 || !count ||
			    count > 64 || inputBits[id] + width * count > 512)
				return false;
			if ((value & 7) == 2) {
				for (uint32_t i = 0; i < count; i++) {
					uint32_t usage;
					if (i < usageCount)
						usage = usages[i];
					else if (range && maximum >= minimum &&
						 i - usageCount <=
							 maximum - minimum)
						usage = minimum + i -
							usageCount;
					else
						continue;
					for (size_t f = 0; f < fieldCount;
					     f++) {
						if (fields[f].page != page ||
						    fields[f].usage != usage)
							continue;
						if ((found & (1UL << f)) ||
						    width != fields[f].width ||
						    (candidate.id &&
						     candidate.id != id))
							return false;
						candidate.id = id;
						candidate.offsets[f] =
							inputBits[id] +
							width * i;
						found |= 1UL << f;
					}
				}
			}
			inputBits[id] += width * count;
			break;
		}
		if ((item & 0x0C) == 0) {
			usageCount = 0;
			minimum = maximum = 0;
			range = false;
		}
	}
	if (found != (1UL << fieldCount) - 1)
		return false;
	candidate.size = (inputBits[candidate.id] + 7) / 8;
	layout = candidate;
	return true;
}

bool blePadDecode(const BlePadLayout &layout, const uint8_t *data,
		  size_t length, BlePadReport &report)
{
	if (!layout.id || length != layout.size)
		return false;
	for (size_t i = 0; i < fieldCount; i++)
		if (layout.offsets[i] + fields[i].width > length * 8)
			return false;

	BlePadReport next = {};
	for (size_t i = 0; i < 4; i++)
		next.axes[i] = readBits(data, layout.offsets[i], 16);
	for (size_t i = 0; i < 2; i++)
		next.triggers[i] = readBits(data, layout.offsets[4 + i], 10);
	const uint8_t hat = readBits(data, layout.offsets[6], 4);
	next.hat = hat <= 8 ? hat : 0;
	for (size_t i = 7; i < fieldCount; i++)
		next.buttons |= readBits(data, layout.offsets[i], 1) << (i - 7);
	report = next;
	return true;
}
