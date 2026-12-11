/*
 * QEMU binary/target API (QOM types)
 *
 *  Copyright (c) Linaro
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qom/object.h"
#include "qemu/base-arch-defs.h"
#include "qemu/target-info.h"
#include "qemu/target-info-def.h"
#include "qemu/target-info-init.h"
#include "qemu/target-info-qom.h"

static void target_info_qom_class_init(ObjectClass *oc, const void * data)
{
    TargetInfoQomClass *klass = TARGET_INFO_CLASS(oc);
    klass->target_info = data;
}

static const TypeInfo target_info_parent_type = {
    .name = TYPE_TARGET_INFO,
    .parent = TYPE_OBJECT,
    .instance_size = sizeof(TargetInfoQom),
    .class_size = sizeof(TargetInfoQomClass),
    /* use class_base_init so children classes can set class_data accordingly */
    .class_base_init = target_info_qom_class_init,
    /* children classes will be concrete, which allows to easily query them
     * without listing this parent class also */
    .abstract = true,
};

DEFINE_TARGET_INFO_TYPE(target_info_parent_type)

static const TargetInfo *target_info_ptr;
static uint64_t target_selected_mask;

const TargetInfo *target_info(void)
{
    return target_info_ptr;
}

uint64_t target_mask_selected(void)
{
    if (target_info_ptr) {
        return QEMU_ARCH_BIT(target_info_ptr->target_arch);
    }
    if (target_selected_mask) {
        return target_selected_mask;
    }
    return QEMU_ARCH_ALL;
}

void target_info_qom_set_target(void)
{
    g_autoptr(GSList) targets = object_class_get_list(TYPE_TARGET_INFO, false);

    size_t num_found = g_slist_length(targets);
    if (num_found == 1) {
        target_info_ptr = TARGET_INFO_CLASS(targets->data)->target_info;
        target_selected_mask = QEMU_ARCH_BIT(target_info_ptr->target_arch);
        return;
    }

    if (target_combined_binary() && num_found > 1) {
        return;
    }

    error_setg(&error_fatal, num_found == 0 ?
                             "no target-info is available" :
                             "more than one target-info is available");
}

void target_info_qom_set_target_info(const TargetInfo *ti)
{
    target_info_ptr = ti;
    target_selected_mask = ti ? QEMU_ARCH_BIT(ti->target_arch) : 0;
}

void target_info_qom_select_mask(uint64_t mask)
{
    target_info_ptr = NULL;
    target_selected_mask = mask;
}

const TargetInfo *target_info_qom_find_by_name(const char *name)
{
    g_autoptr(GSList) targets = object_class_get_list(TYPE_TARGET_INFO, false);

    for (GSList *el = targets; el; el = el->next) {
        const TargetInfo *ti = TARGET_INFO_CLASS(el->data)->target_info;
        if (!strcmp(ti->target_name, name)) {
            return ti;
        }
    }
    return NULL;
}

bool target_info_qom_select_by_name(const char *name)
{
    const TargetInfo *ti = target_info_qom_find_by_name(name);

    if (!ti) {
        return false;
    }
    target_info_qom_set_target_info(ti);
    return true;
}

void target_info_qom_list_targets(void)
{
    g_autoptr(GSList) targets =
        object_class_get_list_sorted(TYPE_TARGET_INFO, false);

    printf("Supported targets are:\n");
    for (GSList *el = targets; el; el = el->next) {
        const TargetInfo *ti = TARGET_INFO_CLASS(el->data)->target_info;
        printf("%s\n", ti->target_name);
    }
}
