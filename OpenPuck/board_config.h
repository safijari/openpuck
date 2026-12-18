#pragma once

// One header per board; the Makefile's BOARD= selects it through the
// OPK_BOARD_* define in boards/<board>.mk. Each header must define
// OPK_HAS_ADAFRUIT_DFU and OPK_APP_BASE, and may override pin defaults.
#if defined(OPK_BOARD_MDBT50Q_CX_40)
#include "board_raytac.h"
#elif defined(OPK_BOARD_XIAO_NRF52840)
#include "board_xiao.h"
#else
#include "board_feather.h"
#endif
