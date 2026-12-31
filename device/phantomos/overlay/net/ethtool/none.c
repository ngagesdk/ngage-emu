// SPDX-License-Identifier: GPL-2.0-only
/* In place of ioctl.c and common.c: there is no Ethernet (tools/edit.py). */
#include <linux/ethtool.h>
#include <linux/netdevice.h>

#include "common.h"

int dev_ethtool(struct net *net, struct ifreq *ifr, void __user *useraddr)
{
	return -EOPNOTSUPP;
}

int ethtool_get_phc_vclocks(struct net_device *dev, int **vclock_index)
{
	return 0;
}

int ethtool_op_get_ts_info(struct net_device *dev, struct kernel_ethtool_ts_info *eti)
{
	return -EOPNOTSUPP;
}

int ethtool_check_ops(const struct ethtool_ops *ops)
{
	return 0;
}

int __ethtool_get_link_ksettings(struct net_device *dev, struct ethtool_link_ksettings *link_ksettings)
{
	return -EOPNOTSUPP;
}
