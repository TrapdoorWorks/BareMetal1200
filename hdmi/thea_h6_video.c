// SPDX-License-Identifier: GPL-2.0+
/*
 * A fixed 1280x720 picture over HDMI for THE A1200 (Allwinner H6), for U-Boot.
 *
 * Path: framebuffer -> Display Engine 3 mixer 0 -> TCON TOP -> TCON TV0 -> DesignWare HDMI with its Synopsys PHY.
 * Register sequences and the PHY tables follow Linux 6.12 (drivers/gpu/drm/sun4i/ and drivers/clk/sunxi-ng/); the
 * HDMI controller is driven by U-Boot's own dw_hdmi.c.
 *
 * Nothing is read from the screen: no hot plug or EDID check, and DVI signalling (no sound), which HDMI TVs accept.
 *
 * Lights: floppy on = started; hard drive on as well = every step reported success.
 */

#include <dm.h>
#include <dw_hdmi.h>
#include <fdtdec.h>
#include <log.h>
#include <stdio.h>
#include <video.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>

DECLARE_GLOBAL_DATA_PTR;

#define WIDTH		1280
#define HEIGHT		720

#define SRAM_CTRL	0x03000004UL
#define CCU		0x03001000UL
#define DE		0x01000000UL	/* display engine clocks */
#define MIXER		0x01100000UL
#define HDMI		0x06000000UL
#define HDMI_PHY	0x06010000UL
#define TCON_TOP	0x06510000UL
#define TCON_TV0	0x06515000UL
#define PL_CFG		0x07022000UL
#define PL_DATA		0x07022010UL

#define PLL_EN		BIT(31)
#define PLL_LOCK_EN	BIT(29)
#define PLL_LOCK	BIT(28)
#define CLK_EN		BIT(31)
#define BGR		(BIT(16) | BIT(0))	/* bus gate and reset in one register */

#define BLD		0x0800		/* mixer: blender */
#define CH_UI		0x1800		/* mixer: first UI channel (channel 0 is video) */

/* Linux sun8i_hdmi_phy.c: sun50i_h6_mpll_cfg, sun50i_h6_cur_ctr (8 bits per colour) and sun50i_h6_phy_config */
static const struct hdmi_mpll_config h6_mpll_cfg[] = {
	{ 30666000, 0x00b3, 0x0000, 0x0012 },
	{ 36800000, 0x00b3, 0x0000, 0x0013 },
	{ 46000000, 0x00b3, 0x0000, 0x0013 },
	{ 61333000, 0x0072, 0x0001, 0x0013 },
	{ 73600000, 0x0072, 0x0001, 0x0013 },
	{ 92000000, 0x0072, 0x0001, 0x0013 },	/* 74.25 MHz uses this one */
	{ 122666000, 0x0051, 0x0002, 0x0019 },
	{ 147200000, 0x0051, 0x0002, 0x0019 },
	{ 184000000, 0x0051, 0x0002, 0x0019 },
	{ ~0UL, 0x0000, 0x0000, 0x0000 }
};

static const struct hdmi_phy_config h6_phy_cfg[] = {
	/* clock      symbol  term    vlev */
	{ 27000000,  0x8009, 0x0007, 0x02b0 },
	{ 74250000,  0x8009, 0x0006, 0x022d },
	{ 148500000, 0x8029, 0x0006, 0x0270 },
	{ ~0UL,      0x0000, 0x0000, 0x0000 }
};

static const struct display_timing mode_720p = {
	.pixelclock.typ = 74250000,
	.hactive.typ = WIDTH,
	.hfront_porch.typ = 110,
	.hsync_len.typ = 40,
	.hback_porch.typ = 220,
	.vactive.typ = HEIGHT,
	.vfront_porch.typ = 5,
	.vsync_len.typ = 5,
	.vback_porch.typ = 20,
	.flags = DISPLAY_FLAGS_HSYNC_HIGH | DISPLAY_FLAGS_VSYNC_HIGH | DISPLAY_FLAGS_DE_HIGH,
	.hdmi_monitor = false,
};

static int pll_start(ulong reg, u32 factors)
{
	int i;

	writel(PLL_EN | PLL_LOCK_EN | factors, reg);
	for (i = 0; i < 10000; i++) {
		if (readl(reg) & PLL_LOCK)
			return 0;
		udelay(1);
	}
	printf("thea-hdmi: the clock at %lx did not lock\n", reg);
	return -ETIMEDOUT;
}

static int clocks_on(void)
{
	int ret;

	/* PLL_VIDEO0 = 24 MHz * 99 / 2 / 4 = 297 MHz; PLL_DE = 24 MHz * 50 / 2 = 600 MHz */
	ret = pll_start(CCU + 0x040, (98 << 8) | BIT(1));
	if (ret)
		return ret;
	ret = pll_start(CCU + 0x060, (49 << 8) | BIT(1));
	if (ret)
		return ret;

	/* SRAM C belongs to the display engine */
	clrbits_le32(SRAM_CTRL, BIT(24));

	/* display engine: from PLL_DE, then its bus, then the clocks inside it for mixer 0 */
	writel(CLK_EN, CCU + 0x600);
	setbits_le32(CCU + 0x60c, BGR);
	setbits_le32(DE + 0x00, BIT(0));
	setbits_le32(DE + 0x04, BIT(0));
	setbits_le32(DE + 0x08, BIT(0));
	clrbits_le32(DE + 0x0c, 0xf);

	/* timing unit: PLL_VIDEO0 / 4 = 74.25 MHz */
	setbits_le32(CCU + 0xb5c, BGR);
	writel(CLK_EN | 3, CCU + 0xb80);
	setbits_le32(CCU + 0xb9c, BGR);

	/* HDMI: TMDS clock PLL_VIDEO0 / 4, the slow clock, both resets (PHY and controller) and HDCP's */
	writel(CLK_EN | 3, CCU + 0xb00);
	writel(CLK_EN, CCU + 0xb04);
	setbits_le32(CCU + 0xb1c, BIT(17) | BGR);
	writel(CLK_EN, CCU + 0xc40);
	setbits_le32(CCU + 0xc4c, BGR);
	udelay(100);

	return 0;
}

static void mixer_set(ulong fb)
{
	static const u32 off[] = {	/* extras that stay off */
		0x70000, 0x70800, 0x71000, 0x71800, 0x72000, 0x80000, 0xa0000, 0xa8000, 0xd0000, 0xd8000
	};
	const u32 size = ((HEIGHT - 1) << 16) | (WIDTH - 1);
	int i;

	for (i = 0; i < 0x3000; i += 4)
		writel(0, MIXER + i);
	for (i = 0; i < ARRAY_SIZE(off); i++)
		writel(0, MIXER + off[i]);

	writel(1, MIXER + 0x00);		/* on */
	writel(size, MIXER + 0x0c);

	writel(0xff000000, MIXER + BLD + 0x88);	/* background black */
	writel(0xff000000, MIXER + BLD + 0x04);
	for (i = 0; i < 4; i++)
		writel(0x03010301, MIXER + BLD + 0x90 + 4 * i);
	writel(size, MIXER + BLD + 0x8c);	/* output size */
	writel(size, MIXER + BLD + 0x08);	/* pipe 0 input size */
	writel(1, MIXER + BLD + 0x80);		/* pipe 0 takes channel 1 */
	writel(BIT(8) | BIT(0), MIXER + BLD + 0x00);

	/* the framebuffer: XRGB8888, opaque */
	writel(size, MIXER + CH_UI + 0x04);
	writel(WIDTH * 4, MIXER + CH_UI + 0x0c);
	writel(fb, MIXER + CH_UI + 0x10);
	writel(size, MIXER + CH_UI + 0x88);
	writel((0xffU << 24) | (4 << 8) | (2 << 1) | BIT(0), MIXER + CH_UI + 0x00);

	writel(1, MIXER + 0x08);		/* take the settings */
}

static void tcon_set(void)
{
	const u32 size = ((WIDTH - 1) << 16) | (HEIGHT - 1);

	/* TCON TOP: mixer 0 to TCON TV0 (number 2), HDMI fed from it (number - 1), and its clock gate */
	writel(2, TCON_TOP + 0x1c);
	writel((1U << 28) | BIT(20), TCON_TOP + 0x20);

	writel(0, TCON_TV0 + 0x00);
	writel(0, TCON_TV0 + 0x04);		/* no interrupts */
	writel(0, TCON_TV0 + 0x08);
	writel(~0U, TCON_TV0 + 0xf4);
	writel(28 << 4, TCON_TV0 + 0x90);	/* clock delay */
	writel(size, TCON_TV0 + 0x94);
	writel(size, TCON_TV0 + 0x98);
	writel(size, TCON_TV0 + 0x9c);
	writel((1649 << 16) | 259, TCON_TV0 + 0xa0);	/* line: total, sync + back porch */
	writel((1500 << 16) | 24, TCON_TV0 + 0xa4);	/* frame: twice the total, sync + back porch */
	writel((39 << 16) | 4, TCON_TV0 + 0xa8);	/* sync widths */
	writel(BIT(25) | BIT(24), TCON_TV0 + 0x88);	/* both syncs positive */
	writel(BIT(0), TCON_TV0 + 0x00);		/* output from the TV half */
	setbits_le32(TCON_TV0 + 0x90, BIT(31));
	setbits_le32(TCON_TV0 + 0x00, BIT(31));
}

static int hdmi_on(void)
{
	static const struct dw_hdmi_phy_ops ops = {
		.phy_set = dw_hdmi_phy_cfg,
	};
	static struct dw_hdmi hdmi;

	/* the PHY's reference resistor */
	setbits_le32(HDMI_PHY + 0x04, BIT(31));
	clrsetbits_le32(HDMI_PHY + 0x04, 0xffff0000, 0x80c00000);

	hdmi.ioaddr = HDMI;
	hdmi.reg_io_width = 1;
	hdmi.mpll_cfg = h6_mpll_cfg;
	hdmi.phy_cfg = h6_phy_cfg;
	hdmi.i2c_clk_high = 0xd8;
	hdmi.i2c_clk_low = 0xfe;
	hdmi.ops = &ops;

	dw_hdmi_init(&hdmi);
	dw_hdmi_phy_init(&hdmi);

	return dw_hdmi_enable(&hdmi, &mode_720p);
}

static int thea_h6_video_probe(struct udevice *dev)
{
	struct video_uc_plat *plat = dev_get_uclass_plat(dev);
	struct video_priv *uc_priv = dev_get_uclass_priv(dev);
	int ret;

	/* Before relocation there is nothing to do */
	if (!(gd->flags & GD_FLG_RELOC))
		return 0;

	writel(0x11717777, PL_CFG);
	setbits_le32(PL_DATA, BIT(7));		/* floppy light: started */

	printf("thea-hdmi: clocks\n");
	ret = clocks_on();
	if (ret)
		return ret;

	printf("thea-hdmi: display engine and timing, framebuffer %lx\n", plat->base);
	memset((void *)plat->base, 0, WIDTH * HEIGHT * 4);
	mixer_set(plat->base);
	tcon_set();

	printf("thea-hdmi: HDMI\n");
	ret = hdmi_on();
	if (ret) {
		printf("thea-hdmi: HDMI did not start (%d)\n", ret);
		return ret;
	}

	uc_priv->xsize = WIDTH;
	uc_priv->ysize = HEIGHT;
	uc_priv->bpix = VIDEO_BPP32;
	video_set_flush_dcache(dev, 1);

	setbits_le32(PL_DATA, BIT(6));		/* hard drive light: done */
	printf("thea-hdmi: 1280x720 on\n");

	return 0;
}

static int thea_h6_video_bind(struct udevice *dev)
{
	struct video_uc_plat *plat = dev_get_uclass_plat(dev);

	plat->size = WIDTH * HEIGHT * 4;

	return 0;
}

U_BOOT_DRIVER(thea_h6_video) = {
	.name	= "thea_h6_video",
	.id	= UCLASS_VIDEO,
	.bind	= thea_h6_video_bind,
	.probe	= thea_h6_video_probe,
	.flags	= DM_FLAG_PRE_RELOC,
};

U_BOOT_DRVINFO(thea_h6_video) = {
	.name = "thea_h6_video"
};
