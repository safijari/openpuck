#include "host.h"
#include "mode_dinput.h"
#include "usb_mount.h"

TEST(controller_mounts_after_the_set_settles)
{
	host::boot(g_dinputCtl, MODE_DINPUT);
	CHECK_EQ(host::usb.interfaces.size(), 0);
	host::link(1);
	host::run(1500);
	CHECK_EQ(host::usb.interfaces.size(), 0);
	host::run(1000);
	CHECK_EQ(host::usb.interfaces.size(), 1);
	CHECK_EQ(g_usbToBond[0], 1);
	CHECK_EQ(g_bondToUsb[1], 0);
}

TEST(later_controller_does_not_reorder_earlier_ones)
{
	host::link(2);
	host::boot(g_dinputCtl, MODE_DINPUT);
	host::link(0);
	host::run(3000);
	CHECK_EQ(g_usbMountCount, 2);
	CHECK_EQ(g_usbToBond[0], 2);
	CHECK_EQ(g_usbToBond[1], 0);
}

TEST(dropout_during_play_does_not_reenumerate)
{
	host::link(0);
	host::link(1);
	host::boot(g_dinputCtl, MODE_DINPUT);
	host::run(3000);
	unsigned before = host::usb.enumerations;
	host::unlink(1);
	host::run(120000);
	CHECK_EQ(host::usb.enumerations, before);
	CHECK_EQ(g_usbMountCount, 2);
}

TEST(idle_rig_drops_dead_interfaces)
{
	host::link(0);
	host::boot(g_dinputCtl, MODE_DINPUT);
	host::run(3000);
	host::unlink(0);
	host::run(59000);
	CHECK_EQ(g_usbMountCount, 1);
	host::run(4000);
	CHECK_EQ(g_usbMountCount, 0);
	CHECK_EQ(host::usb.interfaces.size(), 0);
}
