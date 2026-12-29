// SPDX-License-Identifier: GPL-2.0
/*
 * The NEM-4's display, 176 x 208 with 4 bits a color, as the phone's own
 * software left it: switched on. The panel has its own memory; what changed
 * in the frame buffer is sent as whole pictures, at most 30 a second, from a
 * copy, by DMA channel 1 as on Symbian.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fb.h>
#include <linux/gfp.h>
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

#define DMA_SET		0x04	/* four bits a channel */
#define DMA_CLEAR	0x08
#define DMA_CHANNEL	1
#define DMA_REQUEST	7

#define COLUMNS		0x15
#define PAGES		0x75
#define WRITE_MEMORY	0x5c

static void __iomem *lcd;
static u32 pictures, timeouts;
static void __iomem *dma, *dma_config;
static phys_addr_t port;
static u32 *copy;
static dma_addr_t copy_dma;
static bool no_dma;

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

/* See docs/HARDWARE.md in ngage-emu. +04 first: the channel takes no other
 * setting before. A picture takes 6 ms, which other programs can use. */
static bool lcd_dma(void)
{
	int i;

	writel(15 << 4 * DMA_CHANNEL, dma_config + DMA_CLEAR);
	writel(DMA_REQUEST << 4 * DMA_CHANNEL, dma_config + DMA_SET);
	writel(1, dma + 0x04);
	writel(0, dma + 0x08);
	writel(copy_dma, dma + 0x14);
	writel(4, dma + 0x18);
	writel(0x20, dma + 0x1c);
	writel(port + DATA, dma + 0x20);
	writel(0, dma + 0x24);
	writel(0x20, dma + 0x28);
	writel(0, dma + 0x10);
	writel(BYTES / 4 - 1, dma + 0x2c);
	wmb();
	writel(2, dma + 0x08);
	usleep_range(5500, 6500);
	for (i = 0; i < 40; i++) {
		if (!readl(dma + 0x08))
			return true;
		usleep_range(500, 1000);
	}
	writel(0, dma + 0x08);
	return false;
}

/* As the phone's boot code fills the screen (flash 0x6448) */
static void lcd_update(struct fb_info *info)
{
	int i;

	memcpy(copy, info->screen_buffer, BYTES);
	/* A program has the picture at another address: what the cache keeps
	 * under this one would hide its next drawing. */
	__cpuc_flush_dcache_area(info->screen_buffer, BYTES);
	dma_sync_single_for_device(info->device, copy_dma, BYTES, DMA_TO_DEVICE);

	lcd_range(COLUMNS, 0x0b100002);
	lcd_range(PAGES, HEIGHT << 20);
	lcd_command(WRITE_MEMORY);
	writel(PICTURE, lcd + CONFIG);
	if (no_dma) {
		for (i = 0; i < BYTES / 4; i++)	/* two pixels a word, the left one low */
			lcd_put(copy[i]);
	} else if (!lcd_dma()) {
		dev_warn(info->device, "no DMA to the display\n");
		timeouts++;
		no_dma = true;	/* the next picture goes without */
		schedule_delayed_work(&info->deferred_work, 1);
	}
	lcd_finish();
	ngage_note(NOTE_LCD_PICTURES, ++pictures);
	ngage_note(NOTE_LCD_TIMEOUTS, timeouts);
	ngage_note(NOTE_LCD_CONTROL, readl(lcd + CONFIG));
}

/*
 * A program can say when a picture is ready, by FBIO_NGAGE_READY. It goes to the
 * display at once then. Else, some time after the first change: that is even
 * only by chance for a game, whose pictures would take turns of one and two.
 */
#define FBIO_NGAGE_READY	_IO('N', 1)

static struct fb_info *display;
static unsigned long said;	/* when the last program did */

static void lcd_work(struct work_struct *work)
{
	lcd_update(display);
}
static DECLARE_DELAYED_WORK(update, lcd_work);

static void lcd_deferred(struct fb_info *info, struct list_head *pages)
{
	bool says = said && time_before(jiffies, said + HZ / 5);

	/* It may have stopped saying so, with a last picture */
	schedule_delayed_work(&update, says ? HZ / 5 : 0);
}

static int lcd_ioctl(struct fb_info *info, unsigned int request, unsigned long value)
{
	if (request != FBIO_NGAGE_READY)
		return -ENOTTY;
	said = jiffies | 1;
	mod_delayed_work(system_wq, &update, 0);
	return 0;
}

static struct fb_deferred_io lcd_defio = {
	.delay		= HZ / 30,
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
	.fb_ioctl	= lcd_ioctl,
};

static int lcd_probe(struct platform_device *pdev)
{
	void __iomem *pins;
	struct resource *res;
	struct fb_info *info;
	int r;

	lcd = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(lcd))
		return PTR_ERR(lcd);
	port = 0x10000000 | (res->start & 0xffffff);	/* as the DMA controller sees it */
	dma = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(dma))
		return PTR_ERR(dma);
	/* All channels' requests, so the memory card's driver has these, too */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 3);
	dma_config = res ? devm_ioremap(&pdev->dev, res->start, resource_size(res)) : NULL;
	if (!dma_config)
		return -ENOMEM;
	copy = alloc_pages_exact(BYTES, GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	copy_dma = dma_map_single(&pdev->dev, copy, BYTES, DMA_TO_DEVICE);
	if (dma_mapping_error(&pdev->dev, copy_dma)) {
		free_pages_exact(copy, BYTES);
		return -ENOMEM;
	}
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
	display = info;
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
