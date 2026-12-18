// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


char *z63_prop_get_li_image(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->li_image);
}


char *z63_prop_get_nand(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->nand_file);
}


char *z63_prop_get_scanout_dump(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->scanout_dump);
}


char *z63_prop_get_scanout_live(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->scanout_live);
}


char *z63_prop_get_toplcd_live(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->toplcd_live);
}


char *z63_prop_get_imu_mg(Object *obj, Error **errp)
{
    Z63Imu *m = &NIKON_Z63(obj)->imu;

    return g_strdup_printf("%d:%d:%d", m->mg[0], m->mg[1], m->mg[2]);
}


char *z63_prop_get_imu_dps(Object *obj, Error **errp)
{
    Z63Imu *m = &NIKON_Z63(obj)->imu;

    if (!m->mdps_set) {
        return g_strdup("sine");
    }
    return g_strdup_printf("%d:%d:%d", m->mdps[0], m->mdps[1], m->mdps[2]);
}


char *z63_prop_get_movie_out(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->movie_out ? NIKON_Z63(obj)->movie_out : "");
}


char *z63_prop_get_lens_replies(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->lens_replies ?: "");
}


char *z63_prop_get_usbip(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->usbip);
}


char *z63_prop_get_power_off(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->power_off);
}


char *z63_prop_get_touch(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->touch_points ? s->touch_points : "");
}


char *z63_prop_get_loader(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->loader_file);
}
