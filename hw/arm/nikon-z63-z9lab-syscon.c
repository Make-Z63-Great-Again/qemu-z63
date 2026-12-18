// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Original 4118adf8 initializes these pin and clock configuration words.
 * Retention only, available as an explicit fixture until timing is modeled.
 */
bool syscon_retention(NikonZ9State *s, hwaddr addr)
{
    if (addr & 3) {
        return false;
    }
    /* ZR original 41382348..413823c4 accesses these six configuration words.
     * Retention under the existing explicit bootstrap fixture only. Keep
     * them unknown on the Z9 machine; no clock or completion is inferred.
     */
    if (((addr >= 0x0d150158 && addr <= 0x0d150160) ||
         (addr >= 0x0d150258 && addr <= 0x0d150260) ||
         /* ZR 40e2d7ec/40e2d830: twelve bounded field selectors in
          * original table 4184c268 resolve to these four words. */
         addr == 0x0d152000 || addr == 0x0d152008 ||
         addr == 0x0d152010 || addr == 0x0d152018) &&
        object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))) {
        return true;
    }
    if (addr == 0x0d150004 || addr == 0x0d150008 ||
        (addr >= 0x0d150180 && addr <= 0x0d150188) ||
        (addr >= 0x0d150208 && addr <= 0x0d150248) ||
        (addr >= 0x0d150300 && addr <= 0x0d150324) ||
        /* Native 40c2ebd0 packs selector modes into this one word.
         * Retention only; no inferred clock, pin or completion behavior. */
        addr == 0x0d150500 ||
        /* Native 40c2d508/598/648: clock controls and divider setup.
         * Read/write retention only; no inferred PLL lock or frequency. */
        addr == 0x0d152040 || addr == 0x0d152044 || addr == 0x0d152048 ||
        /* Native 40c2d1c0/270/320/3c8/474: packed selectors/trim and paired
         * divider parameters. Retention only, no PLL/clock completion. */
        addr == 0x0d152014 || addr == 0x0d15204c || addr == 0x0d152060 ||
        (addr >= 0x0d152064 && addr <= 0x0d152070) ||
        addr == 0x0d152074 || addr == 0x0d152078 ||
        (addr >= 0x0d152080 && addr <= 0x0d1520e0) ||
        (addr >= 0x0d158000 && addr <= 0x0d15809c)) {
        return true;
    }
    return addr >= 0x0d151000 && addr <= 0x0d151460 && (addr & 255) <= 0x60;
}
