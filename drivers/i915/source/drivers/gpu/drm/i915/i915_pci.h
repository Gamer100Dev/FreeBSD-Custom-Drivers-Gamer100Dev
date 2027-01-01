/* SPDX-License-Identifier: MIT */
/*
 * Copyright © 2021 Intel Corporation
 */

#ifndef __I915_PCI_H__
#define __I915_PCI_H__

#include <linux/types.h>

struct pci_dev;
struct device;
int i915_bus_unregister(void);
int i915_dma_limit(struct device *, uint64_t, bool);

int i915_pci_register_driver(void);
void i915_pci_unregister_driver(void);

bool i915_pci_resource_valid(struct pci_dev *pdev, int bar);

#endif /* __I915_PCI_H__ */
