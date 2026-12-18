// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Functional configuration retained from the original five-channel driver.
 * +8[12:13] are original software requests with retained readback. Retaining
 * them is not a FIFO clock or PCM transfer. +10 combines config and status:
 * retain only documented software fields; ACK16/17 cannot create an event.
 * Native DMA/FIFO, captured sample registers and IRQ remain unsupported here. */
bool serial5_audio_config_access(NikonZ9State *s, hwaddr addr,
                                       uint64_t *value, unsigned size, bool write)
{
    if (!s->serial5_audio_config_model || addr < 0x0e200000 || addr >= 0x0e200600) {
        return false;
    }
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        unknown_access(s, addr, *value, size, write); *value = 0; return true;
    }
    uint32_t *field = NULL, mask = 0;
    unsigned off = addr & 255;
    /* Original40e185dc drains +1c before stopping RX/TX request bits.
     * Native389 has global channel enable=0 and no PCM DMA producer.
     * Only that disabled/empty configuration is modeled. An enabled
     * stream, writes and FIFO data remain strict unsupported boundaries. */
    if (s->serial5_audio_idle_drain_model && addr>=0x0e200100 && off==0x1c) {
        if (write || s->serial5_audio_enable) {
            unknown_access(s,addr,*value,size,write);if (!write) { *value=0; }return true;
        }
        unsigned channel=(addr-0x0e200100)/0x100;
        *value=0;s->serial5_audio_idle_drain_reads[channel]++;return true;
    }
    if (addr == 0x0e200000) {
        field = &s->serial5_audio_enable; mask = 0x1f;
    } else if (addr >= 0x0e200100) {
        unsigned channel = (addr - 0x0e200100) / 0x100;
        switch (off) {
        case 8: field = &s->serial5_config[channel][0]; mask = 0xff8ffc03; break;
        case 0x10: field = &s->serial5_audio_config[channel][0]; mask = 0xfc0c0000; break;
        case 0x40: field = &s->serial5_audio_config[channel][1]; mask = 0x101; break;
        case 0x44: field = &s->serial5_audio_config[channel][2]; mask = 0xffff; break;
        case 0x48: field = &s->serial5_audio_config[channel][3]; mask = 0xffff; break;
        }
    }
    if (!field) { return false; }
    if (!write) { *value = *field; return true; }
    uint64_t accepted = mask | (off == 0x10 ? 0x30000 : 0);
    if (*value & ~accepted) {
        unknown_access(s, addr, *value, size, true); return true;
    }
    uint32_t next = *value & mask;
    if (off == 8) {
        s->serial5_audio_starts += ctpop32((next & ~*field) & 0x3000);
        s->serial5_audio_stops += ctpop32((*field & ~next) & 0x3000);
        if (!(next & 0x1000)) { s->serial5_pcm_phase[(addr-0x0e200100)/0x100]=0; }
    }
    *field = next; s->serial5_audio_writes++;
    return true;
}


/* Original RX +54/+58 and TX +5c/+60 are captured stereo words.
 * The level converter shifts each word, interprets an int8 amplitude and
 * maps it to a display level. Supply actual explicit sample input only;
 * this interface neither transfers PCM DMA nor raises a stream event. */
bool serial5_audio_sample_access(NikonZ9State *s, hwaddr addr,
                                       uint64_t *value, unsigned size, bool write)
{
    if (!s->serial5_audio_config_model || addr < 0x0e200100 || addr >= 0x0e200600) {
        return false;
    }
    unsigned off = addr & 255;
    if (off < 0x54 || off > 0x60) { return false; }
    unsigned channel = (addr - 0x0e200100) / 0x100;
    if (!s->bootstrap_fixtures || !s->serial5_audio_sample_enabled[channel] ||
            size != 4 || (addr & 3) || write) {
        unknown_access(s, addr, *value, size, write); *value = 0; return true;
    }
    *value = s->serial5_audio_samples[channel][(off - 0x54) / 4];
    s->serial5_audio_sample_reads++;
    return true;
}


/* Explicit external complete PCM blocks. The controller request and RAM
 * mapping are original. This functional interface defines stereo LE32 words;
 * silicon packing, sample rate, serial edge timing and DSP are not inferred.
 * Until a complete external block arrives, no byte or success is produced. */
int serial5_pcm_request(NikonZ9State *s, unsigned channel, uint64_t *physical)
{
    if (channel>=5 || !s->bootstrap_fixtures || !s->bus_window_fixture || !s->serial_fixture ||
        !s->serial5_audio_config_model || !(s->serial5_config[channel][0]&0x1000)) { return -1; }
    int found=-1;
    for (unsigned ch=0;ch<24;ch++) {
        uint32_t *r=s->peripheral24[ch];
        unsigned request=25+channel*4+s->serial5_pcm_phase[channel];
        if (!(r[0]&0x80000000) || ((r[0]>>24)&0x3f)!=request ||
            r[4]!=0x0e200138+channel*0x100) { continue; }
        unsigned words=(r[0]&0xffff)+1;
        uint64_t target;
        if (found>=0 || (r[0]&0x40ff0000) || (r[1]&0x70000) ||
            (r[1]&~0x001f0000u)!=0x2ae00000 || (r[2]&~0x404u) || r[3] ||
            !(s->peripheral_global[ch/8]&0x80000000) || (words&1) ||
            !pdma_ram_address(s,1,r[6],words*4,&target) || (target&3)) { return -1; }
        /* Refuse overlap with any other armed RX destination, including the
         * other half of this channel, before either buffer is touched. */
        for (unsigned other=0;other<24;other++) {
            uint32_t *q=s->peripheral24[other];uint64_t address;
            unsigned bytes=((q[0]&0xffff)+1)*4;
            if (other==ch || !(q[0]&0x80000000) ||
                q[4]<0x0e200100 || q[4]>=0x0e200600 || (q[4]&255)!=0x38) { continue; }
            if (pdma_ram_address(s,1,q[6],bytes,&address) &&
                target<address+bytes && address<target+words*4) { return -1; }
        }
        found=ch;*physical=target;
    }
    return found;
}
