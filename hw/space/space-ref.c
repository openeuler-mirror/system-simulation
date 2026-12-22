/*
 * Heterogeneous Digital Satellite Reference Platform (space-ref)
 *
 * Implements a dual-domain heterogeneous machine combining:
 *   - Shared SoC bus (get_system_memory()): shared BootROM, shared
 *     pflash0/pflash1, unified DRAM (-m), 4x PL011 UARTs, 4x NS16550A UARTs,
 *     SBSA GWDT, 4x VirtIO-MMIO, Goldfish RTC, ARM SSE MHU
 *   - ARM64 private overlay: GICv3 (with Security/Virtualization extensions),
 *     Secure RAM (when EL3/secure is enabled)
 *   - RISC-V 64 private overlay: ACLINT (SWI + MTIMER), SiFive PLIC
 *
 * Direct Linux kernel boot (-kernel/-initrd/-append/-dtb/-bios) is not
 * supported; software images are loaded via -device loader or boot media
 * (single shared pflash0, independent pflash0/pflash1, virtio-blk).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/base-arch-defs.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "qobject/qlist.h"
#include "hw/arm/bsa.h"
#include "hw/block/flash.h"
#include "hw/char/pl011.h"
#include "hw/char/serial-mm.h"
#include "hw/core/boards.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/split-irq.h"
#include "hw/core/sysbus.h"
#include "hw/intc/arm_gicv3.h"
#include "hw/intc/arm_gicv3_common.h"
#include "hw/intc/riscv_aclint.h"
#include "hw/intc/sifive_plic.h"
#include "hw/misc/armsse-mhu.h"
#include "hw/rtc/goldfish_rtc.h"
#include "hw/watchdog/sbsa_gwdt.h"
#include "hw/space/space-ref.h"
#include "target/arm/cpu-qom.h"
#include "target/arm/gtimer.h"
#include "qom/object_interfaces.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/reset.h"
#include "system/system.h"
#include "system/tcg.h"

#define SPACE_REF_DEFAULT_ARM_CPU       ARM_CPU_TYPE_NAME("cortex-a53")
#define SPACE_REF_DEFAULT_RISCV_CPU     "rv64-riscv-cpu"
#define SPACE_REF_ARM_TIMER_FREQ_HZ     62500000ULL
#define SPACE_REF_PSCI_CONDUIT_DISABLED 0
#define SPACE_REF_PSCI_CONDUIT_SMC      1
#define SPACE_REF_PSCI_CONDUIT_HVC      2

#define SPACE_REF_ACLINT_MTIMER_OFF   0x00004000ULL
#define SPACE_REF_ACLINT_MTIMER_SIZE  0x00008000ULL

static const MemMapEntry space_ref_memmap[] = {
    /* Shared BootROM (+0x0000: ARM64 reset, +0x1000: RISC-V 64 reset) */
    [SPACE_REF_BOOTROM]        = { 0x00000000, 0x00010000 }, /* 64 KiB */

    /* Architecture-private interrupt controllers */
    [SPACE_REF_RISCV_CLINT]    = { 0x02000000, 0x00010000 }, /* RISC-V */
    [SPACE_REF_ARM_GIC_DIST]   = { 0x08000000, 0x00010000 }, /* ARM64 */
    [SPACE_REF_ARM_GIC_REDIST] = { 0x080a0000, 0x00100000 }, /* 8x128 KiB */

    /* Shared 1:1 SoC peripherals (on shared system_memory bus) */
    [SPACE_REF_PL011]          = { 0x09000000, 0x00001000 }, /* 4x PL011 */
    [SPACE_REF_WDT_REFRESH]    = { 0x09010000, 0x00001000 }, /* SBSA GWDT */
    [SPACE_REF_WDT_CONTROL]    = { 0x09011000, 0x00001000 }, /* SBSA GWDT */
    [SPACE_REF_VIRTIO]         = { 0x0a000000, 0x00000200 }, /* 4x VirtIO */
    [SPACE_REF_RTC]            = { 0x0b000000, 0x00001000 }, /* Goldfish */
    [SPACE_REF_MHU]            = { 0x0b010000, 0x00001000 }, /* SSE MHU */

    /* RISC-V 64 private external interrupt controller */
    [SPACE_REF_RISCV_PLIC]     = { 0x0c000000, 0x00600000 }, /* RISC-V */

    /* ARM64 Secure-only RAM (visible only in Secure world when EL3 is on) */
    [SPACE_REF_ARM_SECURE_MEM] = { 0x0e000000, 0x01000000 }, /* 16 MiB */

    /* Shared NS16550A UARTs (4x 4 KiB pages) and shared NOR flashes */
    [SPACE_REF_NS16550]        = { 0x10000000, 0x00001000 }, /* 4x 16550A */
    [SPACE_REF_FLASH0]         = { 0x20000000, 0x04000000 }, /* 64 MiB */
    [SPACE_REF_FLASH1]         = { 0x24000000, 0x02000000 }, /* 32 MiB */

    /* Shared unified DRAM (size controlled by -m, default 1 GiB) */
    [SPACE_REF_DRAM]           = { 0x40000000, 0x00000000 }, /* Unified */
};

static void space_ref_arm_cpu_reset(void *opaque)
{
    cpu_reset(CPU(opaque));
}

static qemu_irq space_ref_split_irq(SpaceRefMachineState *s, int irq)
{
    DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);

    qdev_prop_set_uint32(split, "num-lines", 2);
    qdev_realize_and_unref(split, NULL, &error_fatal);
    qdev_connect_gpio_out(split, 0, qdev_get_gpio_in(s->gic, irq));
    qdev_connect_gpio_out(split, 1, qdev_get_gpio_in(s->plic, irq));
    return qdev_get_gpio_in(split, 0);
}

static PFlashCFI01 *space_ref_flash_create(SpaceRefMachineState *s,
                                           const char *name,
                                           const char *alias_prop_name)
{
    DeviceState *dev = qdev_new(TYPE_PFLASH_CFI01);

    qdev_prop_set_uint64(dev, "sector-length", SPACE_REF_FLASH_SECTOR_SIZE);
    qdev_prop_set_uint8(dev, "width", 4);
    qdev_prop_set_uint8(dev, "device-width", 2);
    qdev_prop_set_bit(dev, "big-endian", false);
    qdev_prop_set_uint16(dev, "id0", 0x89);
    qdev_prop_set_uint16(dev, "id1", 0x18);
    qdev_prop_set_uint16(dev, "id2", 0x00);
    qdev_prop_set_uint16(dev, "id3", 0x00);
    qdev_prop_set_string(dev, "name", name);
    object_property_add_child(OBJECT(s), name, OBJECT(dev));
    object_property_add_alias(OBJECT(s), alias_prop_name,
                              OBJECT(dev), "drive");
    return PFLASH_CFI01(dev);
}

static bool space_ref_flash_map(PFlashCFI01 *flash, int unit,
                                hwaddr base, hwaddr size,
                                MemoryRegion *container)
{
    DeviceState *dev = DEVICE(flash);
    BlockBackend *blk;

    pflash_cfi01_legacy_drive(flash, drive_get(IF_PFLASH, 0, unit));
    blk = pflash_cfi01_get_blk(flash);
    if (!blk) {
        object_unparent(OBJECT(flash));
        return false;
    }

    qdev_prop_set_uint32(dev, "num-blocks",
                         size / SPACE_REF_FLASH_SECTOR_SIZE);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    memory_region_add_subregion(
        container, base, sysbus_mmio_get_region(SYS_BUS_DEVICE(dev), 0));
    return true;
}

static void space_ref_write_rom_words(MemoryRegion *mr, hwaddr offset,
                                      const uint32_t *words, size_t count)
{
    uint8_t *base = (uint8_t *)memory_region_get_ram_ptr(mr) + offset;

    for (size_t i = 0; i < count; i++) {
        stl_le_p(base + i * sizeof(uint32_t), words[i]);
    }
}

static void space_ref_init_memory(SpaceRefMachineState *s,
                                  MachineState *machine,
                                  MemoryRegion *sysmem)
{
    /*
     * Shared BootROM, Flash, DRAM, and peripherals live directly on sysmem.
     * Each CPU domain views sysmem at priority -1, overlaid only with its
     * architecture-private interrupt controllers (GICv3 vs ACLINT/PLIC).
     */
    memory_region_init(&s->arm_memory, OBJECT(machine),
                       "space-ref.arm-memory", UINT64_MAX);
    memory_region_init_alias(&s->arm_sysmem_alias, OBJECT(machine),
                             "space-ref.arm-sysmem", sysmem, 0, UINT64_MAX);
    memory_region_add_subregion_overlap(&s->arm_memory, 0,
                                        &s->arm_sysmem_alias, -1);

    if (s->secure) {
        const MemMapEntry *memmap = s->memmap;

        memory_region_init(&s->arm_secure_memory, OBJECT(machine),
                           "space-ref.arm-secure-memory", UINT64_MAX);
        memory_region_init_alias(&s->arm_secure_ns_alias, OBJECT(machine),
                                 "space-ref.arm-secure-ns", &s->arm_memory,
                                 0, UINT64_MAX);
        memory_region_add_subregion_overlap(&s->arm_secure_memory, 0,
                                            &s->arm_secure_ns_alias, -1);

        memory_region_init_ram(&s->arm_secure_ram, NULL,
                               "space-ref.arm-secure-ram",
                               memmap[SPACE_REF_ARM_SECURE_MEM].size,
                               &error_fatal);
        memory_region_add_subregion(&s->arm_secure_memory,
                                    memmap[SPACE_REF_ARM_SECURE_MEM].base,
                                    &s->arm_secure_ram);
    }

    memory_region_init(&s->riscv_memory, OBJECT(machine),
                       "space-ref.riscv-memory", UINT64_MAX);
    memory_region_init_alias(&s->riscv_sysmem_alias, OBJECT(machine),
                             "space-ref.riscv-sysmem", sysmem, 0, UINT64_MAX);
    memory_region_add_subregion_overlap(&s->riscv_memory, 0,
                                        &s->riscv_sysmem_alias, -1);

    memory_region_add_subregion(sysmem, s->memmap[SPACE_REF_DRAM].base,
                                machine->ram);
}

static void space_ref_init_boot_media(SpaceRefMachineState *s,
                                      MemoryRegion *sysmem,
                                      bool *has_flash0, bool *has_flash1)
{
    static const uint32_t arm_idle_stub[2] = {
        0xd503207f, /* wfi */
        0x17ffffff, /* b . */
    };
    static const uint32_t riscv_idle_stub[2] = {
        0x10500073, /* wfi */
        0xffdff06f, /* j . */
    };
    const MemMapEntry *memmap = s->memmap;
    uint8_t *rom_ptr;

    *has_flash0 = space_ref_flash_map(s->flash0, 0,
                                      memmap[SPACE_REF_FLASH0].base,
                                      memmap[SPACE_REF_FLASH0].size,
                                      sysmem);
    *has_flash1 = space_ref_flash_map(s->flash1, 1,
                                      memmap[SPACE_REF_FLASH1].base,
                                      memmap[SPACE_REF_FLASH1].size,
                                      sysmem);

    /* Always map the shared BootROM at 0x00000000 on sysmem */
    memory_region_init_rom(&s->bootrom, NULL, "space-ref.bootrom",
                           memmap[SPACE_REF_BOOTROM].size, &error_fatal);
    rom_ptr = memory_region_get_ram_ptr(&s->bootrom);

    if (*has_flash0) {
        /* Trampoline at 0x0000: jump ARM64 reset entry into pflash0 */
        const uint32_t arm_flash_jump[2] = {
            0x58000040, /* ldr x0, [pc, #8] */
            0xd61f0000, /* br  x0 */
        };
        space_ref_write_rom_words(&s->bootrom, 0, arm_flash_jump,
                                  ARRAY_SIZE(arm_flash_jump));
        stq_le_p(rom_ptr + 8, memmap[SPACE_REF_FLASH0].base);
    } else {
        space_ref_write_rom_words(&s->bootrom, 0, arm_idle_stub,
                                  ARRAY_SIZE(arm_idle_stub));
    }

    space_ref_write_rom_words(&s->bootrom, SPACE_REF_RISCV_BOOTROM_OFFSET,
                              riscv_idle_stub, ARRAY_SIZE(riscv_idle_stub));
    memory_region_add_subregion(sysmem, memmap[SPACE_REF_BOOTROM].base,
                                &s->bootrom);
}

static void space_ref_create_arm_cpus(SpaceRefMachineState *s,
                                      MachineState *machine)
{
    uint32_t psci_conduit;
    bool secondary_powered_off;

    /*
     * When EL3 is enabled, external EL3 firmware (such as TF-A) owns SMC traps
     * and secondary CPU bring-up, so disable QEMU's internal PSCI emulation
     * and let all cores start running at reset. When only EL2 is enabled, use
     * SMC for PSCI so HVC traps cleanly to the EL2 hypervisor (e.g. Xen).
     */
    if (s->secure) {
        psci_conduit = SPACE_REF_PSCI_CONDUIT_DISABLED;
        secondary_powered_off = false;
    } else if (s->virt) {
        psci_conduit = SPACE_REF_PSCI_CONDUIT_SMC;
        secondary_powered_off = true;
    } else {
        psci_conduit = SPACE_REF_PSCI_CONDUIT_HVC;
        secondary_powered_off = true;
    }

    object_initialize_child(OBJECT(machine), "arm-cluster",
                            &s->arm_cluster, TYPE_CPU_CLUSTER);
    qdev_prop_set_uint32(DEVICE(&s->arm_cluster), "cluster-id",
                         SPACE_REF_ARM_CLUSTER_ID);

    for (int i = 0; i < SPACE_REF_ARM_CPUS; i++) {
        g_autofree char *name = g_strdup_printf("arm-cpu%d", i);
        Object *arm_cpu_obj = object_new(s->arm_cpu_type);

        object_property_add_child(OBJECT(&s->arm_cluster), name, arm_cpu_obj);
        if (object_property_find(arm_cpu_obj, "has_el3")) {
            object_property_set_bool(arm_cpu_obj, "has_el3", s->secure,
                                     &error_fatal);
        }
        if (object_property_find(arm_cpu_obj, "has_el2")) {
            object_property_set_bool(arm_cpu_obj, "has_el2", s->virt,
                                     &error_fatal);
        }
        if (object_property_find(arm_cpu_obj, "cntfrq")) {
            object_property_set_int(arm_cpu_obj, "cntfrq",
                                    SPACE_REF_ARM_TIMER_FREQ_HZ, &error_fatal);
        }
        if (object_property_find(arm_cpu_obj, "psci-conduit")) {
            object_property_set_int(arm_cpu_obj, "psci-conduit",
                                    psci_conduit, &error_fatal);
        }
        if (object_property_find(arm_cpu_obj, "mp-affinity")) {
            object_property_set_int(arm_cpu_obj, "mp-affinity", i,
                                    &error_fatal);
        }
        if (i > 0 && secondary_powered_off) {
            object_property_set_bool(arm_cpu_obj, "start-powered-off", true,
                                     &error_fatal);
        }
        object_property_set_link(arm_cpu_obj, "memory", OBJECT(&s->arm_memory),
                                 &error_fatal);
        if (s->secure) {
            object_property_set_link(arm_cpu_obj, "secure-memory",
                                     OBJECT(&s->arm_secure_memory),
                                     &error_fatal);
        }
        qdev_realize(DEVICE(arm_cpu_obj), NULL, &error_fatal);
        s->arm_cpus[i] = ARM_CPU(arm_cpu_obj);
        qemu_register_reset(space_ref_arm_cpu_reset, s->arm_cpus[i]);
    }
    qdev_realize(DEVICE(&s->arm_cluster), NULL, &error_fatal);
}

static void space_ref_create_riscv_cpus(SpaceRefMachineState *s,
                                        MachineState *machine,
                                        bool has_flash0, bool has_flash1)
{
    const MemMapEntry *memmap = s->memmap;

    object_initialize_child(OBJECT(machine), "riscv-cluster",
                            &s->riscv_cluster, TYPE_CPU_CLUSTER);
    qdev_prop_set_uint32(DEVICE(&s->riscv_cluster), "cluster-id",
                         SPACE_REF_RISCV_CLUSTER_ID);

    s->riscv_harts = qdev_new("riscv.hart_array");
    object_property_add_child(OBJECT(&s->riscv_cluster), "riscv-harts",
                              OBJECT(s->riscv_harts));
    qdev_prop_set_uint32(s->riscv_harts, "num-harts", SPACE_REF_RISCV_CPUS);
    qdev_prop_set_uint32(s->riscv_harts, "hartid-base",
                         SPACE_REF_RISCV_HARTID_BASE);
    qdev_prop_set_string(s->riscv_harts, "cpu-type",
                         s->riscv_cpu_type);
    if (s->riscv_resetvec) {
        qdev_prop_set_uint64(s->riscv_harts, "resetvec", s->riscv_resetvec);
    } else if (has_flash1) {
        qdev_prop_set_uint64(s->riscv_harts, "resetvec",
                             memmap[SPACE_REF_FLASH1].base);
    } else if (has_flash0) {
        qdev_prop_set_uint64(s->riscv_harts, "resetvec",
                             memmap[SPACE_REF_FLASH0].base +
                             SPACE_REF_RISCV_SHARED_FLASH_OFFSET);
    }
    object_property_set_link(OBJECT(s->riscv_harts), "memory",
                             OBJECT(&s->riscv_memory), &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(s->riscv_harts), &error_fatal);
    qdev_realize(DEVICE(&s->riscv_cluster), NULL, &error_fatal);
}

static void space_ref_create_gic(SpaceRefMachineState *s)
{
    static const int timer_irq[] = {
        [GTIMER_PHYS] = ARCH_TIMER_NS_EL1_IRQ,
        [GTIMER_VIRT] = ARCH_TIMER_VIRT_IRQ,
        [GTIMER_HYP]  = ARCH_TIMER_NS_EL2_IRQ,
        [GTIMER_SEC]  = ARCH_TIMER_S_EL1_IRQ,
        [GTIMER_HYPVIRT] = ARCH_TIMER_NS_EL2_VIRT_IRQ,
        [GTIMER_S_EL2_PHYS] = ARCH_TIMER_S_EL2_IRQ,
        [GTIMER_S_EL2_VIRT] = ARCH_TIMER_S_EL2_VIRT_IRQ,
    };
    const MemMapEntry *memmap = s->memmap;
    SysBusDevice *gicbusdev;
    QList *redist_region_count;

    s->gic = qdev_new(TYPE_ARM_GICV3);
    qdev_prop_set_uint32(s->gic, "revision", 3);
    qdev_prop_set_uint32(s->gic, "num-cpu", SPACE_REF_ARM_CPUS);
    qdev_prop_set_uint32(s->gic, "first-cpu-index", 0);
    qdev_prop_set_uint32(s->gic, "num-irq",
                         SPACE_REF_ARM_NUM_IRQS + GIC_INTERNAL);
    qdev_prop_set_bit(s->gic, "has-security-extensions", s->secure);
    redist_region_count = qlist_new();
    qlist_append_int(redist_region_count, SPACE_REF_ARM_CPUS);
    qdev_prop_set_array(s->gic, "redist-region-count", redist_region_count);

    gicbusdev = SYS_BUS_DEVICE(s->gic);
    sysbus_realize_and_unref(gicbusdev, &error_fatal);
    memory_region_add_subregion_overlap(&s->arm_memory,
                                        memmap[SPACE_REF_ARM_GIC_DIST].base,
                                        sysbus_mmio_get_region(gicbusdev, 0),
                                        1);
    memory_region_add_subregion_overlap(&s->arm_memory,
                                        memmap[SPACE_REF_ARM_GIC_REDIST].base,
                                        sysbus_mmio_get_region(gicbusdev, 1),
                                        1);

    for (int i = 0; i < SPACE_REF_ARM_CPUS; i++) {
        DeviceState *cpudev = DEVICE(s->arm_cpus[i]);
        int intidbase = SPACE_REF_ARM_NUM_IRQS + i * GIC_INTERNAL;

        for (unsigned irq = 0; irq < ARRAY_SIZE(timer_irq); irq++) {
            qdev_connect_gpio_out(cpudev, irq,
                                  qdev_get_gpio_in(s->gic,
                                                   intidbase + timer_irq[irq]));
        }
        qdev_connect_gpio_out_named(cpudev, "gicv3-maintenance-interrupt", 0,
                                    qdev_get_gpio_in(s->gic,
                                                     intidbase +
                                                     ARCH_GIC_MAINT_IRQ));
        qdev_connect_gpio_out_named(cpudev, "pmu-interrupt", 0,
                                    qdev_get_gpio_in(s->gic,
                                                     intidbase +
                                                     VIRTUAL_PMU_IRQ));
        sysbus_connect_irq(gicbusdev, i,
                           qdev_get_gpio_in(cpudev, ARM_CPU_IRQ));
        sysbus_connect_irq(gicbusdev, i + SPACE_REF_ARM_CPUS,
                           qdev_get_gpio_in(cpudev, ARM_CPU_FIQ));
        sysbus_connect_irq(gicbusdev, i + 2 * SPACE_REF_ARM_CPUS,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VIRQ));
        sysbus_connect_irq(gicbusdev, i + 3 * SPACE_REF_ARM_CPUS,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VFIQ));
        sysbus_connect_irq(gicbusdev, i + 4 * SPACE_REF_ARM_CPUS,
                           qdev_get_gpio_in(cpudev, ARM_CPU_NMI));
        sysbus_connect_irq(gicbusdev, i + 5 * SPACE_REF_ARM_CPUS,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VINMI));
    }
}

static void space_ref_create_riscv_irqchip(SpaceRefMachineState *s)
{
    const MemMapEntry *memmap = s->memmap;
    g_autofree char *hart_config = NULL;
    const char *entries[SPACE_REF_RISCV_CPUS + 1];

    for (int i = 0; i < SPACE_REF_RISCV_CPUS; i++) {
        entries[i] = "MS";
    }
    entries[SPACE_REF_RISCV_CPUS] = NULL;
    hart_config = g_strjoinv(",", (char **)entries);

    riscv_aclint_swi_create(&s->riscv_memory,
                            memmap[SPACE_REF_RISCV_CLINT].base,
                            SPACE_REF_RISCV_HARTID_BASE, SPACE_REF_RISCV_CPUS,
                            false);
    riscv_aclint_mtimer_create(&s->riscv_memory,
        memmap[SPACE_REF_RISCV_CLINT].base + SPACE_REF_ACLINT_MTIMER_OFF,
        SPACE_REF_ACLINT_MTIMER_SIZE,
        SPACE_REF_RISCV_HARTID_BASE, SPACE_REF_RISCV_CPUS,
        0, 0x7ff8, RISCV_ACLINT_DEFAULT_TIMEBASE_FREQ, true);

    s->plic = sifive_plic_create(&s->riscv_memory,
        memmap[SPACE_REF_RISCV_PLIC].base,
        hart_config, SPACE_REF_RISCV_CPUS, SPACE_REF_RISCV_HARTID_BASE,
        SPACE_REF_RISCV_PLIC_SOURCES, SPACE_REF_PLIC_NUM_PRIORITIES,
        SPACE_REF_PLIC_PRIORITY_BASE, SPACE_REF_PLIC_PENDING_BASE,
        SPACE_REF_PLIC_ENABLE_BASE, SPACE_REF_PLIC_ENABLE_STRIDE,
        SPACE_REF_PLIC_CONTEXT_BASE, SPACE_REF_PLIC_CONTEXT_STRIDE,
        memmap[SPACE_REF_RISCV_PLIC].size);
}

static void space_ref_create_uarts(SpaceRefMachineState *s,
                                   MemoryRegion *sysmem)
{
    const MemMapEntry *memmap = s->memmap;

    /* 4x shared ARM PL011 UARTs (serial0..serial3) */
    for (int i = 0; i < SPACE_REF_PL011_COUNT; i++) {
        hwaddr base = memmap[SPACE_REF_PL011].base +
                      i * memmap[SPACE_REF_PL011].size;
        DeviceState *pl011_dev = qdev_new(TYPE_PL011);

        qdev_prop_set_chr(pl011_dev, "chardev", serial_hd(i));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(pl011_dev), &error_fatal);
        memory_region_add_subregion(
            sysmem, base,
            sysbus_mmio_get_region(SYS_BUS_DEVICE(pl011_dev), 0));
        sysbus_connect_irq(SYS_BUS_DEVICE(pl011_dev), 0,
                           space_ref_split_irq(s, SPACE_REF_IRQ_PL011 + i));
    }

    /* 4x shared NS16550A UARTs (serial4..serial7) */
    for (int i = 0; i < SPACE_REF_NS16550_COUNT; i++) {
        hwaddr base = memmap[SPACE_REF_NS16550].base +
                      i * memmap[SPACE_REF_NS16550].size;

        serial_mm_init(sysmem, base, 0,
                       space_ref_split_irq(s, SPACE_REF_IRQ_NS16550 + i),
                       399193, serial_hd(SPACE_REF_PL011_COUNT + i),
                       DEVICE_LITTLE_ENDIAN);
    }
}

static void space_ref_create_wdt(SpaceRefMachineState *s, MemoryRegion *sysmem)
{
    const MemMapEntry *memmap = s->memmap;
    DeviceState *wdt_dev = qdev_new(TYPE_WDT_SBSA);

    qdev_prop_set_uint64(wdt_dev, "clock-frequency",
                         SPACE_REF_ARM_TIMER_FREQ_HZ);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(wdt_dev), &error_fatal);
    memory_region_add_subregion(
        sysmem, memmap[SPACE_REF_WDT_REFRESH].base,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(wdt_dev), 0));
    memory_region_add_subregion(
        sysmem, memmap[SPACE_REF_WDT_CONTROL].base,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(wdt_dev), 1));
    sysbus_connect_irq(SYS_BUS_DEVICE(wdt_dev), 0,
                       space_ref_split_irq(s, SPACE_REF_IRQ_WDT));
}

static void space_ref_create_virtio(SpaceRefMachineState *s)
{
    const MemMapEntry *memmap = s->memmap;

    for (int i = 0; i < SPACE_REF_VIRTIO_COUNT; i++) {
        hwaddr base = memmap[SPACE_REF_VIRTIO].base +
                      i * memmap[SPACE_REF_VIRTIO].size;
        sysbus_create_simple("virtio-mmio", base,
                             space_ref_split_irq(s, SPACE_REF_IRQ_VIRTIO + i));
    }
}

static void space_ref_create_rtc_and_mhu(SpaceRefMachineState *s,
                                         MemoryRegion *sysmem)
{
    const MemMapEntry *memmap = s->memmap;
    DeviceState *rtc_dev = qdev_new(TYPE_GOLDFISH_RTC);
    DeviceState *mhu_dev = qdev_new(TYPE_ARMSSE_MHU);

    sysbus_realize_and_unref(SYS_BUS_DEVICE(rtc_dev), &error_fatal);
    memory_region_add_subregion(
        sysmem, memmap[SPACE_REF_RTC].base,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(rtc_dev), 0));
    sysbus_connect_irq(SYS_BUS_DEVICE(rtc_dev), 0,
                       space_ref_split_irq(s, SPACE_REF_IRQ_RTC));

    sysbus_realize_and_unref(SYS_BUS_DEVICE(mhu_dev), &error_fatal);
    memory_region_add_subregion(
        sysmem, memmap[SPACE_REF_MHU].base,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(mhu_dev), 0));
    sysbus_connect_irq(SYS_BUS_DEVICE(mhu_dev), 0,
                       qdev_get_gpio_in(s->gic, SPACE_REF_IRQ_MHU));
    sysbus_connect_irq(SYS_BUS_DEVICE(mhu_dev), 1,
                       qdev_get_gpio_in(s->plic, SPACE_REF_IRQ_MHU));
}

static void space_ref_init(MachineState *machine)
{
    SpaceRefMachineState *s = SPACE_REF_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    bool has_flash0, has_flash1;

    if (!tcg_enabled()) {
        error_report("space-ref: only TCG accelerator is supported");
        exit(1);
    }

    if (machine->kernel_filename || machine->initrd_filename ||
        (machine->kernel_cmdline && *machine->kernel_cmdline) ||
        machine->dtb || machine->firmware) {
        error_report("space-ref: direct Linux kernel boot "
                     "(-kernel/-initrd/-append/-dtb/-bios) is not supported "
                     "on heterogeneous machines; use -device loader or "
                     "boot media (pflash0/pflash1, virtio-blk)");
        exit(1);
    }

    space_ref_init_memory(s, machine, sysmem);
    space_ref_init_boot_media(s, sysmem, &has_flash0, &has_flash1);
    space_ref_create_arm_cpus(s, machine);
    space_ref_create_riscv_cpus(s, machine, has_flash0, has_flash1);
    space_ref_create_gic(s);
    space_ref_create_riscv_irqchip(s);
    space_ref_create_uarts(s, sysmem);
    space_ref_create_wdt(s, sysmem);
    space_ref_create_virtio(s);
    space_ref_create_rtc_and_mhu(s, sysmem);
}

static char *space_ref_get_arm_cpu(Object *obj, Error **errp)
{
    return g_strdup(SPACE_REF_MACHINE(obj)->arm_cpu_type);
}

static void space_ref_set_arm_cpu(Object *obj, const char *val, Error **errp)
{
    SpaceRefMachineState *s = SPACE_REF_MACHINE(obj);
    g_free(s->arm_cpu_type);
    s->arm_cpu_type = g_strdup(val);
}

static char *space_ref_get_riscv_cpu(Object *obj, Error **errp)
{
    return g_strdup(SPACE_REF_MACHINE(obj)->riscv_cpu_type);
}

static void space_ref_set_riscv_cpu(Object *obj, const char *val, Error **errp)
{
    SpaceRefMachineState *s = SPACE_REF_MACHINE(obj);
    g_free(s->riscv_cpu_type);
    s->riscv_cpu_type = g_strdup(val);
}

static void space_ref_get_riscv_resetvec(Object *obj, Visitor *v,
                                         const char *name, void *opaque,
                                         Error **errp)
{
    uint64_t val = SPACE_REF_MACHINE(obj)->riscv_resetvec;
    visit_type_uint64(v, name, &val, errp);
}

static void space_ref_set_riscv_resetvec(Object *obj, Visitor *v,
                                         const char *name, void *opaque,
                                         Error **errp)
{
    uint64_t val;
    if (!visit_type_uint64(v, name, &val, errp)) {
        return;
    }
    SPACE_REF_MACHINE(obj)->riscv_resetvec = val;
}

static bool space_ref_get_virt(Object *obj, Error **errp)
{
    return SPACE_REF_MACHINE(obj)->virt;
}

static void space_ref_set_virt(Object *obj, bool val, Error **errp)
{
    SPACE_REF_MACHINE(obj)->virt = val;
}

static bool space_ref_get_secure(Object *obj, Error **errp)
{
    return SPACE_REF_MACHINE(obj)->secure;
}

static void space_ref_set_secure(Object *obj, bool val, Error **errp)
{
    SPACE_REF_MACHINE(obj)->secure = val;
}

static void space_ref_instance_init(Object *obj)
{
    SpaceRefMachineState *s = SPACE_REF_MACHINE(obj);

    s->memmap = space_ref_memmap;
    s->arm_cpu_type = g_strdup(SPACE_REF_DEFAULT_ARM_CPU);
    s->riscv_cpu_type = g_strdup(SPACE_REF_DEFAULT_RISCV_CPU);
    s->virt = true;
    s->secure = true;

    s->flash0 = space_ref_flash_create(s, "space-ref.flash0", "pflash0");
    s->flash1 = space_ref_flash_create(s, "space-ref.flash1", "pflash1");
}

static void space_ref_class_init(ObjectClass *oc, const void *data)
{
    static const char * const valid_accels[] = {
        "tcg",
        NULL
    };
    MachineClass *mc = MACHINE_CLASS(oc);
    TargetSpecificClass *tsc = TARGET_SPECIFIC_CLASS(oc);

    mc->desc = "Heterogeneous Digital Satellite Reference Platform "
               "(ARM64 + RISC-V 64)";
    mc->init = space_ref_init;
    mc->max_cpus = SPACE_REF_TOTAL_CPUS;
    mc->min_cpus = SPACE_REF_TOTAL_CPUS;
    mc->default_cpus = SPACE_REF_TOTAL_CPUS;
    mc->default_ram_size = 1 * GiB;
    mc->default_ram_id = "space-ref.ram";
    mc->valid_accels = valid_accels;
    mc->minimum_page_bits = 12;

    tsc->targets = QEMU_ARCH_BIT(SYS_EMU_TARGET_AARCH64) |
                   QEMU_ARCH_BIT(SYS_EMU_TARGET_RISCV64);
    tsc->require_all_targets = true;

    object_class_property_add_str(oc, "arm-cpu",
                                  space_ref_get_arm_cpu,
                                  space_ref_set_arm_cpu);
    object_class_property_set_description(oc, "arm-cpu",
                                          "ARM64 CPU QOM type");

    object_class_property_add_str(oc, "riscv-cpu",
                                  space_ref_get_riscv_cpu,
                                  space_ref_set_riscv_cpu);
    object_class_property_set_description(oc, "riscv-cpu",
                                          "RISC-V 64 CPU QOM type");

    object_class_property_add(oc, "riscv-resetvec", "uint64",
                              &uint64_type_info,
                              space_ref_get_riscv_resetvec,
                              space_ref_set_riscv_resetvec, NULL, NULL);
    object_class_property_set_description(
        oc, "riscv-resetvec",
        "Override RISC-V 64 reset vector address (0 = auto)");

    object_class_property_add_bool(oc, "virtualization",
                                   space_ref_get_virt,
                                   space_ref_set_virt);
    object_class_property_set_description(
        oc, "virtualization",
        "Set on/off to enable/disable ARM64 EL2 virtualization extensions");

    object_class_property_add_bool(oc, "secure",
                                   space_ref_get_secure,
                                   space_ref_set_secure);
    object_class_property_set_description(
        oc, "secure",
        "Set on/off to enable/disable ARM64 EL3 Security Extensions "
        "(TrustZone)");
}

static const TypeInfo space_ref_machine_type = {
    .name = TYPE_SPACE_REF_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(SpaceRefMachineState),
    .instance_init = space_ref_instance_init,
    .class_init = space_ref_class_init,
};

static void space_ref_machine_init(void)
{
    type_register_static(&space_ref_machine_type);
}

type_init(space_ref_machine_init)
