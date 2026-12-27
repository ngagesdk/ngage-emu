// SPDX-License-Identifier: GPL-2.0
/*
 * The UEM, Nokia's power management chip, on the UPP_WD2's serial bus. Its
 * watchdog cannot be turned off: this feeds it for as long as timers run, and
 * the UPP_WD2's own, which restarts the phone some seconds after its last feed.
 * Restart is the UPP_WD2's own, power off a watchdog time of zero.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/spinlock.h>
#include <linux/timer.h>

#define BUS_BITS	0x00	/* frame length - 1 */
#define BUS_ADDRESS	0x02
#define BUS_DONE	BIT(10)
#define BUS_DATA	0x06

#define UEM_WATCHDOG	0x32	/* 8 bits only: a longer frame switches off */
#define WATCHDOG_TIME	0x20	/* about 36 s, as Symbian writes it */
#define FEED_EVERY	(3 * HZ)

#define ASIC_WATCHDOG	0x06	/* after the restart register */
#define ASIC_TIME	0x28	/* as Symbian writes it, every 2.9 s */
#define ASIC_LONGEST	0xFF	/* and before it switches off */

#define RESET_NOW	4
#define RESET_REASON	26	/* as Symbian; with an unknown one the phone goes off */

static void __iomem *bus, *reset, *reason;
static DEFINE_SPINLOCK(bus_lock);

static void uem_write8(u8 address, u8 value)
{
	unsigned long flags;
	u16 v;

	spin_lock_irqsave(&bus_lock, flags);
	writew(7, bus + BUS_BITS);
	writew(address, bus + BUS_ADDRESS);
	writew(value, bus + BUS_DATA);
	if (readw_poll_timeout_atomic(bus + BUS_ADDRESS, v, v & BUS_DONE, 1, 1000))
		pr_err_ratelimited("uem: write to %02x does not end\n", address);
	spin_unlock_irqrestore(&bus_lock, flags);
}

static void feed(struct timer_list *t)
{
	writew(ASIC_TIME, reset + ASIC_WATCHDOG);
	uem_write8(UEM_WATCHDOG, WATCHDOG_TIME);
	mod_timer(t, jiffies + FEED_EVERY);
}
static DEFINE_TIMER(feeder, feed);

static int uem_restart(struct sys_off_data *data)
{
	writeb(RESET_REASON, reason);
	writew(RESET_NOW, reset);
	mdelay(1000);
	return NOTIFY_DONE;
}

static int uem_power_off(struct sys_off_data *data)
{
	timer_delete(&feeder);
	writew(ASIC_LONGEST, reset + ASIC_WATCHDOG);
	uem_write8(UEM_WATCHDOG, 0);
	mdelay(1000);
	return NOTIFY_DONE;
}

static int uem_probe(struct platform_device *pdev)
{
	bus = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(bus))
		return PTR_ERR(bus);
	reset = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(reset))
		return PTR_ERR(reset);
	reason = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(reason))
		return PTR_ERR(reason);
	feed(&feeder);
	devm_register_sys_off_handler(&pdev->dev, SYS_OFF_MODE_RESTART, SYS_OFF_PRIO_DEFAULT,
				      uem_restart, NULL);
	devm_register_sys_off_handler(&pdev->dev, SYS_OFF_MODE_POWER_OFF, SYS_OFF_PRIO_DEFAULT,
				      uem_power_off, NULL);
	return 0;
}

static const struct of_device_id uem_match[] = {
	{ .compatible = "nokia,uem" },
	{ }
};

static struct platform_driver uem_driver = {
	.driver = {
		.name = "uem",
		.of_match_table = uem_match,
		.suppress_bind_attrs = true,
	},
	.probe = uem_probe,
};
builtin_platform_driver(uem_driver);
