// fake_status.cpp -- what the WebUSB panel reports or controls in modules that
// need the radio, flash controller or fault registers. All of it is inert.
#include <cstring>
#include "config.h"
#include "fault_diag.h"
#include "fw_update.h"
#include "radio.h"
#include "rf_link.h"

// ---- main loop timing (OpenPuck.ino) ----

uint16_t g_loopPeriodUs, g_loopWorstUs;
uint8_t g_loopWorst;

// ---- RF link ----

uint8_t g_e7b, g_qos, g_hopIdx;
bool g_e7announce;
volatile uint16_t g_qosBad;
unsigned long g_qosCheckMs;
uint16_t g_f1ps, g_newps, g_pollsps, g_relayps, g_crcps, g_norxps;
uint16_t g_rfStallRecover, g_pollPeriodUs;
uint16_t g_slotPollsps[NSLOT], g_slotF1ps[NSLOT], g_slotNewps[NSLOT];
uint8_t g_slotCrcps[NSLOT], g_slotNoRxps[NSLOT], g_slotRelayps[NSLOT];

bool rfRecoveryRequestAmbientSurvey()
{
	return false;
}

bool rfRecoveryRequestHop(uint8_t)
{
	return false;
}

bool rfRecoveryRequestJournalBuilder()
{
	return false;
}

void rfRecoveryCancelJournalBuilder()
{
}

void rfRecoveryStatusSnapshot(RfRecoveryStatus *status)
{
	memset(status, 0, sizeof *status);
}

bool saveRfStartupLastGoodChannel(uint8_t)
{
	return false;
}

// ---- diagnostics ----

void faultDiagArmIntentionalReset()
{
}

uint8_t faultDiagReason()
{
	return RR_POWERON;
}

uint32_t faultDiagResetReas()
{
	return 0;
}

uint8_t faultDiagHangStage()
{
	return 0xFF;
}

uint8_t faultDiagCurStage()
{
	return 0;
}

uint32_t faultDiagStallMs()
{
	return 0;
}

uint32_t faultDiagHangPC()
{
	return 0;
}

uint32_t faultDiagHangLR()
{
	return 0;
}

uint16_t faultDiagUsbdStackFree()
{
	return 0;
}

uint16_t faultDiagLoopStackFree()
{
	return 0;
}

uint16_t faultDiagFlightCount()
{
	return 0;
}

uint16_t faultDiagFlightTotal()
{
	return 0;
}

void faultDiagFlightDrainReset()
{
}

bool faultDiagFlightPull(uint32_t *, uint8_t *, uint8_t *, uint16_t *)
{
	return false;
}

bool faultDiagFlightVitals(FaultFlightVitals *)
{
	return false;
}

uint8_t clockLfSrc()
{
	return 0;
}

uint8_t clockHfSrc()
{
	return 0;
}

uint16_t clockUsPerMs()
{
	return 1000;
}

// ---- firmware update ----

uint8_t fwupBegin(uint32_t, uint32_t)
{
	return FWUP_ERR_STATE;
}

uint8_t fwupChunk(uint32_t, const uint8_t *, uint8_t)
{
	return FWUP_ERR_STATE;
}

uint8_t fwupEnd()
{
	return FWUP_ERR_STATE;
}

void fwupAbort()
{
}

uint32_t fwupNextOff()
{
	return 0;
}

void fwupArmFullWipe()
{
}
