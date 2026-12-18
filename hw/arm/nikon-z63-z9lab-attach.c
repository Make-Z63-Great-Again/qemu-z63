// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


bool z63_prop_get_z9_capture(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->z9_capture;
}


void z63_prop_set_z9_capture(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->z9_capture = value;
}


char *z63_prop_get_z9_capture_props(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->z9_capture_props ? s->z9_capture_props :
                    z63_z9lab_default_props);
}


void z63_prop_set_z9_capture_props(Object *obj, const char *value,
                                          Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->z9_capture_props);
    s->z9_capture_props = g_strdup(value);
}


char *z63_prop_get_z9_capture_raw(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->z9_capture_raw ?
                    NIKON_Z63(obj)->z9_capture_raw : "");
}


void z63_prop_set_z9_capture_raw(Object *obj, const char *value,
                                        Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->z9_capture_raw);
    s->z9_capture_raw = g_strdup(value);
}
