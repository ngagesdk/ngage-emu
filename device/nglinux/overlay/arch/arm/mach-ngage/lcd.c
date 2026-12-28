// SPDX-License-Identifier: GPL-2.0
/*
 * The NEM-4's display, 176 x 208 with 4 bits a color, as the phone's own
 * software left it: switched on. The panel has its own memory; what changed
 * in the frame buffer is sent as whole pictures, at most 20 a second.
 */
#include <linux/delay.h>
#include <linux/fb.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/vmalloc.h>
#include <asm/cacheflush.h>

#include "notes.h"

#define WIDTH		176
#define HEIGHT		208
#define BYTES		(WIDTH * HEIGHT * 2)

#define CONFIG		0x00
#define CONTROL		0x04
#define IDLE		BIT(2)
#define DATA		0x08

#define FINISH		0x49200000
#define FINISHED	BIT(30)
#define COMMAND		0x09200000
#define PARAMETERS	0x09240003	/* four bytes */
#define PICTURE		0x8924d67f	/* 176 x 208 x 12 bits */

/* The pin functions that lead the panel's lines to this interface. Symbian
 * sets them for each picture and takes them away after it. */
#define PINS_1		0x08
#define PINS_1_LCD	0x0002
#define PINS_2		0x10
#define PINS_2_LCD	0x0050
#define PINS_3		0x18
#define PINS_3_LCD	0x2000

#define COLUMNS		0x15
#define PAGES		0x75
#define WRITE_MEMORY	0x5c

static void __iomem *lcd;
static u32 pictures, timeouts;

static void lcd_put(u32 v)
{
	int i;

	for (i = 0; i < 1000 && !(readl(lcd + CONTROL) & IDLE); i++)
		cpu_relax();
	timeouts += i == 1000;
	writel(v, lcd + DATA);
}

/* Ends what was sent before. */
static void lcd_finish(void)
{
	int i;

	writel(FINISH, lcd + CONFIG);
	for (i = 0; i < 100; i++) {
		if (readl(lcd + CONFIG) & FINISHED)
			return;
		udelay(10);
	}
	timeouts++;
	writel(2, lcd + CONTROL);
	writel(1, lcd + CONTROL);
	writel(FINISH, lcd + CONFIG);
}

static void lcd_command(u32 command)
{
	lcd_finish();
	writel(COMMAND, lcd + CONFIG);
	lcd_put(command);
}

/* The four parameters take two words; without the second one the panel
 * takes no picture. */
static void lcd_range(u32 command, u32 range)
{
	lcd_command(command);
	writel(PARAMETERS, lcd + CONFIG);
	lcd_put(range);
	lcd_put(0);
}

/* As the phone's boot code fills the screen (flash 0x6448) */
static void lcd_update(struct fb_info *info)
{
	const u32 *p = (const u32 *)info->screen_buffer;
	int i;

	lcd_range(COLUMNS, 0x0b100002);
	lcd_range(PAGES, HEIGHT << 20);
	lcd_command(WRITE_MEMORY);
	writel(PICTURE, lcd + CONFIG);
	for (i = 0; i < BYTES / 4; i++)	/* two pixels a word, the left one low */
		lcd_put(p[i]);
	lcd_finish();
	/* A program has the picture at another address: what the cache keeps
	 * under this one would hide its next drawing. */
	__cpuc_flush_dcache_area(info->screen_buffer, BYTES);
	ngage_note(NOTE_LCD_PICTURES, ++pictures);
	ngage_note(NOTE_LCD_TIMEOUTS, timeouts);
	ngage_note(NOTE_LCD_CONTROL, readl(lcd + CONFIG));
}

static void lcd_deferred(struct fb_info *info, struct list_head *pages)
{
	lcd_update(info);
}

static struct fb_deferred_io lcd_defio = {
	.delay		= HZ / 20,
	.deferred_io	= lcd_deferred,
};

static void lcd_damage_range(struct fb_info *info, off_t off, size_t len)
{
	schedule_delayed_work(&info->deferred_work, info->fbdefio->delay);
}

static void lcd_damage_area(struct fb_info *info, u32 x, u32 y, u32 w, u32 h)
{
	schedule_delayed_work(&info->deferred_work, info->fbdefio->delay);
}

FB_GEN_DEFAULT_DEFERRED_SYSMEM_OPS(lcd, lcd_damage_range, lcd_damage_area)

static int lcd_setcolreg(unsigned int n, unsigned int r, unsigned int g, unsigned int b,
			 unsigned int t, struct fb_info *info)
{
	if (n >= 16)
		return -EINVAL;
	((u32 *)info->pseudo_palette)[n] = (r >> 12) << 8 | (g >> 12) << 4 | b >> 12;
	return 0;
}

static const struct fb_ops lcd_ops = {
	.owner		= THIS_MODULE,
	FB_DEFAULT_DEFERRED_OPS(lcd),
	.fb_setcolreg	= lcd_setcolreg,
};

static int lcd_probe(struct platform_device *pdev)
{
	void __iomem *pins;
	struct fb_info *info;
	int r;

	lcd = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(lcd))
		return PTR_ERR(lcd);
	pins = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(pins))
		return PTR_ERR(pins);
	writew(readw(pins + PINS_1) | PINS_1_LCD, pins + PINS_1);
	writew(readw(pins + PINS_2) | PINS_2_LCD, pins + PINS_2);
	writew(readw(pins + PINS_3) | PINS_3_LCD, pins + PINS_3);
	info = framebuffer_alloc(16 * sizeof(u32), &pdev->dev);
	if (!info)
		return -ENOMEM;
	info->pseudo_palette = info->par;
	info->screen_buffer = vzalloc(PAGE_ALIGN(BYTES));
	if (!info->screen_buffer) {
		framebuffer_release(info);
		return -ENOMEM;
	}
	info->screen_size = BYTES;
	info->flags = FBINFO_VIRTFB;
	info->fbops = &lcd_ops;
	info->fbdefio = &lcd_defio;
	strscpy(info->fix.id, "ngage", sizeof(info->fix.id));
	info->fix.smem_len = PAGE_ALIGN(BYTES);
	info->fix.type = FB_TYPE_PACKED_PIXELS;
	info->fix.visual = FB_VISUAL_TRUECOLOR;
	info->fix.line_length = WIDTH * 2;
	info->var.xres = WIDTH;
	info->var.yres = HEIGHT;
	info->var.xres_virtual = WIDTH;
	info->var.yres_virtual = HEIGHT;
	info->var.bits_per_pixel = 16;
	info->var.red.offset = 8;
	info->var.red.length = 4;
	info->var.green.offset = 4;
	info->var.green.length = 4;
	info->var.blue.length = 4;
	fb_deferred_io_init(info);
	r = register_framebuffer(info);
	if (r) {
		fb_deferred_io_cleanup(info);
		vfree(info->screen_buffer);
		framebuffer_release(info);
	}
	return r;
}

static const struct of_device_id lcd_match[] = {
	{ .compatible = "nokia,ngage-lcd" },
	{ }
};

static struct platform_driver lcd_driver = {
	.driver = {
		.name = "ngage-lcd",
		.of_match_table = lcd_match,
		.suppress_bind_attrs = true,
	},
	.probe = lcd_probe,
};
builtin_platform_driver(lcd_driver);
