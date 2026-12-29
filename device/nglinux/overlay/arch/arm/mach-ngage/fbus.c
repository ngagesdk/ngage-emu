// SPDX-License-Identifier: GPL-2.0
/*
 * The FBUS service port as a serial port, at the rate the phone's own
 * software left. It sends two bytes at a time; a single one goes out with a
 * NUL after it, which a terminal ignores.
 */
#include <linux/console.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/serial_core.h>
#include <linux/tty_flip.h>

#define TX      0x00 /* first byte in bits 8-15 */
#define RX      0x02 /* bits 8-15 */
#define STATUS  0x04
#define TX_FREE BIT(8)

/* Interrupt group 1 */
#define DISABLE  0x00 /* write ones */
#define ENABLE   0x02 /* write ones */
#define RX_EVENT BIT(0)
#define TX_EVENT BIT(1)

struct fbus {
	struct uart_port port;
	void __iomem *groups;
	void __iomem *pending; /* write ones to clear */
};

static struct fbus fbus;

static void fbus_wait(struct uart_port *port)
{
	int i;

	for (i = 0; i < 1000000 && !(readw(port->membase + STATUS) & TX_FREE); i++)
		cpu_relax();
}

static void fbus_write(struct uart_port *port, const char *s, unsigned int n)
{
	bool cr = false;
	int held = -1;

	while (n) {
		u8 c = *s;

		if (c == '\n' && !cr) {
			c = '\r';
			cr = true;
		} else {
			cr = false;
			s++;
			n--;
		}
		if (held < 0) {
			held = c;
			continue;
		}
		fbus_wait(port);
		writew(held << 8 | c, port->membase + TX);
		held = -1;
	}
	if (held >= 0) {
		fbus_wait(port);
		writew(held << 8, port->membase + TX);
	}
}

static void fbus_send(struct uart_port *port)
{
	u8 b[2] = { 0, 0 };

	if (!(readw(port->membase + STATUS) & TX_FREE))
		return;
	if (uart_tx_stopped(port) || !uart_fifo_out(port, b, 2)) {
		writew(TX_EVENT, fbus.groups + DISABLE);
		return;
	}
	writew(b[0] << 8 | b[1], port->membase + TX);
	if (kfifo_len(&port->state->port.xmit_fifo) < WAKEUP_CHARS)
		uart_write_wakeup(port);
}

/*
 * The port holds one byte, and at 115200 baud the next is there after 87 us,
 * often before Linux gets to a new interrupt. So wait here for the rest of a
 * burst, up to a limit.
 */
static void fbus_receive(struct uart_port *port)
{
	int n, us;

	for (n = 0; n < 64; n++) {
		u8 c = readw(port->membase + RX) >> 8;

		port->icount.rx++;
		if (!uart_prepare_sysrq_char(port, c))
			uart_insert_char(port, 0, 0, c, TTY_NORMAL);
		for (us = 0; us < 120 && !(readw(fbus.pending) & RX_EVENT); us++)
			udelay(1);
		if (us == 120)
			break;
		writew(RX_EVENT, fbus.pending);
	}
	tty_flip_buffer_push(&port->state->port);
}

static irqreturn_t fbus_irq(int irq, void *data)
{
	struct uart_port *port = data;
	u16 on, events;

	uart_port_lock(port);
	on = readw(fbus.groups + ENABLE);
	events = readw(fbus.pending) & on;
	writew(events, fbus.pending);
	if (events & RX_EVENT)
		fbus_receive(port);
	if (events & TX_EVENT)
		fbus_send(port);
	uart_unlock_and_check_sysrq(port);
	return events ? IRQ_HANDLED : IRQ_NONE;
}

static unsigned int fbus_tx_empty(struct uart_port *port)
{
	return readw(port->membase + STATUS) & TX_FREE ? TIOCSER_TEMT : 0;
}

static void fbus_set_mctrl(struct uart_port *port, unsigned int mctrl)
{
}

static unsigned int fbus_get_mctrl(struct uart_port *port)
{
	return TIOCM_CAR | TIOCM_DSR | TIOCM_CTS;
}

static void fbus_stop_tx(struct uart_port *port)
{
	writew(TX_EVENT, fbus.groups + DISABLE);
}

static void fbus_start_tx(struct uart_port *port)
{
	if (readw(fbus.groups + ENABLE) & TX_EVENT)
		return;
	/* What the port is sending now, or the first pair here, ends in the event. */
	writew(TX_EVENT, fbus.pending);
	writew(TX_EVENT, fbus.groups + ENABLE);
	fbus_send(port);
}

static void fbus_stop_rx(struct uart_port *port)
{
	writew(RX_EVENT, fbus.groups + DISABLE);
}

static int fbus_startup(struct uart_port *port)
{
	int r = request_irq(port->irq, fbus_irq, 0, "fbus", port);

	if (r)
		return r;
	writew(RX_EVENT | TX_EVENT, fbus.pending);
	writew(RX_EVENT, fbus.groups + ENABLE);
	return 0;
}

static void fbus_shutdown(struct uart_port *port)
{
	writew(RX_EVENT | TX_EVENT, fbus.groups + DISABLE);
	free_irq(port->irq, port);
}

static void fbus_set_termios(struct uart_port *port, struct ktermios *new, const struct ktermios *old)
{
	unsigned long flags;

	/* 8N1 at a fixed rate */
	new->c_cflag &= ~(CSIZE | CSTOPB | PARENB | CRTSCTS | CMSPAR);
	new->c_cflag |= CS8;
	tty_termios_encode_baud_rate(new, 115200, 115200);
	uart_port_lock_irqsave(port, &flags);
	uart_update_timeout(port, new->c_cflag, 115200);
	uart_port_unlock_irqrestore(port, flags);
}

static const char *fbus_type(struct uart_port *port)
{
	return "FBUS";
}

static void fbus_config_port(struct uart_port *port, int flags)
{
	port->type = PORT_GENERIC;
}

static const struct uart_ops fbus_ops = {
	.tx_empty = fbus_tx_empty,
	.set_mctrl = fbus_set_mctrl,
	.get_mctrl = fbus_get_mctrl,
	.stop_tx = fbus_stop_tx,
	.start_tx = fbus_start_tx,
	.stop_rx = fbus_stop_rx,
	.startup = fbus_startup,
	.shutdown = fbus_shutdown,
	.set_termios = fbus_set_termios,
	.type = fbus_type,
	.config_port = fbus_config_port,
};

static void fbus_console_write(struct console *co, const char *s, unsigned int n)
{
	struct uart_port *port = &fbus.port;
	unsigned long flags;
	bool locked = true;

	if (oops_in_progress)
		locked = uart_port_trylock_irqsave(port, &flags);
	else
		uart_port_lock_irqsave(port, &flags);
	fbus_write(port, s, n);
	if (locked)
		uart_port_unlock_irqrestore(port, flags);
}

static int fbus_console_setup(struct console *co, char *options)
{
	return fbus.port.membase ? 0 : -ENODEV;
}

static struct uart_driver fbus_driver;

static struct console fbus_console = {
	.name = "ttyNG",
	.write = fbus_console_write,
	.device = uart_console_device,
	.setup = fbus_console_setup,
	.flags = CON_PRINTBUFFER,
	.index = -1,
	.data = &fbus_driver,
};

static struct uart_driver fbus_driver = {
	.owner = THIS_MODULE,
	.driver_name = "fbus",
	.dev_name = "ttyNG",
	.nr = 1,
	.cons = &fbus_console,
};

static void fbus_early_write(struct console *co, const char *s, unsigned int n)
{
	struct earlycon_device *dev = co->data;

	fbus_write(&dev->port, s, n);
}

static int __init fbus_early_setup(struct earlycon_device *dev, const char *options)
{
	if (!dev->port.membase)
		return -ENODEV;
	dev->con->write = fbus_early_write;
	return 0;
}
OF_EARLYCON_DECLARE(fbus, "nokia,upp-wd2-fbus", fbus_early_setup);

static int fbus_probe(struct platform_device *pdev)
{
	struct uart_port *port = &fbus.port;
	struct resource *res;
	int r;

	port->membase = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(port->membase))
		return PTR_ERR(port->membase);
	fbus.groups = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(fbus.groups))
		return PTR_ERR(fbus.groups);
	fbus.pending = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(fbus.pending))
		return PTR_ERR(fbus.pending);
	port->irq = platform_get_irq(pdev, 0);
	if ((int)port->irq < 0)
		return port->irq;
	writew(0xffff, fbus.groups + DISABLE);

	port->mapbase = res->start;
	port->iotype = UPIO_MEM;
	port->uartclk = 115200 * 16;
	port->fifosize = 2;
	port->flags = UPF_BOOT_AUTOCONF;
	port->ops = &fbus_ops;
	port->dev = &pdev->dev;
	spin_lock_init(&port->lock);

	r = uart_register_driver(&fbus_driver);
	if (r)
		return r;
	return uart_add_one_port(&fbus_driver, port);
}

static const struct of_device_id fbus_match[] = {
	{ .compatible = "nokia,upp-wd2-fbus" },
	{}
};

static struct platform_driver fbus_platform = {
	.driver = {
		.name = "fbus",
		.of_match_table = fbus_match,
		.suppress_bind_attrs = true,
	},
	.probe = fbus_probe,
};
builtin_platform_driver(fbus_platform);
