/*
 * Heterogeneous Digital Satellite Reference Platform (space-ref)
 *
 * ARM64 (OBC / flight-computer domain) + RISC-V 64 (payload / companion domain)
 * running concurrently inside a single multi-target QEMU process.
 *
 * Architecture-specific blocks (GICv3, Secure RAM, ACLINT, PLIC) are private
 * to each CPU domain; BootROM, NOR flashes, DRAM, and standard SoC peripherals
 * (4x PL011, 4x NS16550A, SBSA GWDT, VirtIO-MMIO, Goldfish RTC, MHU) reside on
 * the shared system bus and are visible 1:1 to both ARM64 and RISC-V 64.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_SPACE_SPACE_REF_H
#define HW_SPACE_SPACE_REF_H

#include "exec/hwaddr.h"
#include "hw/block/flash.h"
#include "hw/core/boards.h"
#include "hw/cpu/cluster.h"
#include "system/memory.h"
#include "target/arm/cpu-qom.h"
#include "qom/object.h"

#define TYPE_SPACE_REF_MACHINE MACHINE_TYPE_NAME("space-ref")
OBJECT_DECLARE_SIMPLE_TYPE(SpaceRefMachineState, SPACE_REF_MACHINE)

#define SPACE_REF_ARM_CLUSTER_ID            0
#define SPACE_REF_RISCV_CLUSTER_ID          1
#define SPACE_REF_ARM_CPUS                  8
#define SPACE_REF_RISCV_CPUS                4
#define SPACE_REF_TOTAL_CPUS                (SPACE_REF_ARM_CPUS + \
                                             SPACE_REF_RISCV_CPUS)
#define SPACE_REF_RISCV_HARTID_BASE         0

#define SPACE_REF_ARM_NUM_IRQS              96
#define SPACE_REF_RISCV_PLIC_SOURCES        32
#define SPACE_REF_PL011_COUNT               4
#define SPACE_REF_NS16550_COUNT             4
#define SPACE_REF_VIRTIO_COUNT              4
#define SPACE_REF_FLASH_SECTOR_SIZE         (256 * KiB)
#define SPACE_REF_RISCV_BOOTROM_OFFSET      0x1000ULL
#define SPACE_REF_RISCV_SHARED_FLASH_OFFSET (32 * MiB)

/* SiFive PLIC register layout */
#define SPACE_REF_PLIC_NUM_PRIORITIES       7
#define SPACE_REF_PLIC_PRIORITY_BASE        0x000000
#define SPACE_REF_PLIC_PENDING_BASE         0x001000
#define SPACE_REF_PLIC_ENABLE_BASE          0x002000
#define SPACE_REF_PLIC_ENABLE_STRIDE        0x80
#define SPACE_REF_PLIC_CONTEXT_BASE         0x200000
#define SPACE_REF_PLIC_CONTEXT_STRIDE       0x1000

enum {
    SPACE_REF_BOOTROM,
    SPACE_REF_RISCV_CLINT,
    SPACE_REF_ARM_GIC_DIST,
    SPACE_REF_ARM_GIC_REDIST,
    SPACE_REF_PL011,
    SPACE_REF_WDT_REFRESH,
    SPACE_REF_WDT_CONTROL,
    SPACE_REF_VIRTIO,
    SPACE_REF_RTC,
    SPACE_REF_MHU,
    SPACE_REF_RISCV_PLIC,
    SPACE_REF_ARM_SECURE_MEM,
    SPACE_REF_NS16550,
    SPACE_REF_FLASH0,
    SPACE_REF_FLASH1,
    SPACE_REF_DRAM,
};

/*
 * Unified IRQ numbers for shared peripherals:
 *   - ARM64 GICv3: SPI number (INTID = irq + 32)
 *   - RISC-V 64 PLIC: interrupt source ID (1-based)
 */
enum {
    SPACE_REF_IRQ_PL011   = 1,  /* 1..4  (4x ARM PL011) */
    SPACE_REF_IRQ_NS16550 = 5,  /* 5..8  (4x NS16550A) */
    SPACE_REF_IRQ_RTC     = 9,
    SPACE_REF_IRQ_WDT     = 10,
    SPACE_REF_IRQ_MHU     = 11,
    SPACE_REF_IRQ_VIRTIO  = 16, /* 16..19 */
};

struct SpaceRefMachineState {
    MachineState parent_obj;

    /* CPU clusters and processors */
    CPUClusterState arm_cluster;
    CPUClusterState riscv_cluster;
    ARMCPU *arm_cpus[SPACE_REF_ARM_CPUS];
    DeviceState *riscv_harts;

    /* Per-domain address views (shared system_memory + arch-private overlay) */
    MemoryRegion arm_memory;
    MemoryRegion arm_sysmem_alias;
    MemoryRegion arm_secure_memory;
    MemoryRegion arm_secure_ns_alias;
    MemoryRegion arm_secure_ram;
    MemoryRegion riscv_memory;
    MemoryRegion riscv_sysmem_alias;

    /* Shared BootROM and shared NOR Flash devices */
    MemoryRegion bootrom;
    PFlashCFI01 *flash0;
    PFlashCFI01 *flash1;

    /* Architecture-private interrupt controllers */
    DeviceState *gic;
    DeviceState *plic;

    const MemMapEntry *memmap;

    /* Hardware configuration properties */
    char *arm_cpu_type;
    char *riscv_cpu_type;
    uint64_t riscv_resetvec;
    bool virt;
    bool secure;
};

#endif /* HW_SPACE_SPACE_REF_H */
