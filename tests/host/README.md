# Native firmware tests

From the repository root:

```sh
make test                              # everything, including tests/xinput
python3 tools/test-host.py             # just these
python3 tools/test-host.py dualsense   # tests whose name contains "dualsense"
python3 tools/test-host.py --asan      # with AddressSanitizer
```

Requires Python 3 and a C++17 compiler (`CXX`, default `c++`). No Arduino SDK
or hardware.

## How it works

`tools/test-host.py` compiles production sources from `OpenPuck/` **unmodified**
and links them with a simulated board:

- `stubs/` replaces the SDK headers (Arduino, TinyUSB, LittleFS). `tests/xinput`
  shares them.
- `host.cpp` implements the board: a clock that only moves when told to, an
  in-memory filesystem, and recorders for USB reports and RF relays.
  It also plays the WebUSB panel and raw (non-HID) endpoints, and replaces the
  modules that need the radio or RTOS (`rf_link`, `identity`, `fault_diag`).
- `fake_status.cpp` holds inert stand-ins for what the WebUSB panel only reports
  or triggers.

Every test runs in its own process, so `static` state inside the firmware starts
fresh each time.

## Writing a test

Put it in any `test_*.cpp` here; new files are picked up automatically.

```cpp
TEST(dualsense_cross_button)
{
	host::link(0);                      // controller on bond slot 0
	host::boot(g_ps5Ctl, MODE_PS5);
	g_in[0].buttons = TB_A;             // decoded controller input
	host::run(4);                       // simulated milliseconds
	CHECK_EQ(host::lastReport(0x01)[7], 0x28);
}
```

To act as the USB host, call `host::hidAt(0).hostSet(...)` or `hostGet(...)`.
To act as the WebUSB panel, set `host::panelConnected` and call
`host::panelSend({...})` and `host::panelRead()`. A write that would not fit the
transmit FIFO fails the test, because on the board it can hang the loop.
To start from existing flash contents, fill `InternalFS.files` before booting.

To make a save fail partway, set `InternalFS.stepsBeforeFailure` and
`InternalFS.failure`.

To cover another production file, add it to `SOURCES` in `tools/test-host.py`
and remove whatever `host.cpp` was faking in its place.

## Limits

- `unsigned long` is 64-bit on most computers and 32-bit on the nRF52, so
  `millis()` rollover is not reproduced.
- Everything runs on one thread. Races between the loop, the USB task and
  interrupts cannot show up.
- USB reports are recorded when `usb_tx.cpp` hands them to the USB stack.
  Endpoint timing and real host behavior are not covered.
- RF decoding in `rf_link.cpp` is not covered; tests set `g_in` directly.
