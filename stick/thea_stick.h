/*
 * While the boot loader waits for the power button: notice something being plugged into (or pulled out of) the USB
 * sockets, and read them again, so that a stick put in while the machine waits is there when the button is pressed.
 * The floppy light flickers while the sockets are read, and is solid when the machine is ready.
 *
 * Included by trapdoor-linux's thea_leds.h (stick/build.sh puts it there), U-Boot only.
 */
#include <cyclic.h>
#include <dm.h>
#include <gzip.h>
#include <malloc.h>
#include <video.h>
#include <memalign.h>
#include <usb.h>
#include <dm/uclass.h>

#include "thea_splash.h"

static unsigned int *stick_pix;         /* the splash, while it is up */
static ulong stick_on_at;               /* when HDMI was switched on */

/* switch HDMI on, which stays off on the way to Linux, and put the picture up; the hard drive light says it did */
static int stick_screen_on(struct udevice **dev)
{
	struct video_priv *priv;
	unsigned long len = sizeof(splash_gz);
	int ret, first = !env_get("thea_screen");

	env_set("thea_screen", "1");
	ret = uclass_first_device_err(UCLASS_VIDEO, dev);
	if (ret) {
		printf("THEA: no picture (%d)\n", ret);
		return CMD_RET_FAILURE;
	}
	led_set(PL_HDD, 1);
	if (!first)
		return 0;
	stick_on_at = get_timer(0);
	priv = dev_get_uclass_priv(*dev);
	stick_pix = malloc(SPLASH_W * SPLASH_H * 4);
	if (!stick_pix || priv->xsize != SPLASH_W || priv->ysize != SPLASH_H ||
	    gunzip(stick_pix, SPLASH_W * SPLASH_H * 4, (unsigned char *)splash_gz, &len)) {
		printf("THEA: no splash\n");
		free(stick_pix);
		stick_pix = NULL;
		return 0;
	}
	splash_frame(priv->fb, stick_pix, 0);
	video_sync(*dev, true);
	return 0;
}

/* the zoom through the door, once the TV has had time to show the picture; it ends black */
static void stick_dive(struct udevice *dev)
{
	struct video_priv *priv = dev_get_uclass_priv(dev);
	ulong start;
	unsigned int t;

	if (!stick_pix)
		return;
	while (get_timer(stick_on_at) < SPLASH_HOLD_MS)
		mdelay(10);
	start = get_timer(0);
	do {
		ulong ms = get_timer(start);

		t = ms >= SPLASH_DIVE_MS ? SPLASH_END : ms * SPLASH_END / SPLASH_DIVE_MS;
		splash_frame(priv->fb, stick_pix, t);
		video_sync(dev, true);
	} while (t < SPLASH_END);
	free(stick_pix);
	stick_pix = NULL;
}

/*
 * `thea_screen on` puts the splash up, and the boot loader does that itself on a double tap, so that the TV wakes while
 * the stick is read. `thea_screen`, for the stick's script when everything is loaded, dives into it.
 */
static int do_thea_screen(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	struct udevice *dev;
	int ret = stick_screen_on(&dev);

	if (!ret && argc < 2)
		stick_dive(dev);
	return ret;
}

U_BOOT_CMD(thea_screen, 2, 0, do_thea_screen, "switch the HDMI picture on", "[on]");

/*
 * Taps of the power button: one starts Linux, two are for the stick's script to act on (thea_taps). Presses more than
 * STICK_GAP apart are not a double tap, so that pressing again out of impatience while Linux loads means nothing.
 */
#define STICK_GAP       500     /* ms from letting go to the next press */

static int stick_taps, stick_down;
static ulong stick_up_at;

/* from led_button(), wherever the button is looked at */
static void stick_tap(void)
{
	if (led_low_reads >= 2 && !stick_down) {
		ulong since = get_timer(stick_up_at);

		stick_down = 1;
		if (!stick_taps || since > STICK_GAP)
			stick_taps = 1;
		else if (since >= 40)           /* less than that is the contact bouncing */
			stick_taps++;
	} else if (!led_low_reads && stick_down) {
		stick_down = 0;
		stick_up_at = get_timer(0);
	}
}

/* once the button has been pressed: allow for more taps, then say how many there were */
static void stick_count(void)
{
	ulong start = get_timer(0);

	while (stick_taps && get_timer(start) < 3000 && (stick_down || get_timer(stick_up_at) <= STICK_GAP)) {
		led_button();
		mdelay(10);
	}
	env_set_ulong("thea_taps", stick_taps);
}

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
