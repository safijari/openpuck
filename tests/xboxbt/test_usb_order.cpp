// Player order of the mounted USB interfaces (usb_mount.cpp).
#include "check.h"
#include "usb_mount.h"

Slot g_slot[NSLOT];
unsigned long g_connReplyMs[NSLOT];
static unsigned long s_ms = 100000;
static int s_enums;
unsigned long millis()
{
	return s_ms;
}
void faultDiagTrace(uint8_t, uint16_t)
{
}
void usbReenumerate(uint8_t)
{
	s_enums++;
}

static bool s_on[NSLOT];
static void run(int ms)
{
	for (int i = 0; i < ms; i += 10) {
		s_ms += 10;
		for (int s = 0; s < NSLOT; s++)
			if (s_on[s])
				g_connReplyMs[s] = s_ms;
		usbMountTask();
	}
}

int main()
{
	// Steam Controller in slot 1, pads in 0 and 2
	for (int s = 0; s < 3; s++)
		g_slot[s].used = true;
	g_slot[0].ble = g_slot[2].ble = true;
	usbMountEnable(true, 4);

	s_on[2] = true; // the second pad comes first
	run(3000);
	CHECK_EQ(g_usbMountCount, 1);
	CHECK_EQ(g_usbToBond[0], 2);
	s_on[1] = true;
	run(3000);
	s_on[0] = true;
	run(3000);
	CHECK_EQ(g_usbMountCount, 3);
	CHECK_EQ(g_usbToBond[0], 0);
	CHECK_EQ(g_usbToBond[1], 1); // the Steam Controller keeps its place
	CHECK_EQ(g_usbToBond[2], 2);
	CHECK_EQ(g_bondToUsb[2], 2);
	CHECK_EQ(s_enums, 3);

	// a pad dropping out and returning disturbs nothing
	s_on[0] = false;
	run(10000);
	s_on[0] = true;
	run(3000);
	CHECK_EQ(s_enums, 3);
	CHECK_EQ(g_usbToBond[0], 0);
	return finish("usb_order");
}
