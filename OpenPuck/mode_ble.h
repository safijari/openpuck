#pragma once

#include "controllers.h"

enum class BlePairStatus : uint8_t {
	Idle,
	Active,
	Expired,
	Ready,
	Error,
	Reconnecting,
};

extern IController &g_bleCtl;

struct BlePairInfo {
	BlePairStatus status;
	uint8_t reportId;
	uint8_t reportSize;
	uint16_t mapHandle;
	uint16_t inputHandle;
	uint16_t referenceHandle;
	uint16_t cccdHandle;
	uint16_t mapSize;
	uint16_t offsets[19];
	BlePairStatus slotStatus[2];
	uint8_t saved;
};

void bleBegin();
BlePairInfo blePairInfo();
void bleStartPairing(uint8_t slot);
bool bleForget(uint8_t slot);
