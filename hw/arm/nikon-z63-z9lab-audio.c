// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"



/* Functional neutral control-register peripheral. The original serializers
 * supply address2 + data2 (register16), or address2 + zero1 + data2 (program32).
 * Read uses address with bit31, followed by8000/ffff; only the returned low
 * register halfword is consumed. Observed addresses0..1fffff retain native16-bit writes in a bounded sparse map.
 * Explicit reset input is zero, NOT a measured codec/reset/ready response.
 * Program writes are counted, never executed as a DSP or treated as PCM. */
bool audio_register_packet(NikonZ9State *s, const uint8_t *data,
                                  unsigned count, bool read, bool commit)
{
    unsigned phase=s->audio_register_phase;
    uint16_t first=lduw_le_p(data),second=count==2 ? lduw_le_p(data+2) : 0;
    if (count>2 || !count) { return false; }
    switch (phase) {
    case 0:
        if (read || count!=2 || (((uint32_t)(first&0x7fff)<<16)|second)>0x1fffff) { return false; }
        if (commit) {
            s->audio_register_address=((uint32_t)(first&0x7fff)<<16)|second;
            s->audio_register_phase=(first&0x8000) ? 3 : 1;
        }
        return true;
    case 1:
        if (read || (count==1 && first)) { return false; }
        if (count==1) { if (commit) { s->audio_register_phase=2; } return true; }
        if (s->audio_register_address>0x1fffff || first ||
                g_hash_table_size(s->audio_register_map)>=65536) { return false; }
        if (commit) {
            g_hash_table_insert(s->audio_register_map,GUINT_TO_POINTER(s->audio_register_address),GUINT_TO_POINTER(second));
            s->audio_register_writes++;s->audio_register_phase=0;
        }
        return true;
    case 2:
        if (read || count!=2) { return false; }
        if (g_hash_table_size(s->audio_register_map)>=65536) { return false; }
        if (commit) {
            g_hash_table_insert(s->audio_register_map,GUINT_TO_POINTER(s->audio_register_address),
                GUINT_TO_POINTER(((uint32_t)first<<16)|second));
            s->audio_program_writes++;s->audio_register_phase=0;
        }
        return true;
    case 3:
        if (!read || count!=2 || first!=0x8000 || second!=0xffff ||
                s->audio_register_address>0x1fffff) { return false; }
        if (commit) {
            s->audio_register_reads++;
            s->audio_register_reset_reads+=!g_hash_table_contains(s->audio_register_map,GUINT_TO_POINTER(s->audio_register_address));
            s->audio_register_phase=0;
        }
        return true;
    default:return false;
    }
}
