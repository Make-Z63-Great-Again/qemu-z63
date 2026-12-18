// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


uint64_t image_bank_bytes(Object *obj)
{
    unsigned count;
    const ImageBankRange *ranges = image_bank_layout(obj, &count);
    uint64_t bytes = 0;
    for (unsigned i = 0; i < count; i++) {
        bytes += ranges[i].end - ranges[i].base;
    }
    return bytes;
}
