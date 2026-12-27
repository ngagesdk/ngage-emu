// SPDX-License-Identifier: GPL-2.0
/*
 * The NEM-4's display, 176 x 208 with 4 bits a color, as the phone's own
 * software left it: switched on. The panel has its own memory; what changed
 * in the frame buffer is sent as whole pictures, at most 20 a second.
 */
#include <linux/fb.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/vmalloc.h>

#define WIDTH		176
#define HEIGHT		208
#define BYTES		(WIDTH * HEIGHT * 2)

#define CONFIG		0x00
#define CONTROL		0x04
#define IDLE		BIT(2)
#define DATA		0x08

#define COMMAND		0x09200000
#define PARAMETERS	0x09240003	/* four bytes */
#define PICTURE		0x8924d67f	/* 176 x 208 x 12 bits */

#define COLUMNS		0x15
#define PAGES		0x75
#define WRITE_MEMORY	0x5c

static void __iomem *lcd;

static void lcd_put(u32 config, u32 v)
{
	int i;

	writel(config, lcd + CONFIG);
	for (i = 0; i < 1000 && !(readl(lcd + CONTROL) & IDLE); i++)
		cpu_relax();
	writel(v, lcd + DATA);
}

static void lcd_update(struct fb_info *info)
{
	const u32 *p = (const u32 *)info->screen_buffer;
	int i;

	lcd_put(COMMAND, COLUMNS);
	lcd_put(PARAMETERS, 0x0b100002);
	lcd_put(COMMAND, PAGES);
	lcd_put(PARAMETERS, HEIGHT << 20);
	lcd_put(COMMAND, WRITE_MEMORY);
	writel(PICTURE, lcd + CONFIG);
	for (i = 0; i < BYTES / 4; i++) {	/* two pixels a word, the left one low */
		while (!(readl_relaxed(lcd + CONTROL) & IDLE))
			cpu_relax();
		writel_relaxed(p[i], lcd + DATA);
	}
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
	struct fb_info *info;
	int r;

	lcd = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(lcd))
		return PTR_ERR(lcd);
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
