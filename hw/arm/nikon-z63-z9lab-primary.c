// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


uint32_t primary_direct_map(uint32_t bits, unsigned group, bool inverse)
{
    uint32_t result = 0;
    for (unsigned i = 0; i < ARRAY_SIZE(primary_direct_stops); i++) {
        if (primary_direct_stops[i].group == group &&
            (bits & (inverse ? primary_direct_stops[i].cause : primary_direct_stops[i].engine))) {
            result |= inverse ? primary_direct_stops[i].engine : primary_direct_stops[i].cause;
        }
    }
    return result;
}


bool primary_d980_effective_geometry(NikonZ9State *s, bool validate_only,
                                            unsigned *format, unsigned *width,
                                            unsigned *height, unsigned *stride)
{
    if (s->primary_d980_frames && s->primary_d980_cache) {
        *format = s->primary_d980_cache_format;
        *width = s->primary_d980_cache_width;
        *height = s->primary_d980_cache_height;
        *stride = s->primary_d980_cache_stride;
        return true;
    }
    if (!validate_only) {
        return false;
    }
    return primary_d980_submitted_geometry(s, format, width, height, stride);
}
