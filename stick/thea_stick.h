/*
 * While the boot loader waits for the power button: notice something being plugged into (or pulled out of) the USB
 * sockets, and read them again, so that a stick put in while the machine waits is there when the button is pressed.
 * The floppy light flickers while the sockets are read, and is solid when the machine is ready.
 *
 * Included by trapdoor-linux's thea_leds.h (stick/build.sh puts it there), U-Boot only.
 */
#include <cyclic.h>
#include <dm.h>
#include <memalign.h>
#include <usb.h>
#include <dm/uclass.h>

/* `thea_screen`: HDMI stays off on the way to Linux; this switches it on. The hard drive light says that it did. */
static int do_thea_screen(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	struct udevice *dev;
	int ret;

	env_set("thea_screen", "1");
	ret = uclass_first_device_err(UCLASS_VIDEO, &dev);
	if (ret) {
		printf("THEA: no picture (%d)\n", ret);
		return CMD_RET_FAILURE;
	}
	led_set(PL_HDD, 1);
	return 0;
}

U_BOOT_CMD(thea_screen, 1, 0, do_thea_screen, "switch the HDMI picture on", "");

static struct cyclic_info stick_cyclic;
static u64 stick_was;           /* the hub ports that had something on them */
static ulong stick_looked;
static int stick_read_once;
static int stick_waited;        /* the button has been asked for */

/* runs while the USB code waits: the light goes on flickering, and a press of the button is not missed */
static void stick_blink(struct cyclic_info *c)
{
	led_button();
	led_set(PL_FLOPPY, disk_lit(get_timer(led_start)));
}

static u64 stick_ports(void)
{
	struct udevice *dev;
	struct uclass *uc;
	u64 seen = 0;
	int bit = 0;

	if (uclass_get(UCLASS_USB_HUB, &uc))
		return 0;
	uclass_foreach_dev(dev, uc) {
		struct usb_hub_device *hub;
		struct usb_device *udev;
		int port;

		if (!device_active(dev))
			continue;
		hub = dev_get_uclass_priv(dev);
		udev = dev_get_parent_priv(dev);
		for (port = 1; port <= hub->desc.bNbrPorts && bit < 64; port++, bit++) {
			ALLOC_CACHE_ALIGN_BUFFER(struct usb_port_status, st, 1);

			if (usb_get_port_status(udev, port, st) >= 0 &&
			    (le16_to_cpu(st->wPortStatus) & USB_PORT_STAT_CONNECTION))
				seen |= 1ULL << bit;
		}
	}
	return seen;
}

static void stick_read(const char *command)
{
	led_start = get_timer(0);
	cyclic_register(&stick_cyclic, stick_blink, 20000, "thea_stick");
	run_command(command, 0);
	cyclic_unregister(&stick_cyclic);
	stick_was = stick_ports();
	stick_looked = get_timer(0);
}

/* before the first wait: whatever is plugged in already */
static void stick_first(void)
{
	if (stick_read_once)
		return;
	stick_read_once = 1;
	stick_read("usb start");
}

/* called over and over while waiting */
static void stick_watch(void)
{
	if (get_timer(stick_looked) < 300)
		return;
	stick_looked = get_timer(0);
	if (stick_ports() == stick_was)
		return;
	stick_read("sleep 1; usb stop; usb start");     /* a moment for the plug to seat */
	if (!led_pressed)
		led_set(PL_FLOPPY, 1);
}
