# Raytac MDBT50Q-CX-40 on its factory Nordic Open DFU bootloader; package and
# flash with package-raytac / flash-raytac. Firmware settings:
# OpenPuck/board_raytac.h.
FQBN_raytac := adafruit:nrf52:mdbt50qrx
DEFINES_raytac := -DOPK_BOARD_MDBT50Q_CX_40=1
PROPS_raytac :=
OUT_raytac := raytac
UF2_raytac :=
