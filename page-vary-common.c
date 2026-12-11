/*
 * Variable page size handling -- target independent part.
 *
 *  Copyright (c) 2003 Fabrice Bellard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, see <http://www.gnu.org/licenses/>.
 */

#define IN_PAGE_VARY 1

#include "qemu/osdep.h"
#include "qemu/base-arch-defs.h"
#include "qemu/target-info.h"
#include "qemu/target-info-def.h"
#include "qemu/target-info-qom.h"
#include "exec/page-vary.h"

/* WARNING: This file must *not* be complied with -flto. */

TargetPageBits target_page;

static bool selected_targets_page_bits_vary(void)
{
    const TargetInfo *ti = target_info();

    if (ti) {
        return ti->page_bits_vary;
    }

    uint64_t mask = target_mask_selected();
    g_autoptr(GSList) targets = object_class_get_list(TYPE_TARGET_INFO, false);
    bool any_vary = false;

    for (GSList *el = targets; el; el = el->next) {
        const TargetInfo *t = TARGET_INFO_CLASS(el->data)->target_info;
        if (!(mask & QEMU_ARCH_BIT(t->target_arch))) {
            continue;
        }
        if (!t->page_bits_vary) {
            return false;
        }
        any_vary = true;
    }
    return any_vary;
}

static int selected_targets_page_bits_init(void)
{
    const TargetInfo *ti = target_info();

    if (ti) {
        return ti->page_bits_init;
    }

    uint64_t mask = target_mask_selected();
    g_autoptr(GSList) targets = object_class_get_list(TYPE_TARGET_INFO, false);
    int fixed_bits = 0;
    int vary_bits = 0;

    for (GSList *el = targets; el; el = el->next) {
        const TargetInfo *t = TARGET_INFO_CLASS(el->data)->target_info;
        if (!(mask & QEMU_ARCH_BIT(t->target_arch)) || t->page_bits_init == 0) {
            continue;
        }
        if (!t->page_bits_vary) {
            if (fixed_bits == 0 || t->page_bits_init < fixed_bits) {
                fixed_bits = t->page_bits_init;
            }
        } else if (vary_bits == 0 || t->page_bits_init < vary_bits) {
            vary_bits = t->page_bits_init;
        }
    }
    return fixed_bits ?: vary_bits;
}

bool set_preferred_target_page_bits(int bits)
{
    assert(bits >= TARGET_PAGE_BITS_MIN);
    if (selected_targets_page_bits_vary()) {

        /*
         * The target page size is the lowest common denominator for all
         * the CPUs in the system, so we can only make it smaller, never
         * larger. And we can't make it smaller once we've committed to
         * a particular size.
         */
        if (target_page.bits == 0 || target_page.bits > bits) {
            if (target_page.decided) {
                return false;
            }
            target_page.bits = bits;
        }
    }
    return true;
}

void finalize_target_page_bits(void)
{
    int bits = target_page.bits;

    if (bits == 0) {
        bits = selected_targets_page_bits_init();
        assert(bits != 0);
        target_page.bits = bits;
    }

    target_page.mask = -1ull << bits;
    target_page.decided = true;
}
