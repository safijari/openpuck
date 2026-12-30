# SeriousPuck USB host bridge for the XIAO RP2040 (pico-sdk, no GP2040-CE).
#
#   nRF52840 <-UART 1 Mbaud-> RP2040 <-native USB host-> Xbox controller (auth)
#
# Build: make xs-bridge (PICO_SDK_PATH, default ../pico-sdk next to this repository)
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD seeed_xiao_rp2040 CACHE STRING "")
include(pico_sdk_import.cmake)

project(seriouspuck_bridge C CXX ASM)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
pico_sdk_init()

set(SP_SRC ${CMAKE_CURRENT_LIST_DIR}/../../OpenPuck/src)

add_executable(seriouspuck_bridge
    main.cpp
    xbone_host.cpp
    ${SP_SRC}/seriouspuck/build_stamp.cpp
    ${SP_SRC}/seriouspuck/protocol.cpp
    ${SP_SRC}/seriouspuck/xgip_protocol.cpp
    ${SP_SRC}/seriouspuck/gip.cpp
    ${SP_SRC}/seriouspuck/rumble.cpp
)
target_include_directories(seriouspuck_bridge PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${SP_SRC})
target_compile_options(seriouspuck_bridge PRIVATE -Wall -Wextra -Wno-unused-parameter)
# UART pads: D6/D7 (GP0/GP1) by default, D2/D3 (GP28/GP29) with -DSP_UART_D2D3=1 (make XS_UART=d2d3).
set(SP_UART_D2D3 0 CACHE STRING "1: UART on D2/D3 instead of D6/D7")
target_compile_definitions(seriouspuck_bridge PRIVATE SP_UART_D2D3=${SP_UART_D2D3}
    # The build id is the hash of the image, which must not change with the date.
    PICO_NO_BI_PROGRAM_BUILD_DATE=1)
target_link_libraries(seriouspuck_bridge PRIVATE pico_stdlib hardware_uart hardware_irq tinyusb_host)

# UART0 carries the link to the nRF, USB is the host port: no stdio anywhere.
pico_enable_stdio_uart(seriouspuck_bridge 0)
pico_enable_stdio_usb(seriouspuck_bridge 0)
pico_add_extra_outputs(seriouspuck_bridge)
