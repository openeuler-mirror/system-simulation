/*
 * QEMU target info helpers
 *
 *  Copyright (c) Linaro
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/base-arch-defs.h"
#include "qemu/host-utils.h"
#include "qemu/target-info.h"
#include "qemu/target-info-qapi.h"
#include "qemu/target-info-def.h"
#include "qemu/target-info-qom.h"
#include "qapi/error.h"

static bool target_arch_selected(SysEmuTarget arch)
{
    const TargetInfo *ti = target_info();

    if (ti) {
        return ti->target_arch == arch;
    }
    if (target_heterogeneous()) {
        return (target_mask_selected() & QEMU_ARCH_BIT(arch)) != 0;
    }
    return false;
}

const char *target_name(void)
{
    const TargetInfo *ti = target_info();

    return ti ? ti->target_name : "heterogeneous";
}

unsigned target_long_bits(void)
{
    const TargetInfo *ti = target_info();

    if (ti) {
        return ti->long_bits;
    }

    uint64_t mask = target_mask_selected();
    g_autoptr(GSList) targets = object_class_get_list(TYPE_TARGET_INFO, false);
    unsigned bits = 0;

    for (GSList *el = targets; el; el = el->next) {
        const TargetInfo *t = TARGET_INFO_CLASS(el->data)->target_info;
        if (mask & QEMU_ARCH_BIT(t->target_arch)) {
            if (t->long_bits > bits) {
                bits = t->long_bits;
            }
        }
    }
    g_assert(bits != 0);
    return bits;
}

SysEmuTarget target_arch(void)
{
    return target_info()->target_arch;
}

const char *target_cpu_type(void)
{
    return target_info()->cpu_type;
}

EndianMode target_endian_mode(void)
{
    const TargetInfo *ti = target_info();

    if (ti) {
        return ti->endianness;
    }

    uint64_t mask = target_mask_selected();
    g_autoptr(GSList) targets = object_class_get_list(TYPE_TARGET_INFO, false);
    bool found = false;
    EndianMode mode = ENDIAN_MODE_LITTLE;

    for (GSList *el = targets; el; el = el->next) {
        const TargetInfo *t = TARGET_INFO_CLASS(el->data)->target_info;
        if (mask & QEMU_ARCH_BIT(t->target_arch)) {
            if (!found) {
                mode = t->endianness;
                found = true;
            } else {
                g_assert(mode == t->endianness);
            }
        }
    }
    g_assert(found);
    return mode;
}

bool target_big_endian(void)
{
    return target_endian_mode() == ENDIAN_MODE_BIG;
}

bool target_heterogeneous(void)
{
    uint64_t mask = target_mask_selected();

    return !target_info() && mask != QEMU_ARCH_ALL && ctpop64(mask) > 1;
}

bool target_base_arm(void)
{
    return target_arch_selected(SYS_EMU_TARGET_ARM) ||
           target_arch_selected(SYS_EMU_TARGET_AARCH64);
}

bool target_arm(void)
{
    return target_arch_selected(SYS_EMU_TARGET_ARM);
}

bool target_aarch64(void)
{
    return target_arch_selected(SYS_EMU_TARGET_AARCH64);
}

bool target_m68k(void)
{
    return target_arch_selected(SYS_EMU_TARGET_M68K);
}

bool target_hexagon(void)
{
    return target_arch_selected(SYS_EMU_TARGET_HEXAGON);
}

bool target_or1k(void)
{
    return target_arch_selected(SYS_EMU_TARGET_OR1K);
}

bool target_base_ppc(void)
{
    return target_arch_selected(SYS_EMU_TARGET_PPC) ||
           target_arch_selected(SYS_EMU_TARGET_PPC64);
}

bool target_ppc(void)
{
    return target_arch_selected(SYS_EMU_TARGET_PPC);
}

bool target_ppc64(void)
{
    return target_arch_selected(SYS_EMU_TARGET_PPC64);
}

bool target_s390x(void)
{
    return target_arch_selected(SYS_EMU_TARGET_S390X);
}

bool target_base_riscv(void)
{
    return target_arch_selected(SYS_EMU_TARGET_RISCV32) ||
           target_arch_selected(SYS_EMU_TARGET_RISCV64);
}

bool target_riscv32(void)
{
    return target_arch_selected(SYS_EMU_TARGET_RISCV32);
}

bool target_riscv64(void)
{
    return target_arch_selected(SYS_EMU_TARGET_RISCV64);
}
