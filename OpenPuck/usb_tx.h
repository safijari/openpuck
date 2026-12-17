// usb_tx.h -- queue device->host HID reports and send them from one place in loop().
//
// THE PROBLEM this fixes (see ARCHITECTURE / the usbd-queue-deadlock notes): TinyUSB's tud_task() runs in a
// dedicated high-priority "usbd" FreeRTOS task, but this firmware historically called hid.sendReport() (i.e.
// tud_hid_*_report) straight from the LOW-priority loop() task. When the nRF52 USBD's single shared EasyDMA is
// momentarily busy, that cross-task send takes TinyUSB's usbd_defer_func() path, which does a BLOCKING
// osal_queue_send on the device event queue. Under a comms burst the queue saturates, the loop task blocks
// there, stops feeding the ~8 s watchdog, and the MCU resets (the controller "disconnects").
//
// THE FIX: senders enqueue the report here (non-blocking, safe from any context), and the actual sendReport()
// happens in usbTxPump(), once per loop() pass. usb_tx.cpp explains why sends stay in loop() and how a deep
// event queue keeps the blocking-defer path from stalling it. Reports are keyed by their Adafruit_USBD_HID* (NOT the HID
// instance index, which is mode-dependent and fragile -- see the "HID instance order vs dynamic mount" note).
#pragma once
#include <stdint.h>

class Adafruit_USBD_HID;

// Queue one HID report for `hid`, to be sent by usbTxPump(). Safe from any context (loop or usbd). The
// payload is copied, so the caller's buffer can be reused immediately (tud_hid_*_report copies into the
// endpoint buffer too, so this preserves the original fire-and-forget semantics). Never blocks: if that
// destination's queue is full the oldest queued report is dropped (same policy as the haptic relay queue) --
// for a 250 Hz gamepad stream the newest state is what matters. `len` is clamped to the 64 B report ceiling.
void usbTxHid(Adafruit_USBD_HID *hid, uint8_t rid, const void *data,
	      uint16_t len);

// Kept for call-site stability; no longer does anything (the drain runs from loop() via usbTxPump). Call once.
void usbTxBegin(void);

// Drain all pending sends (HID queues + registered non-HID drains). MUST be called from loop() once per
// iteration -- sends run in loop() context, sequentially with the RF poll, so they never interrupt its
// timing-critical RX windows (which is what off-loop drain contexts did, dropping controllers).
void usbTxPump(void);

// Drain pending HID reports (one ready report per destination per call). Internal -- called by usbTxPump().
void usbTxDrain(void);

// Priority-inversion guard: run a loop-context USB TX window (HID/vendor/CDC writes) at the usbd task's
// priority so TinyUSB's dcd DMA claim+start can't be preempted mid-claim (the issue-72 livelock; see
// usb_tx.cpp). Depth-counted; loop task only, always in a balanced pair. usbTxPump() boosts itself; wrap
// direct Serial/usb_web writes that can run at flood rate (e.g. per-relay logging).
void usbTxBoost(void);
void usbTxUnboost(void);

// Register a callback to run every USB frame ON THE usbd TASK (from tud_sof_cb, right after usbTxDrain()).
// This is how senders that DON'T go through Adafruit_USBD_HID get their transmits off the loop task too:
//   - mode_xinput flushes its raw custom-class IN endpoints;
//   - mode_xbox_og flushes its raw custom-class IN endpoint;
//   - webusb_config sends the status blob (its usb_web.flush() can otherwise block the loop on a full queue).
// Call once at setup() (before usbTxBegin()). Safe no-op if usb isn't up yet. Capacity is small + fixed.
typedef void (*usbTxDrainFn)(void);
void usbTxRegisterDrain(usbTxDrainFn fn);
