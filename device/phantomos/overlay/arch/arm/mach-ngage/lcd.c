// SPDX-License-Identifier: GPL-2.0
/*
 * The display, 176 x 208 with 4 bits a color, as the phone's own software left
 * it: switched on. The panel has its own memory; what changed in the frame
 * buffer is sent as whole pictures, at most 30 a second, by DMA channel 1 as on
 * Symbian.
 *
 * The QD's panel is another one, with the commands that became MIPI's. It has 16
 * bits a pixel in Symbian, but takes 12 as well, packed as the NEM-4's: so every
 * program draws the same way on both.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fb.h>
#include <linux/gfp.h>
#include <linux/io.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/mm.h>
#include <asm/cacheflush.h>

#include "notes.h"

#define WIDTH  176
#define HEIGHT 208
#define BYTES  (WIDTH * HEIGHT * 2)

#define CONFIG  0x00
#define CONTROL 0x04
#define IDLE    BIT(2)
#define DATA    0x08

#define FINISH     0x49200000
#define FINISHED   BIT(30)
#define COMMAND    0x09200000
#define PARAMETERS 0x09240003 /* four bytes */
#define PICTURE    0x8924d67f /* 176 x 208 x 12 bits */

/* The pin functions that lead the panel's lines to this interface. Symbian
 * sets them for each picture and takes them away after it. */
#define PINS_1     0x08
#define PINS_1_LCD 0x0002
#define PINS_2     0x10
#define PINS_2_LCD 0x0050
#define PINS_3     0x18
#define PINS_3_LCD 0x2000

#define DMA_SET     0x04 /* four bits a channel */
#define DMA_CLEAR   0x08
#define DMA_CHANNEL 1
#define DMA_REQUEST 7

#define COLUMNS      0x15
#define PAGES        0x75
#define WRITE_MEMORY 0x5c
#define DISPLAY_ON   0xaf
#define DISPLAY_OFF  0xae

/* The QD's panel. Its parameters go four bytes a word, the first one lowest. */
#define DCS_PARAMETERS(n) (0x092c0000 | ((n) - 1))
#define DCS_AWAKE         0x11
#define DCS_ON            0x29
#define DCS_OFF           0x28
#define DCS_COLUMNS       0x2a /* first and last, the high byte first */
#define DCS_PAGES         0x2b
#define DCS_WRITE         0x2c
#define DCS_DIRECTIONS    0x36
#define DIRECTIONS        0xd4 /* as Symbian's driver: the panel is upside down */
#define DCS_FORMAT        0x3a
#define FORMAT_444        3

static void __iomem *lcd;
static u32 pictures, timeouts;
static void __iomem *dma, *dma_config;
static phys_addr_t port;
static u32 *picture;
static dma_addr_t picture_dma;
static bool no_dma;
static bool dcs;  /* it is the QD's panel */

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

static void dcs_set(u32 command, u32 parameters, int n)
{
	lcd_command(command);
	writel(DCS_PARAMETERS(n), lcd + CONFIG);
	lcd_put(parameters);
}

static void dcs_start(void)
{
	lcd_command(DCS_AWAKE);
	lcd_finish();
	msleep(120);  /* what such a panel needs if it slept */
	dcs_set(DCS_DIRECTIONS, DIRECTIONS, 1);
	dcs_set(DCS_FORMAT, FORMAT_444, 1);
	lcd_command(DCS_ON);
	lcd_finish();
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
	writel(picture_dma, dma + 0x14);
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
static void lcd_picture(struct fb_info *info)
{
	int i;

	/* All of the 8 KB: a program has the picture at another address, whose
	 * lines have to get to the memory, and what the cache keeps under this
	 * one would hide its next drawing. */
	flush_cache_all();

	if (dcs) {
		dcs_set(DCS_COLUMNS, (WIDTH - 1) << 24, 4);
		dcs_set(DCS_PAGES, (HEIGHT - 1) << 24, 4);
		lcd_command(DCS_WRITE);
	} else {
		lcd_range(COLUMNS, 0x0b100002);
		lcd_range(PAGES, HEIGHT << 20);
		lcd_command(WRITE_MEMORY);
	}
	writel(PICTURE, lcd + CONFIG);
	if (no_dma) {
		for (i = 0; i < BYTES / 4; i++) /* two pixels a word, the left one low */
			lcd_put(picture[i]);
	} else if (!lcd_dma()) {
		dev_warn(info->device, "no DMA to the display\n");
		timeouts++;
		no_dma = true; /* the next picture goes without */
		schedule_delayed_work(&info->deferred_work, 1);
	}
	lcd_finish();
	ngage_note(NOTE_LCD_PICTURES, ++pictures);
	ngage_note(NOTE_LCD_TIMEOUTS, timeouts);
	ngage_note(NOTE_LCD_CONTROL, readl(lcd + CONFIG));
}

/*
 * The panel goes off some time after the light, see uem.c. Symbian's driver, lcd.ldd,
 * sends the same commands. The panel keeps its picture, but gets a new one first.
 */
static bool wanted = true, shown = true;
static DEFINE_MUTEX(panel_lock);
static struct fb_info *display;

static void panel_work(struct work_struct *work)
{
	mutex_lock(&panel_lock);
	if (display && READ_ONCE(wanted) != shown) {
		if (!shown)
			lcd_picture(display);
		lcd_command(dcs ? shown ? DCS_OFF : DCS_ON : shown ? DISPLAY_OFF
		                                                   : DISPLAY_ON);
		lcd_finish();
		shown = !shown;
	}
	mutex_unlock(&panel_lock);
}
static DECLARE_WORK(panel, panel_work);

/* From an interrupt, too */
void ngage_panel(bool on)
{
	if (wanted == on)
		return;
	WRITE_ONCE(wanted, on);
	schedule_work(&panel);
}

bool ngage_panel_on(void)
{
	return READ_ONCE(wanted);
}

static void lcd_update(struct fb_info *info)
{
	mutex_lock(&panel_lock);
	if (shown)
		lcd_picture(info);
	mutex_unlock(&panel_lock);
}

/*
 * A program can say when a picture is ready, by FBIO_NGAGE_READY. It goes to the
 * display at once then. Else, some time after the first change: that is even
 * only by chance for a game, whose pictures would take turns of one and two.
 */
#define FBIO_NGAGE_READY _IO('N', 1)

static unsigned long said; /* when the last program did */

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

/* A program that says so gets the memory as it is, at this offset: without a
 * fault for each page of each picture. */
#define PLAIN (0x100000 >> PAGE_SHIFT)

static int lcd_mmap(struct fb_info *info, struct vm_area_struct *vma)
{
	unsigned long size = vma->vm_end - vma->vm_start;

	if (vma->vm_pgoff != PLAIN)
		return fb_deferred_io_mmap(info, vma);
	if (size > PAGE_ALIGN(BYTES))
		return -EINVAL;
	return remap_pfn_range(vma, vma->vm_start, __phys_to_pfn(__pa(picture)), size, vma->vm_page_prot);
}

static struct fb_deferred_io lcd_defio = {
	.delay = HZ / 30,
	.deferred_io = lcd_deferred,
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
	.owner = THIS_MODULE,
	__FB_DEFAULT_DEFERRED_OPS_RDWR(lcd),
	__FB_DEFAULT_DEFERRED_OPS_DRAW(lcd),
	.fb_mmap = lcd_mmap,
	.fb_setcolreg = lcd_setcolreg,
	.fb_ioctl = lcd_ioctl,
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
	port = 0x10000000 | (res->start & 0xffffff); /* as the DMA controller sees it */
	dma = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(dma))
		return PTR_ERR(dma);
	/* All channels' requests, so the memory card's driver has these, too */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 3);
	dma_config = res ? devm_ioremap(&pdev->dev, res->start, resource_size(res)) : NULL;
	if (!dma_config)
		return -ENOMEM;
	picture = alloc_pages_exact(PAGE_ALIGN(BYTES), GFP_KERNEL | __GFP_ZERO);
	if (!picture)
		return -ENOMEM;
	picture_dma = dma_map_single(&pdev->dev, picture, BYTES, DMA_TO_DEVICE);
	if (dma_mapping_error(&pdev->dev, picture_dma)) {
		free_pages_exact(picture, PAGE_ALIGN(BYTES));
		return -ENOMEM;
	}
	pins = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(pins))
		return PTR_ERR(pins);
	writew(readw(pins + PINS_1) | PINS_1_LCD, pins + PINS_1);
	writew(readw(pins + PINS_2) | PINS_2_LCD, pins + PINS_2);
	writew(readw(pins + PINS_3) | PINS_3_LCD, pins + PINS_3);
	dcs = of_device_is_compatible(pdev->dev.of_node, "nokia,ngage-rh29-lcd");
	if (dcs)
		dcs_start();
	info = framebuffer_alloc(16 * sizeof(u32), &pdev->dev);
	if (!info)
		return -ENOMEM;
	info->pseudo_palette = info->par;
	info->screen_buffer = (char *)picture;
	info->screen_size = BYTES;
	info->flags = FBINFO_VIRTFB;
	info->fbops = &lcd_ops;
	info->fbdefio = &lcd_defio;
	strscpy(info->fix.id, "ngage", sizeof(info->fix.id));
	info->fix.smem_start = __pa(picture);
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
		framebuffer_release(info);
	}
	return r;
}

static const struct of_device_id lcd_match[] = {
	{ .compatible = "nokia,ngage-lcd" },
	{ .compatible = "nokia,ngage-rh29-lcd" },
	{}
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
