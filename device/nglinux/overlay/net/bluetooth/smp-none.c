// SPDX-License-Identifier: GPL-2.0-only
/*
 * In place of smp.c, whose pairing is for Bluetooth Low Energy: the N-Gage's module
 * is from before that, and the module itself has the keys of ordinary Bluetooth.
 * With smp.c go the kernel's elliptic curves, hashes and random numbers (tools/edit.py).
 */
#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>

#include "smp.h"

int smp_cancel_and_remove_pairing(struct hci_dev *hdev, bdaddr_t *bdaddr, u8 addr_type)
{
	return -ENOENT;
}

/* Only asked for connections of Low Energy, which cannot be */
bool smp_sufficient_security(struct hci_conn *hcon, u8 sec_level, enum smp_key_pref key_pref)
{
	return false;
}

int smp_conn_security(struct hci_conn *hcon, __u8 sec_level)
{
	return 0;
}

int smp_user_confirm_reply(struct hci_conn *conn, u16 mgmt_op, __le32 passkey)
{
	return -ENOTCONN;
}

bool smp_irk_matches(struct hci_dev *hdev, const u8 irk[16], const bdaddr_t *bdaddr)
{
	return false;
}

int smp_generate_rpa(struct hci_dev *hdev, const u8 irk[16], bdaddr_t *rpa)
{
	return -EOPNOTSUPP;
}

int smp_generate_oob(struct hci_dev *hdev, u8 hash[16], u8 rand[16])
{
	return -EOPNOTSUPP;
}

int smp_force_bredr(struct hci_dev *hdev, bool enable)
{
	return -EOPNOTSUPP;
}

int smp_register(struct hci_dev *hdev)
{
	return 0;
}

void smp_unregister(struct hci_dev *hdev)
{
}
