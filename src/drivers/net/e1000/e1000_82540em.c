// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Intel 82540EM: карта по умолчанию в VirtualBox и QEMU.
 * Линк поднимает сама, так что весь драйвер это номер карты. Вот ради этого
 * абстракции и нужны.
 */
#include "e1000.h"

static const struct e1000_chip chip = {0};

static const struct pci_device_id ids[] = {
    {PCI_DEVICE(0x8086, 0x100E), .data = &chip},
    {0},
};

static struct pci_driver e1000_82540em = {
    .name = "e1000",
    .ids = ids,
    .probe = e1000_probe,
};
pci_driver_register(e1000_82540em);
