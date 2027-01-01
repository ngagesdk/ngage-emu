// SPDX-License-Identifier: GPL-2.0
/*
 * The memory card's controller of the UPP_WD2: one data line, blocks of 512
 * bytes through DMA channel 5, which the phone's own software leaves free. The
 * steps, their order and the waits are those of Symbian's driver, as
 * device/ngbench/tests/mmcbench.c did them on a phone (docs/HARDWARE.md,
 * "Memory card"). The card's power stays as it was found, on.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mmc/host.h>
#include <linux/mmc/mmc.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/scatterlist.h>
#include <linux/workqueue.h>

/* mmc_claim_host(): only the MMC core's own drivers have it otherwise */
#include "../../../drivers/mmc/core/core.h"
#include "notes.h"

#define CONTROL       0x04
#define START         BIT(0)
#define ABORT         BIT(1)
#define KIND(k)       ((k) << 2)
#define NO_CRC        BIT(6)
#define LENGTH        0x08
#define STATUS        0x18
#define CRC_WRONG     BIT(1)
#define DATA_BUSY     BIT(2)
#define COMMAND_BUSY  BIT(3)
#define NO_ANSWER     BIT(6)
#define ANSWER        BIT(8)
#define COMMAND_WRONG BIT(9)
#define DATA_WRONG    (BIT(0) | BIT(5) | BIT(7) | BIT(10))
#define COMMAND       0x1c
#define ARGUMENT      0x20 /* reads as the answer */
#define DATA          0x24

/* Kinds of command */
#define NOTHING     0
#define R1          1
#define R3          2
#define R2          3
#define R1B         4
#define WRITE_BLOCK 5 /* + 1: the next block, + 2: the last one, then CMD12 */
#define READ_BLOCK  8 /* the same */

#define CLOCK_SET      0x00
#define CLOCK_CLEAR    0x04
#define CLOCK_BITS     0x780 /* bit 10 has to stay set */
#define CLOCK_DATA     0x480 /* 26 MHz / 3 */
#define CLOCK_IDENTIFY 0x580 /* 26 MHz / 144 */

#define DMA_SET     0x04 /* four bits a channel */
#define DMA_CLEAR   0x08
#define DMA_CHANNEL 5

/* Of an answer: the card does not do it */
#define REFUSED (R1_OUT_OF_RANGE | R1_ADDRESS_ERROR | R1_BLOCK_LEN_ERROR | \
                 R1_WP_VIOLATION | R1_ILLEGAL_COMMAND | R1_ERROR)

#define BLOCK  512
#define BLOCKS 8 /* in one transfer */

struct card {
	struct device *dev;
	struct mmc_host *mmc;
	struct mmc_request *mrq;
	struct work_struct work;
	void __iomem *regs, *clock, *dma, *dma_config;
	phys_addr_t port;
	u8 *buffer;
	dma_addr_t buffer_dma;
	void __iomem *pins;
	struct delayed_work late; /* the audio DSP keeps the card too long */
	struct mutex turn;
	spinlock_t lock;
	bool lent;
	u32 ocr, rca; /* as the card was started with */
};

static struct card *the_card;

/* Each write to the controller after a pause, as the phone's driver has it */
static void card_put(struct card *c, u32 reg, u32 v)
{
	udelay(8);
	writel(v, c->regs + reg);
}

static int card_wait(struct card *c, u32 mask, u32 want, u32 *status, u32 us)
{
	return readl_poll_timeout(c->regs + STATUS, *status,
	                          (*status & mask) == want || (*status & NO_ANSWER), 20, us);
}

static void card_start(struct card *c, u32 kind)
{
	u32 v;

	card_put(c, CONTROL, KIND(kind) | (kind == R3 ? NO_CRC : 0) | START);
	readl_poll_timeout_atomic(c->regs + CONTROL, v, !(v & START), 0, 100);
}

static void card_done(struct card *c)
{
	card_put(c, CONTROL, 0);
	readl(c->regs + DATA);
	if (readl(c->regs + STATUS) & (COMMAND_BUSY | DATA_BUSY))
		card_put(c, CONTROL, ABORT);
}

static int card_answer(struct card *c, struct mmc_command *cmd, u32 kind)
{
	int i, n = kind == R2 ? 4 : 1;
	u32 s;

	if (kind == NOTHING)
		return card_wait(c, COMMAND_BUSY, 0, &s, 20000);
	for (i = 0; i < n; i++) {
		if (card_wait(c, ANSWER, ANSWER, &s, 20000) || (s & NO_ANSWER))
			return -ETIMEDOUT;
		cmd->resp[i] = readl(c->regs + ARGUMENT);
	}
	if ((s & (CRC_WRONG | COMMAND_WRONG)) && kind != R3)
		return -EILSEQ;
	if (kind == R1B && card_wait(c, COMMAND_BUSY | DATA_BUSY, 0, &s, 1000000))
		return -ETIMEDOUT;
	return 0;
}

/* Channel 5 for one block, at the card's pace. +04 first: it takes no other
 * setting before. */
static void card_dma(struct card *c, dma_addr_t at, bool write)
{
	writel(15 << 4 * DMA_CHANNEL, c->dma_config + DMA_CLEAR);
	writel(2 << 4 * DMA_CHANNEL, c->dma_config + DMA_SET);
	writel(1, c->dma + 0x04);
	writel(0, c->dma + 0x08);
	writel(write ? at : c->port, c->dma + 0x14);
	writel(write ? 4 : 0, c->dma + 0x18);
	writel(write ? 0x20 : 8, c->dma + 0x1c);
	writel(write ? c->port : at, c->dma + 0x20);
	writel(write ? 0 : 4, c->dma + 0x24);
	writel(write ? 8 : 0x20, c->dma + 0x28);
	writel(0, c->dma + 0x10);
	writel(BLOCK - 1, c->dma + 0x2c);
}

static int card_data(struct card *c, struct mmc_request *mrq)
{
	struct mmc_data *data = mrq->data;
	bool write = data->flags & MMC_DATA_WRITE;
	u32 kind = write ? WRITE_BLOCK : READ_BLOCK, s, v;
	int i, r;

	if (write)
		sg_copy_to_buffer(data->sg, data->sg_len, c->buffer, data->blocks * BLOCK);
	for (i = 0; i < data->blocks; i++) {
		bool last = i && i == data->blocks - 1;

		card_dma(c, c->buffer_dma + i * BLOCK, write);
		wmb();
		if (!i) {
			card_put(c, COMMAND, mrq->cmd->opcode);
			card_put(c, ARGUMENT, mrq->cmd->arg);
			card_put(c, LENGTH, BLOCK);
		} else if (last) {
			card_put(c, COMMAND, MMC_STOP_TRANSMISSION);
			card_put(c, ARGUMENT, 0);
			card_put(c, LENGTH, BLOCK);
		}
		card_start(c, kind + (last ? 2 : i ? 1
		                                   : 0));
		writel(2, c->dma + 0x08); /* go */
		if (!i) {
			r = card_answer(c, mrq->cmd, R1);
			if (r) {
				mrq->cmd->error = r;
				goto out;
			}
			if (mrq->cmd->resp[0] & REFUSED) {
				r = -EIO;
				goto out;
			}
		}
		r = readl_poll_timeout(c->dma + 0x08, v, !v, 50, 300000);
		if (!r)
			r = readl_poll_timeout(c->regs + STATUS, s, !(s & DATA_BUSY), 50, 1000000);
		if (r)
			goto out;
		if (s & DATA_WRONG) {
			r = -EILSEQ;
			goto out;
		}
		writel(0, c->dma + 0x08);
		data->bytes_xfered += BLOCK;
	}
	if (data->blocks > 1 && mrq->stop)
		mrq->stop->error = card_answer(c, mrq->stop, R1);
	if (!write)
		sg_copy_from_buffer(data->sg, data->sg_len, c->buffer, data->blocks * BLOCK);
	r = 0;
out:
	if (r && !write) /* none of it is in the pages; blocks that are counted would be taken as good */
		data->bytes_xfered = 0;
	writel(0, c->dma + 0x08);
	writel(0, c->dma + 0x04);
	card_done(c);
	return r;
}

static int card_command(struct card *c, struct mmc_command *cmd)
{
	u32 kind;
	int r;

	switch (mmc_resp_type(cmd)) {
	case MMC_RSP_NONE:
		kind = NOTHING;
		break;
	case MMC_RSP_R2:
		kind = R2;
		break;
	case MMC_RSP_R3:
		kind = R3;
		break;
	case MMC_RSP_R1B:
		kind = R1B;
		break;
	default:
		kind = R1;
	}
	card_put(c, COMMAND, cmd->opcode);
	card_put(c, ARGUMENT, cmd->arg);
	card_put(c, LENGTH, 0);
	card_start(c, kind);
	r = card_answer(c, cmd, kind);
	card_done(c);
	return r;
}

static void card_work(struct work_struct *work)
{
	struct card *c = container_of(work, struct card, work);
	struct mmc_request *mrq = c->mrq;

	if (mrq->data) {
		mrq->data->error = card_data(c, mrq);
		/* What broke off has to be ended on the card's side. */
		if (mrq->data->error && !mrq->cmd->error && mrq->stop)
			mrq->stop->error = card_command(c, mrq->stop);
	} else {
		mrq->cmd->error = card_command(c, mrq->cmd);
	}
	c->mrq = NULL;
	mmc_request_done(c->mmc, mrq);
}

#define LATEST (4 * HZ)

static void card_request(struct mmc_host *mmc, struct mmc_request *mrq)
{
	struct card *c = mmc_priv(mmc);
	unsigned long flags;
	bool lent;

	if (mrq->data && mrq->data->blksz != BLOCK) {
		mrq->cmd->error = -EINVAL;
		mmc_request_done(mmc, mrq);
		return;
	}
	if (mrq->cmd->opcode == MMC_SEND_OP_COND && mrq->cmd->arg)
		c->ocr = mrq->cmd->arg;
	else if (mrq->cmd->opcode == MMC_SET_RELATIVE_ADDR)
		c->rca = mrq->cmd->arg;
	spin_lock_irqsave(&c->lock, flags);
	c->mrq = mrq;
	lent = c->lent;
	if (!lent)
		schedule_work(&c->work);
	spin_unlock_irqrestore(&c->lock, flags);
	if (lent) {
		schedule_delayed_work(&c->late, LATEST);
		ngage_adsp_wants_card(true);
	}
}

static void card_set_ios(struct mmc_host *mmc, struct mmc_ios *ios)
{
	struct card *c = mmc_priv(mmc);
	u32 bits = ios->clock >= mmc->f_max ? CLOCK_DATA : CLOCK_IDENTIFY;

	if (!ios->clock)
		return;
	writel(CLOCK_BITS & ~bits, c->clock + CLOCK_CLEAR);
	writel(bits, c->clock + CLOCK_SET);
	mmc->actual_clock = bits == CLOCK_DATA ? mmc->f_max : mmc->f_min;
}

static const struct mmc_host_ops card_ops = {
	.request = card_request,
	.set_ios = card_set_ios,
};

/* The card's supply on the NEM-4, GENIO 12, and 15 for the audio DSP's side. The
 * QD's pins are not known. */
#define PINS        0x0c150200
#define PINS_SET    0x02 /* write ones */
#define PINS_CLEAR  0x04 /* the same */
#define PINS_OUTPUT 0x0e
#define CARD_SUPPLY BIT(12)
#define DSP_SUPPLY  BIT(15)

static int card_tell(struct card *c, u32 opcode, u32 arg, unsigned int flags, u32 *answer)
{
	struct mmc_command cmd = { .opcode = opcode, .arg = arg, .flags = flags };
	int r = card_command(c, &cmd);

	if (answer)
		*answer = cmd.resp[0];
	return r;
}

/* After the audio DSP the card starts anew, to where the kernel knows it: with the
 * same number and selected. Nothing else was ever set [no fast modes, one line]. */
static int card_again(struct card *c)
{
	struct mmc_ios slow = { .clock = c->mmc->f_min }, fast = { .clock = c->mmc->f_max };
	u32 ready = 0;
	int i, r;

	card_set_ios(c->mmc, &slow);
	for (i = 0; i < 100; i++) {
		if (!(i % 10))
			card_tell(c, MMC_GO_IDLE_STATE, 0, MMC_RSP_NONE, NULL);
		r = card_tell(c, MMC_SEND_OP_COND, c->ocr, MMC_RSP_R3, &ready);
		if (!r && ready & MMC_CARD_BUSY)
			break;
		usleep_range(10000, 12000);
	}
	if (i == 100)
		return -ETIMEDOUT;
	r = card_tell(c, MMC_ALL_SEND_CID, 0, MMC_RSP_R2, NULL);
	if (!r)
		r = card_tell(c, MMC_SET_RELATIVE_ADDR, c->rca, MMC_RSP_R1, NULL);
	if (!r)
		r = card_tell(c, MMC_SELECT_CARD, c->rca, MMC_RSP_R1, NULL);
	card_set_ios(c->mmc, &fast);
	if (!r)
		r = card_tell(c, MMC_SET_BLOCKLEN, BLOCK, MMC_RSP_R1, NULL);
	return r;
}

/* Lends the card to the audio DSP, or takes it back; as Symbian does it */
int ngage_card_lend(bool lend)
{
	struct card *c = the_card;
	int i, r = 0;

	if (!c || !c->pins)
		return -ENODEV;
	mutex_lock(&c->turn);
	if (lend == c->lent)
		goto out;
	if (lend) {
		if (!c->mmc->card) {
			r = -ENOMEDIUM;
			goto out;
		}
		mmc_claim_host(c->mmc); /* until what it does now is done */
		spin_lock_irq(&c->lock);
		c->lent = true;
		spin_unlock_irq(&c->lock);
		mmc_release_host(c->mmc);
		writew(DSP_SUPPLY, c->pins + PINS_SET);
		writew(CARD_SUPPLY, c->pins + PINS_CLEAR);
		ngage_uem_adsp(true, true);
		goto out;
	}
	for (i = 0; i < 3; i++) {
		writew(CARD_SUPPLY | DSP_SUPPLY, c->pins + PINS_CLEAR);
		ngage_uem_adsp(true, false);
		usleep_range(10000, 12000);
		writew(CARD_SUPPLY, c->pins + PINS_SET);
		usleep_range(10000, 12000);
		r = card_again(c);
		if (!r)
			break;
		dev_warn(c->dev, "the card does not start again: %d\n", r);
	}
	ngage_adsp_wants_card(false);
	spin_lock_irq(&c->lock);
	c->lent = false;
	if (c->mrq)
		schedule_work(&c->work);
	spin_unlock_irq(&c->lock);
out:
	mutex_unlock(&c->turn);
	return r;
}

static void card_late(struct work_struct *work)
{
	struct card *c = container_of(to_delayed_work(work), struct card, late);

	if (READ_ONCE(c->lent) && READ_ONCE(c->mrq)) {
		dev_warn(c->dev, "the audio DSP had the card too long\n");
		ngage_card_lend(false);
	}
}

static int card_probe(struct platform_device *pdev)
{
	struct mmc_host *mmc;
	struct resource *res;
	struct card *c;
	void __iomem *pins;

	mmc = devm_mmc_alloc_host(&pdev->dev, sizeof(*c));
	if (!mmc)
		return -ENOMEM;
	c = mmc_priv(mmc);
	c->mmc = mmc;
	c->dev = &pdev->dev;
	c->regs = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(c->regs))
		return PTR_ERR(c->regs);
	c->port = 0x10000000 | (res->start & 0xffffff) | DATA; /* as the DMA controller sees it */
	c->clock = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(c->clock))
		return PTR_ERR(c->clock);
	c->dma = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(c->dma))
		return PTR_ERR(c->dma);
	c->dma_config = devm_platform_ioremap_resource(pdev, 3);
	if (IS_ERR(c->dma_config))
		return PTR_ERR(c->dma_config);
	c->buffer = dmam_alloc_coherent(&pdev->dev, BLOCKS * BLOCK, &c->buffer_dma, GFP_KERNEL);
	if (!c->buffer)
		return -ENOMEM;
	INIT_WORK(&c->work, card_work);
	INIT_DELAYED_WORK(&c->late, card_late);
	mutex_init(&c->turn);
	spin_lock_init(&c->lock);

	/* Symbian leaves it on, but a start without Symbian does not */
	if (!ngage_qd()) {
		pins = ioremap(PINS, 0x10);
		if (!pins)
			return -ENOMEM;
		writew(readw(pins + PINS_OUTPUT) | CARD_SUPPLY | DSP_SUPPLY, pins + PINS_OUTPUT);
		writew(DSP_SUPPLY, pins + PINS_CLEAR);
		writew(CARD_SUPPLY, pins + PINS_SET);
		c->pins = pins;
		usleep_range(10000, 20000);
	}

	mmc->ops = &card_ops;
	mmc->f_min = 26000000 / 144;
	mmc->f_max = 26000000 / 3;
	mmc->ocr_avail = MMC_VDD_27_28 | MMC_VDD_28_29 | MMC_VDD_29_30 | MMC_VDD_30_31;
	mmc->caps = MMC_CAP_NONREMOVABLE; /* it is under the battery */
	mmc->caps2 = MMC_CAP2_NO_SDIO | MMC_CAP2_NO_SD;
	mmc->max_blk_size = BLOCK;
	mmc->max_blk_count = BLOCKS;
	mmc->max_req_size = BLOCKS * BLOCK;
	mmc->max_seg_size = BLOCKS * BLOCK;
	mmc->max_segs = BLOCKS;
	the_card = c;
	return mmc_add_host(mmc);
}

static const struct of_device_id card_match[] = {
	{ .compatible = "nokia,upp-wd2-mmc" },
	{}
};

static struct platform_driver card_driver = {
	.driver = {
		.name = "ngage-mmc",
		.of_match_table = card_match,
		.suppress_bind_attrs = true,
	},
	.probe = card_probe,
};

/* After ENOS, which switches the card off and on when it starts (enos.c) */
static int __init card_init(void)
{
	return platform_driver_register(&card_driver);
}
late_initcall_sync(card_init);
