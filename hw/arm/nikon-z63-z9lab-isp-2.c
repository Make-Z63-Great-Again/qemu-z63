// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool engine15e2_config_read(NikonZ9State *s, hwaddr addr,
                                 unsigned size, uint64_t *value)
{
    unsigned b, off; uint32_t mask; bool readable;
    if (!engine15e2_config_register(s, addr, &b, &off, &mask, &readable)) { return false; }
    if (z63_jdec_read(s, b, off, size, value)) { return true; }
    if (engine15e2_jpeg_read(s, b, off, size, value)) { return true; }
    if (s->engine15e2_jpeg_model && (!b || s->engine15e2_alternate_bank_model) &&
        (off == 0x484 || off == 0x490 || off == 0x494)) {
        if (size != 4) {
            unknown_access(s, addr, 0, size, false); *value = 0;
        } else {
            /* Original ISR484/490/494; read exactly original stored masks. */
            *value = s->engine15e2_config[b][off / 4];
        }
        return true;
    }
    if (size != 4 || (!readable && off != 0x488)) {
        unknown_access(s, addr, 0, size, false); *value = 0; return true;
    }
    /* No job can start in this configuration-only model. The original
     * reset's busy poll is functionally idle; this is not a measured delay. */
    *value = off == 0x488 ? 0 : s->engine15e2_config[b][off / 4];
    return true;
}


bool engine15e2_config_write(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size)
{
    unsigned b, off; uint32_t mask; bool readable;
    if (!engine15e2_config_register(s, addr, &b, &off, &mask, &readable)) { return false; }
    if (z63_jdec_write(s, b, off, value, size)) { return true; }
    if (engine15e2_jpeg_write(s, b, off, value, size)) { return true; }
    if (s->engine15e2_jpeg_model && b == s->engine15e2_active_bank &&
        (s->engine15e2_jpeg_requested || s->engine15e2_jpeg_pending) && off != 0x484) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (size != 4 || (off & 3) ||
        (!mask && (!engine15e2_zero_field(off) || value)) ||
        (value & ~(uint64_t)mask) || (off == 0 && value != 0x31 && value != 0x32) ||
        (off == 4 && value != 0x80000000)) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (off == 4) {
        s->engine15e2_idle_resets[b]++;
        /* Explicit immediate idle-reset approximation; no active job exists.
         * Do not invent destructive effects on configuration or RAM. */
        value = 0;
    }
    s->engine15e2_config[b][off / 4] = value;
    s->engine15e2_config_writes[b]++;
    if (s->engine15e2_jpeg_model && (!b || s->engine15e2_alternate_bank_model) && off == 0x484) { engine15e2_jpeg_irq_update(s); }
    fprintf(stderr, "Z9_15E2_CONFIG bank=%u offset=%x value=%" PRIx64
        "; no codec processing/completion\n", b, off, value);
    return true;
}



bool engine152c_register(NikonZ9State *s, hwaddr addr,
                               unsigned *bank, unsigned *off, uint32_t *mask)
{
    if (!s->engine152c_config_model) { return false; }
    if (addr >= 0x152c0000 && addr < 0x152c0600) { *bank = 0; *off = addr - 0x152c0000; }
    else if (addr >= 0x15ac0000 && addr < 0x15ac00c0) { *bank = 1; *off = addr - 0x15ac0000; }
    else { return false; }
    *mask = 0;
    if (*off & 3) { return true; }
    if (*bank) {
        switch (*off) {
        case 0x14: case 0x1c: case 0x3c: case 0xb4: *mask = 0xffff; break;
        case 0x2c: *mask = 0xff; break;
        case 0x44: case 0x50: *mask = UINT32_MAX; break;
        case 0x48: *mask = 0x1f; break;
        case 0x38: case 0x4c: *mask = 1; break;
        case 0xa0: *mask = 0x7fff; break;
        case 0xa4: case 0xa8: case 0xac: case 0xb0: *mask = 0x1ffff; break;
        }
        return true;
    }
    switch (*off) {
    case 0: case 4: case 8: case 0x14: case 0x104: case 0x108: case 0x404: *mask = 1; break;
    case 0xc: *mask = s->video_backend_drain_model ? 1 : 0; break;
    case 0x18: case 0x1c: *mask = 0x7ff; break;
    case 0x100: case 0x10c: case 0x110: case 0x114: case 0x118: *mask = 0xff; break;
    case 0x184: *mask = 0xf; break;
    case 0x500: case 0x508: case 0x50c: case 0x514: case 0x51c: case 0x520:
    case 0x550: *mask = UINT32_MAX; break;
    case 0x504: case 0x518: *mask = 0xfff; break;
    case 0x510: case 0x524: case 0x528: case 0x52c: case 0x534: *mask = 3; break;
    case 0x530: case 0x540: *mask = 7; break;
    case 0x538: case 0x53c: case 0x548: case 0x54c: *mask = 0x3fff; break;
    case 0x544: *mask = 0xffff; break;
    }
    if ((*off >= 0x120 && *off < 0x160) ||
        (*off >= 0x220 && *off < 0x260) || (*off >= 0x320 && *off < 0x360)) {
        *mask = (*off & 4) ? 0xf : UINT32_MAX;
    }
    return true;
}


void engine152c_stream_irq_update(NikonZ9State *s)
{
    if (s->engine152c_stream_irq) {
        qemu_set_irq(s->engine152c_stream_irq,
            (s->engine152c_stream_pending & s->engine152c_config[0][0x18/4]) != 0);
    }
}


bool engine152c_stream_start(NikonZ9State *s)
{
    const uint32_t *c=s->engine152c_config[0], *d=s->engine152c_config[1];
    uint64_t outputs[4];uint32_t amount=c[0x550/4];
    if (!s->engine152c_stream_model || s->engine152c_stream_requested ||
        s->engine152c_stream_pending || s->engine152c_request_pending ||
        c[0] || c[1] || c[2] || c[0x404/4] || c[0x14/4]!=1 || d[0x38/4]!=1 ||
        c[0x52c/4] || c[0x530/4] || c[0x534/4] || c[0x544/4] ||
        c[0x100/4]!=1 || c[0x104/4]!=1 || c[0x108/4] ||
        !c[0x548/4] || !c[0x54c/4] || ((c[0x548/4]|c[0x54c/4])&1) ||
        d[0x14/4]!=c[0x548/4] || d[0x1c/4]!=c[0x54c/4] ||
        !amount || amount>128*MiB || d[0x44/4]!=amount || d[0x48/4]!=14 ||
        !s->engine152c_fifo_words || (s->engine152c_stream_outputs_valid&0xff)!=0xff) { return false; }
    /* Native B descriptors use the established C->8 RAM aperture. Internal
     * e0000000 is never RAM. All four whole output spans are preflighted. */
    for (unsigned row=0;row<4;row++) {
        unsigned off=(0x120+row*8)/4;
        uint64_t encoded=c[off] | (uint64_t)c[off+1]<<32;
        if ((encoded&31) || !raw_pipeline_address(s,encoded,amount,&outputs[row])) { return false; }
        for (unsigned j=0;j<row;j++) {
            if (outputs[row]<outputs[j]+amount && outputs[j]<outputs[row]+amount) { return false; }
        }
    }
    memcpy(s->engine152c_stream_outputs,outputs,sizeof(outputs));
    if (s->video_raw_receiver_banks_model) {
        s->video_raw_receiver_bank=0;s->video_raw_receiver_wait_bank=false;
        s->video_raw_receiver_fresh&=~0xffu;
    }
    if (s->backend_program_epoch_model) {
        s->backend_program_latches++;
        s->backend_program_uploads+=s->backend_program_dirty;s->backend_program_dirty=false;
    }
    s->engine152c_stream_requested=true;s->engine152c_stream_requests++;s->video_backend_locally_disabled[0]=false;
    /* A new receiver request owns a new supply epoch. Old unconsumed input
     * addresses must not authorize stale bytes after cancellation/restart. */
    s->engine152c_stream_inputs_valid=0;
    s->engine152c_stream_capacity=amount;s->engine152c_stream_row=0;
    s->engine152c_stream_width=c[0x548/4];s->engine152c_stream_height=c[0x54c/4];
    s->video_raw_receiver_left=c[0x538/4];s->video_raw_receiver_top=c[0x53c/4];
    s->video_raw_receiver_mode=c[0x540/4];
    return true;
}


void engine152c_stream_tick(void *opaque)
{
    NikonZ9State *s=opaque;
    timer_mod(s->engine152c_stream_timer,qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)+33333333);
    const uint32_t *c=s->engine152c_config[0];
    /* Explicit opaque byte transport, not Nikon RAW codec. No input, closed
     * source clock/gate, partial descriptor or outstanding ownership => no
     * RAM access, result or interrupt. Later actual input writes own supply. */
    if (!s->engine152c_stream_copy_model || !s->engine152c_stream_requested ||
        s->engine152c_stream_pending || !s->event_timing_active || c[0x404/4] ||
        c[0x14/4]!=1 || s->engine152c_config[1][0x38/4]!=1) { return; }
    unsigned row=s->engine152c_stream_row, bank=c[0x108/4]&1;
    unsigned bit=bank*8+row*2, off=(0x220+bank*0x20+row*8)/4;
    if ((s->engine152c_stream_inputs_valid & (3u<<bit))!=(3u<<bit)) { return; }
    uint64_t encoded=c[off] | (uint64_t)c[off+1]<<32, input;
    uint64_t output=s->engine152c_stream_outputs[row];uint32_t amount=s->engine152c_stream_capacity;
    if ((encoded&31) || !raw_pipeline_address(s,encoded,amount,&input) ||
        !dma_ram_range(s,output,amount)) { s->engine152c_stream_rejects++;return; }
    for (unsigned j=0;j<4;j++) {
        uint64_t p=s->engine152c_stream_outputs[j];
        if (input<p+amount && p<input+amount) { s->engine152c_stream_rejects++;return; }
    }
    uint8_t *bytes=g_malloc(amount);
    bool ok=address_space_read(&address_space_memory,input,MEMTXATTRS_UNSPECIFIED,bytes,amount)==MEMTX_OK;
    if (ok) { ok=address_space_write(&address_space_memory,output,MEMTXATTRS_UNSPECIFIED,bytes,amount)==MEMTX_OK; }
    g_free(bytes);
    if (!ok) { s->engine152c_stream_rejects++;return; }
    s->engine152c_stream_last_input=input;s->engine152c_stream_last_bank=bank;s->engine152c_stream_jobs++;
    s->engine152c_stream_bytes+=amount;
    /* Original ISR/W1C plus callback bit2 notify output completion. This
     * functional byte-transport cause follows actual whole RAM writes. */
    s->engine152c_stream_pending|=4;engine152c_stream_irq_update(s);
}


bool engine152c_config_read(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint64_t *value)
{
    unsigned b, o; uint32_t mask;
    if (!engine152c_register(s, addr, &b, &o, &mask)) { return false; }
    if (size != 4 || !mask || (b && o == 0x50)) {
        unknown_access(s, addr, 0, size, false); *value = 0; return true;
    }
    /* Status1c has no producer in this configuration-only device. */
    *value = !b && o == 0x1c ? (s->engine152c_stream_model ? s->engine152c_stream_pending : 0) : s->engine152c_config[b][o / 4];
    return true;
}



bool engine152c_request_start(NikonZ9State *s)
{
    uint32_t *c = s->engine152c_config[0], *d = s->engine152c_config[1];
    unsigned w = c[0x548 / 4], h = c[0x54c / 4], pitch = c[0x544 / 4];
    uint64_t out = c[0x120 / 4] | ((uint64_t)c[0x124 / 4] << 32);
    uint64_t in = c[0x220 / 4] | ((uint64_t)c[0x224 / 4] << 32);
    uint64_t capacity = c[0x550 / 4];
    if (!s->engine152c_request_model || s->engine152c_request_pending ||
        c[0] || c[1] || c[2] || c[0x404 / 4] || c[0x14 / 4] != 1 ||
        d[0x38 / 4] != 1 || c[0x52c / 4] != 1 || c[0x530 / 4] > 2 ||
        c[0x100 / 4] != 1 || c[0x104 / 4] != 1 || c[0x108 / 4] ||
        !w || !h || ((w | h | pitch) & 1) || w > 16382 || h > 16382 ||
        pitch < (w * 14 + 7) / 8 || d[0x14 / 4] != w || d[0x1c / 4] != h ||
        d[0x48 / 4] != 14 || !in || (in & 31) || !s->engine152c_fifo_words ||
        !capacity || capacity > 128 * MiB || d[0x44 / 4] != capacity ||
        (out & 31) || out < UINT64_C(0x800000000) ||
        out > UINT64_C(0x900000000) - capacity || !dma_ram_range(s, out, capacity)) {
        return false;
    }
    /* Retain the receiver request only. In is an unresolved endpoint, not
     * proof of RAM or an alias of the last sensor frame. No reads/writes to
     * source/output, no result values, and no IRQ are generated. */
    s->engine152c_request_pending = true;
    s->engine152c_requests++;
    s->engine152c_request_in = in; s->engine152c_request_out = out;
    s->engine152c_request_capacity = capacity;
    s->engine152c_request_width = w; s->engine152c_request_height = h;
    s->engine152c_request_pitch = pitch; s->engine152c_request_codec = c[0x530 / 4];
    return true;
}


bool engine152c_config_write(NikonZ9State *s, hwaddr addr,
                                   uint64_t value, unsigned size)
{
    if (video_backend_drain_control(s,addr,value,size)) { return true; }
    if (s->video_backend_drain_model && value &&
        (addr==0x152c0000 || addr==0x152c0004 || addr==0x152c0008) &&
        (s->video_backend_drain_requested[0] || s->video_backend_drain_done[0] ||
         video_raw_packet_blocks_producer(s) || (s->engine152c_stream_pending&4))) {
        unknown_access(s,addr,value,size,true);return true;
    }
    unsigned b, o; uint32_t mask;
    if (!engine152c_register(s, addr, &b, &o, &mask)) { return false; }
    uint32_t *c = s->engine152c_config[0];
    if (size != 4 || !mask || (value & ~(uint64_t)mask) ||
        (!b && o == 8 && value && !s->engine152c_request_model) ||
        (!b && o == 0x14 && c[0x404 / 4] != 1) ||
        (!b && o == 4 && value && c[0x404 / 4] != 1) ||
        (!b && o == 0 && value && (c[0x404 / 4] != 1 || c[4 / 4] != 1)) ||
        (!b && o == 0x404 && !value && (c[0] || c[1])) ||
        (b && o == 0x50 && (s->backend_program_epoch_model ?
            (s->backend_program_cursor==64 || s->engine152c_stream_requested ||
             s->video_backend_drain_requested[0] || s->video_backend_drain_done[0] ||
             s->engine152c_stream_pending || video_raw_packet_blocks_producer(s)) : s->engine152c_fifo_words==64))) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (!b && o == 8 && value &&
        !(s->engine152c_stream_model && !c[0x52c/4] ? engine152c_stream_start(s) : engine152c_request_start(s))) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (!b && o==4 && value) { s->video_backend_locally_disabled[0]=false; }
    if (s->engine152c_stream_model) {
        if (!b && (o==0 || o==4) && value && s->engine152c_stream_requested) {
            unknown_access(s,addr,value,size,true);return true;
        }
        if (!b && o==8 && !value && s->engine152c_stream_requested) {
            s->video_backend_locally_disabled[0]=true;
            s->engine152c_stream_requested=false;s->engine152c_stream_cancels++;
        }
        if (!b && o==0x1c) {
            video_backend_drain_ack(s,0,value);
            if (s->engine152c_stream_pending & value & 4) {
                unsigned bit=s->engine152c_stream_last_bank*8+s->engine152c_stream_row*2;
                s->engine152c_stream_inputs_valid&=~(3u<<bit);
                s->engine152c_stream_acks++;s->engine152c_stream_row=(s->engine152c_stream_row+1)&3;
            }
            s->engine152c_stream_pending&=~value;
        }
        if (!b && o>=0x120 && o<0x160) {
            s->engine152c_stream_outputs_valid |= 1u<<((o-0x120)/4);
            if (s->video_raw_receiver_banks_model) {
                s->video_raw_receiver_fresh |= 1u<<((o-0x120)/4);
            }
        }
        if (!b && o>=0x220 && o<0x260) {
            s->engine152c_stream_inputs_valid |= 1u<<((o-0x220)/4);
        }
    }
    if (!b && o == 8 && !value && s->engine152c_request_pending) {
        s->engine152c_request_pending = false; s->engine152c_request_cancellations++;
    }
    if (!b && (o == 0 || o == 4) && value && s->engine152c_request_pending) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (!b && o == 0 && value) {
        s->engine152c_empty_resets++;
        if (s->backend_program_epoch_model) {
            s->backend_program_cursor=0;s->backend_program_fresh=true;s->backend_program_dirty=false;
            s->backend_program_reset_epochs++;
        }
    }
    if (b && o == 0x50) {
        if (s->backend_program_epoch_model) {
            if (s->backend_program_fresh) { s->engine152c_fifo_words=0;s->backend_program_fresh=false; }
            s->engine152c_fifo[s->backend_program_cursor++]=value;
            s->engine152c_fifo_words=s->backend_program_cursor;
            s->backend_program_words++;s->backend_program_dirty=true;
        } else { s->engine152c_fifo[s->engine152c_fifo_words++] = value; }
    }
    /* Original W1C cannot create pending bits. No pixel/reset IRQ is generated. */
    s->engine152c_config[b][o / 4] = !b && o == 0x1c ? 0 : value;
    s->engine152c_writes[b]++;
    if (s->engine152c_stream_model && !b && (o==0x18 || o==0x1c)) { engine152c_stream_irq_update(s); }
    fprintf(stderr, "Z9_152C_CONFIG bank=%u offset=%x value=%" PRIx64
        "; empty control/configuration only\n", b, o, value);
    return true;
}




void engine1544_copy_update_irq(NikonZ9State *s)
{
    if (s->engine1544_copy_irq) {
        qemu_set_irq(s->engine1544_copy_irq, s->engine1544_neutral_copy_model &&
            (s->engine1544_copy_pending & s->engine1544_config[0x20 / 4]));
    }
}


bool engine1544_copy_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!s->engine1544_neutral_copy_model || addr != 0x15440304) { return false; }
    uint32_t *c = s->engine1544_config;
    uint64_t source = c[0x58 / 4] | ((uint64_t)c[0x5c / 4] << 32);
    uint64_t target = c[0x64 / 4] | ((uint64_t)c[0x68 / 4] << 32);
    uint32_t w = c[0x48 / 4], h = c[0x4c / 4], pitch = c[0x60 / 4];
    uint64_t row = (uint64_t)w * 12 / 8, bytes = (uint64_t)pitch * h;
    /* Only the observed format2 -> format2 path, disabled filters, unity
     * gains and equal packed row spans. Register6c is NOT output stride.
     * The source is actual RAM, even for a zero-valued input. Upstream
     * auxiliary production is a separate, currently unverified contract. */
    if (size != 4 || value != 1 || s->engine1544_copy_pending ||
        c[0x40 / 4] != 2 || c[0x44 / 4] != 2 ||
        !w || !h || (w & 1) || (h & 1) ||
        row != pitch || (pitch & 15) || !bytes || bytes > 128 * KiB ||
        c[0x6c / 4] || c[0x70 / 4] || c[0x8c / 4] || c[0x124 / 4] ||
        c[0x74 / 4] != 0x100 || c[0x78 / 4] != 0x100 || c[0x7c / 4] != 0x100 ||
        c[0x80 / 4] != 0x4000 || c[0x84 / 4] != 0x4000 || c[0x88 / 4] != 0x4000 ||
        c[0] || c[0x300 / 4] || c[0x308 / 4] || c[0x30c / 4] ||
        c[0x310 / 4] || c[0x314 / 4] ||
        (source & 31) || (target & 31) ||
        source < UINT64_C(0x840000000) || target < UINT64_C(0x840000000) ||
        source > UINT64_C(0x900000000) - bytes || target > UINT64_C(0x900000000) - bytes ||
        !dma_ram_range(s, source, bytes) || !dma_ram_range(s, target, bytes) ||
        (source < target + bytes && target < source + bytes)) {
        unknown_access(s, addr, value, size, true); return true;
    }
    uint8_t *buffer = g_try_malloc(bytes);
    if (!buffer) { unknown_access(s, addr, value, size, true); return true; }
    if (address_space_read(&address_space_memory, source, MEMTXATTRS_UNSPECIFIED,
            buffer, bytes) != MEMTX_OK) {
        g_free(buffer); unknown_access(s, addr, value, size, true); return true;
    }
    uint64_t hash = UINT64_C(14695981039346656037), nonzero = 0;
    for (uint64_t i = 0; i < bytes; i++) {
        hash = (hash ^ buffer[i]) * UINT64_C(1099511628211); nonzero += buffer[i] != 0;
    }
    if (address_space_write(&address_space_memory, target, MEMTXATTRS_UNSPECIFIED,
            buffer, bytes) != MEMTX_OK ||
        address_space_read(&address_space_memory, target, MEMTXATTRS_UNSPECIFIED,
            buffer, bytes) != MEMTX_OK) {
        g_free(buffer); unknown_access(s, addr, value, size, true); return true;
    }
    uint64_t readback = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < bytes; i++) {
        readback = (readback ^ buffer[i]) * UINT64_C(1099511628211);
    }
    g_free(buffer);
    if (hash != readback) { unknown_access(s, addr, value, size, true); return true; }
    s->engine1544_copy_jobs++; s->engine1544_copy_bytes += bytes;
    s->engine1544_copy_source = source; s->engine1544_copy_target = target;
    s->engine1544_copy_hash = hash; s->engine1544_copy_readback = readback;
    s->engine1544_copy_nonzero = nonzero;
    /* Original304 caller waits flag10; the registered callback maps cause
     * bit2 to flag10. Bit0 is a different phase, bits1/3 are errors. */
    s->engine1544_copy_pending = 4;
    engine1544_copy_update_irq(s);
    fprintf(stderr, "Z9_1544_NEUTRAL_COPY source=%" PRIx64 " target=%" PRIx64
        " bytes=%" PRIu64 " fnv64=%" PRIx64 " nonzero=%" PRIu64
        "; actual RAM copy, bit2 completion, auxiliary source producer unverified\n",
        source, target, bytes, hash, nonzero);
    return true;
}


bool engine1544_config_register(NikonZ9State *s, hwaddr addr, unsigned *off, uint32_t *mask)
{
    if (!s->engine1544_config_model || addr < 0x15440000 || addr >= 0x15440400) { return false; }
    *off = addr - 0x15440000; *mask = 0;
    if (*off & 3) { return true; }
    switch (*off) {
    case 0: case 4: case 0x300: case 0x304: case 0x310: case 0x314: *mask = 1; break;
    case 0x20: case 0x2c: *mask = UINT32_MAX; break;
    case 0x308: case 0x30c: *mask = 3; break;
    case 0x40: *mask = 0x3; break;
    case 0x44: *mask = 0x3; break;
    case 0x48: *mask = 0x3ffe; break;
    case 0x4c: *mask = 0x1ffe; break;
    case 0x58: *mask = 0xffffffff; break;
    case 0x5c: *mask = 0xf; break;
    case 0x60: *mask = 0x17ff0; break;
    case 0x64: *mask = 0xffffffff; break;
    case 0x68: *mask = 0xf; break;
    case 0x6c: *mask = 0x3ff; break;
    case 0x70: *mask = 0x1; break;
    case 0x74: *mask = 0x7ff; break;
    case 0x78: *mask = 0x7ff; break;
    case 0x7c: *mask = 0x7ff; break;
    case 0x80: *mask = 0x7fff; break;
    case 0x84: *mask = 0x7fff; break;
    case 0x88: *mask = 0x7fff; break;
    case 0x8c: *mask = 0x1; break;
    case 0x124: *mask = UINT32_MAX; break;
    case 0x318: *mask = 0xffffffff; break;
    case 0x31c: *mask = 0xfff; break;
    case 0x320: *mask = 0xffffffff; break;
    case 0x324: *mask = 0xffffffff; break;
    case 0x328: *mask = 0x3; break;
    case 0x32c: *mask = 0xffffffff; break;
    case 0x330: *mask = 0xfff; break;
    case 0x334: *mask = 0xffffffff; break;
    case 0x338: *mask = 0xffffffff; break;
    case 0x33c: *mask = 0x3; break;
    default: break;
    }
    return true;
}


bool engine1544_config_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    unsigned o; uint32_t mask;
    if (!engine1544_config_register(s, addr, &o, &mask)) { return false; }
    if (size != 4 || !mask) { unknown_access(s, addr, 0, size, false); *value = 0; return true; }
    if (o == 0x2c) { *value = s->engine1544_copy_pending; }
    else { *value = (o == 4 || o == 0x304) ? 0 : s->engine1544_config[o / 4]; }
    return true;
}


bool engine1544_config_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    unsigned o; uint32_t mask;
    if (!engine1544_config_register(s, addr, &o, &mask)) { return false; }
    if (size != 4 || !mask || (value & ~(uint64_t)mask) || (o == 0x304 && value) || (o == 0x124 && value) ||
        (o == 4 && value && (s->engine1544_config[0] || s->engine1544_config[0x300 / 4]))) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (s->engine1544_copy_pending && o != 0x20 && o != 0x2c) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (o == 4 && value) { s->engine1544_empty_resets++; }
    if (o == 0x2c) {
        uint32_t cleared = s->engine1544_copy_pending & value;
        s->engine1544_copy_pending &= ~value;
        if (cleared) { s->engine1544_copy_acks++; }
        else { s->engine1544_empty_w1cs++; }
    }
    s->engine1544_config[o / 4] = (o == 4 || o == 0x2c) ? 0 : value;
    s->engine1544_writes++;
    engine1544_copy_update_irq(s);
    fprintf(stderr, "Z9_1544_CONFIG offset=%x value=%" PRIx64 "; sparse params/gates only, no processing\n", o, value);
    return true;
}



/* The two original driver ports retain independent state. Only the
 * completed151 producer is shared; the same frame cannot be replayed on
 * another port. Bank0 remains strict unless explicitly enabled. */
bool raw_transport_bank(NikonZ9State *s, hwaddr addr, unsigned *bank, hwaddr *base)
{
    if (addr >= 0x15400000 && addr < 0x1540042c) {
        *bank = 1; *base = 0x15400000; return true;
    }
    if (s->engine1540_alternate_bank_model && addr >= 0x153c0000 && addr < 0x153c042c) {
        *bank = 0; *base = 0x153c0000; return true;
    }
    return false;
}


bool engine1540_descriptor_address(NikonZ9State *s, hwaddr addr, unsigned *i, uint32_t *mask, unsigned *bank)
{
    hwaddr base;
    if (!s->engine1540_descriptors_model || !raw_transport_bank(s, addr, bank, &base) ||
        addr < base + 0x1a4 || addr >= base + 0x1cc) { return false; }
    unsigned off = addr - base - 0x1a4;
    *i = off / 4; *mask = 0;
    if (off & 3) { return true; }
    *mask = (*i == 0 || *i == 5) ? 3 : (*i == 1 || *i == 6) ? 0xfff : UINT32_MAX;
    return true;
}


bool engine1540_descriptor_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    unsigned i, bank; uint32_t mask;
    if (!engine1540_descriptor_address(s, addr, &i, &mask, &bank)) { return false; }
    if (size != 4 || !mask) { unknown_access(s, addr, 0, size, false); *value = 0; return true; }
    *value = s->raw_transport[bank].descriptors[i]; return true;
}



bool engine1540_parameter_address(NikonZ9State *s, hwaddr addr, unsigned *off, uint32_t *mask, unsigned *bank)
{
    hwaddr base;
    if (!s->engine1540_parameters_model || !raw_transport_bank(s, addr, bank, &base) ||
        addr < base + 0x40) { return false; }
    *off = addr - base; *mask = 0;
    if (*off & 3) { return true; }
    switch (*off) {
    case 0x40: *mask = 0x7003f; break;
    case 0x44: *mask = 0x70003; break;
    case 0x48: *mask = 0x3; break;
    case 0x4c: *mask = 0x7fff; break;
    case 0x50: *mask = 0x7fff; break;
    case 0x54: *mask = 0xfffffff; break;
    case 0x58: *mask = 0x3fff; break;
    case 0x5c: *mask = 0x3fff; break;
    case 0x60: *mask = 0x3fff; break;
    case 0x64: *mask = 0x3fff; break;
    case 0x68: *mask = 0x3fff; break;
    case 0x6c: *mask = 0x3fff; break;
    case 0x70: *mask = 0x3fff; break;
    case 0x74: *mask = 0x3fff; break;
    case 0x78: *mask = 0x3fff; break;
    case 0x7c: *mask = 0x3fff; break;
    case 0x80: *mask = 0x3fff; break;
    case 0x84: *mask = 0x3fff; break;
    case 0x88: *mask = 0x3fff; break;
    case 0x8c: *mask = 0x3fff; break;
    case 0x90: *mask = 0x3fff; break;
    case 0x94: *mask = 0x3fff; break;
    case 0x98: *mask = 0xf; break;
    case 0x9c: *mask = 0xf; break;
    case 0xa0: *mask = 0xf; break;
    case 0xa4: *mask = 0xf; break;
    case 0xa8: *mask = 0xf; break;
    case 0xac: *mask = 0xf; break;
    case 0xb0: *mask = 0xf; break;
    case 0xb4: *mask = 0xf; break;
    case 0xb8: *mask = 0xf; break;
    case 0xbc: *mask = 0xf; break;
    case 0xc0: *mask = 0xf; break;
    case 0xc4: *mask = 0xf; break;
    case 0xc8: *mask = 0xf; break;
    case 0xcc: *mask = 0xf; break;
    case 0xd0: *mask = 0xf; break;
    case 0xd4: *mask = 0x1fffffff; break;
    case 0xd8: *mask = 0x3fff; break;
    case 0xdc: *mask = 0x3fff; break;
    case 0xe0: *mask = 0x3fff; break;
    case 0xe4: *mask = 0x3fff; break;
    case 0xe8: *mask = 0x3fff; break;
    case 0xec: *mask = 0x3fff; break;
    case 0xf0: *mask = 0x3fff; break;
    case 0xf4: *mask = 0x3fff; break;
    case 0xf8: *mask = 0x3fff; break;
    case 0xfc: *mask = 0x3fff; break;
    case 0x100: *mask = 0x3fff; break;
    case 0x104: *mask = 0x3fff; break;
    case 0x108: *mask = 0x3fff; break;
    case 0x10c: *mask = 0x3fff; break;
    case 0x110: *mask = 0x3fff; break;
    case 0x114: *mask = 0xf; break;
    case 0x118: *mask = 0xf; break;
    case 0x11c: *mask = 0xf; break;
    case 0x120: *mask = 0xf; break;
    case 0x124: *mask = 0xf; break;
    case 0x128: *mask = 0xf; break;
    case 0x12c: *mask = 0xf; break;
    case 0x130: *mask = 0xf; break;
    case 0x134: *mask = 0xf; break;
    case 0x138: *mask = 0xf; break;
    case 0x13c: *mask = 0xf; break;
    case 0x140: *mask = 0xf; break;
    case 0x144: *mask = 0xf; break;
    case 0x148: *mask = 0xf; break;
    case 0x14c: *mask = 0xf; break;
    case 0x150: *mask = 0xf; break;
    case 0x154: *mask = 0xf; break;
    case 0x158: *mask = 0xf; break;
    case 0x15c: *mask = 0xf; break;
    case 0x160: *mask = 0xf; break;
    case 0x164: *mask = 0xf; break;
    case 0x168: *mask = 0xf; break;
    case 0x16c: *mask = 0xf; break;
    case 0x170: *mask = 0xf; break;
    case 0x174: *mask = 0xf; break;
    case 0x178: *mask = 0xf; break;
    case 0x17c: *mask = 0xf; break;
    case 0x180: *mask = 0xf; break;
    case 0x184: *mask = 0x1; break;
    case 0x188: *mask = 0xf; break;
    case 0x18c: *mask = 0xff; break;
    case 0x190: *mask = 0x1fffffff; break;
    case 0x1a0: *mask = 0x1; break;
    case 0x1d8: *mask = 0xffffffff; break;
    case 0x1dc: *mask = 0xff; break;
    case 0x200: *mask = 0x3fff3fff; break;
    case 0x204: *mask = 0x3fff3fff; break;
    case 0x208: *mask = 0x3fff3fff; break;
    case 0x20c: *mask = 0x3fff3fff; break;
    case 0x210: *mask = 0x3fff3fff; break;
    case 0x214: *mask = 0x3fff3fff; break;
    case 0x218: *mask = 0x3fff3fff; break;
    case 0x21c: *mask = 0x3fff3fff; break;
    case 0x220: *mask = 0x3fff3fff; break;
    case 0x224: *mask = 0x3fff3fff; break;
    case 0x228: *mask = 0x3fff3fff; break;
    case 0x22c: *mask = 0x3fff3fff; break;
    case 0x230: *mask = 0x3fff3fff; break;
    case 0x234: *mask = 0x3fff3fff; break;
    case 0x238: *mask = 0x3fff3fff; break;
    case 0x23c: *mask = 0x3fff3fff; break;
    case 0x240: *mask = 0x3fff3fff; break;
    case 0x244: *mask = 0x3fff3fff; break;
    case 0x248: *mask = 0x3fff3fff; break;
    case 0x24c: *mask = 0x3fff3fff; break;
    case 0x250: *mask = 0x3fff3fff; break;
    case 0x254: *mask = 0x3fff3fff; break;
    case 0x258: *mask = 0x3fff3fff; break;
    case 0x25c: *mask = 0x3fff3fff; break;
    case 0x260: *mask = 0x3fff3fff; break;
    case 0x264: *mask = 0x3fff3fff; break;
    case 0x268: *mask = 0x3fff3fff; break;
    case 0x26c: *mask = 0x3fff3fff; break;
    case 0x270: *mask = 0x3fff3fff; break;
    case 0x274: *mask = 0x3fff3fff; break;
    case 0x278: *mask = 0x3fff3fff; break;
    case 0x27c: *mask = 0x3fff3fff; break;
    case 0x280: *mask = 0x3fff3fff; break;
    case 0x284: *mask = 0x3fff3fff; break;
    case 0x288: *mask = 0x3fff3fff; break;
    case 0x28c: *mask = 0x3fff3fff; break;
    case 0x290: *mask = 0x3fff3fff; break;
    case 0x294: *mask = 0x3fff3fff; break;
    case 0x298: *mask = 0x3fff3fff; break;
    case 0x29c: *mask = 0x3fff3fff; break;
    case 0x2a0: *mask = 0x3fff3fff; break;
    case 0x2a4: *mask = 0x3fff3fff; break;
    case 0x2a8: *mask = 0x3fff3fff; break;
    case 0x2ac: *mask = 0x3fff3fff; break;
    case 0x2b0: *mask = 0x3fff3fff; break;
    case 0x2b4: *mask = 0x3fff3fff; break;
    case 0x2b8: *mask = 0x3fff3fff; break;
    case 0x2bc: *mask = 0x3fff3fff; break;
    case 0x2c0: *mask = 0x3fff3fff; break;
    case 0x2c4: *mask = 0x3fff3fff; break;
    case 0x2c8: *mask = 0x3fff3fff; break;
    case 0x2cc: *mask = 0x3fff3fff; break;
    case 0x2d0: *mask = 0x3fff3fff; break;
    case 0x2d4: *mask = 0x3fff3fff; break;
    case 0x2d8: *mask = 0x3fff3fff; break;
    case 0x2dc: *mask = 0x3fff3fff; break;
    case 0x2e0: *mask = 0x3fff3fff; break;
    case 0x2e4: *mask = 0x3fff3fff; break;
    case 0x2e8: *mask = 0x3fff3fff; break;
    case 0x2ec: *mask = 0x3fff3fff; break;
    case 0x2f0: *mask = 0x3fff3fff; break;
    case 0x2f4: *mask = 0x3fff3fff; break;
    case 0x2f8: *mask = 0x3fff3fff; break;
    case 0x2fc: *mask = 0x3fff3fff; break;
    case 0x300: *mask = 0x3fff3fff; break;
    case 0x304: *mask = 0x3fff3fff; break;
    case 0x308: *mask = 0x3fff3fff; break;
    case 0x30c: *mask = 0x3fff3fff; break;
    case 0x310: *mask = 0x3fff3fff; break;
    case 0x314: *mask = 0x3fff3fff; break;
    case 0x318: *mask = 0x3fff3fff; break;
    case 0x31c: *mask = 0x3fff3fff; break;
    case 0x320: *mask = 0x3fff3fff; break;
    case 0x324: *mask = 0x3fff3fff; break;
    case 0x328: *mask = 0x3fff3fff; break;
    case 0x32c: *mask = 0x3fff3fff; break;
    case 0x330: *mask = 0x3fff3fff; break;
    case 0x334: *mask = 0x3fff3fff; break;
    case 0x338: *mask = 0x3fff3fff; break;
    case 0x33c: *mask = 0x3fff3fff; break;
    case 0x340: *mask = 0x3fff3fff; break;
    case 0x344: *mask = 0x3fff3fff; break;
    case 0x348: *mask = 0x3fff3fff; break;
    case 0x34c: *mask = 0x3fff3fff; break;
    case 0x350: *mask = 0x3fff3fff; break;
    case 0x354: *mask = 0x3fff3fff; break;
    case 0x358: *mask = 0x3fff3fff; break;
    case 0x35c: *mask = 0x3fff3fff; break;
    case 0x360: *mask = 0x3fff3fff; break;
    case 0x364: *mask = 0x3fff3fff; break;
    case 0x368: *mask = 0x3fff3fff; break;
    case 0x36c: *mask = 0x3fff3fff; break;
    case 0x370: *mask = 0x3fff3fff; break;
    case 0x374: *mask = 0x3fff3fff; break;
    case 0x378: *mask = 0x3fff3fff; break;
    case 0x37c: *mask = 0x3fff3fff; break;
    case 0x380: *mask = 0x3fff3fff; break;
    case 0x384: *mask = 0x3fff3fff; break;
    case 0x388: *mask = 0x3fff3fff; break;
    case 0x38c: *mask = 0x3fff3fff; break;
    case 0x390: *mask = 0x3fff3fff; break;
    case 0x394: *mask = 0x3fff3fff; break;
    case 0x398: *mask = 0x3fff3fff; break;
    case 0x39c: *mask = 0x3fff3fff; break;
    case 0x3a0: *mask = 0x3fff3fff; break;
    case 0x3a4: *mask = 0x3fff3fff; break;
    case 0x3a8: *mask = 0x3fff3fff; break;
    case 0x3ac: *mask = 0x3fff3fff; break;
    case 0x3b0: *mask = 0x3fff3fff; break;
    case 0x3b4: *mask = 0x3fff3fff; break;
    case 0x3b8: *mask = 0x3fff3fff; break;
    case 0x3bc: *mask = 0x3fff3fff; break;
    case 0x3c0: *mask = 0x3fff3fff; break;
    case 0x3c4: *mask = 0x3fff3fff; break;
    case 0x3c8: *mask = 0x3fff3fff; break;
    case 0x3cc: *mask = 0x3fff3fff; break;
    case 0x3d0: *mask = 0x3fff3fff; break;
    case 0x3d4: *mask = 0x3fff3fff; break;
    case 0x3d8: *mask = 0x3fff3fff; break;
    case 0x3dc: *mask = 0x3fff3fff; break;
    case 0x3e0: *mask = 0x3fff3fff; break;
    case 0x3e4: *mask = 0x3fff3fff; break;
    case 0x3e8: *mask = 0x3fff3fff; break;
    case 0x3ec: *mask = 0x3fff3fff; break;
    case 0x3f0: *mask = 0x3fff3fff; break;
    case 0x3f4: *mask = 0x3fff3fff; break;
    case 0x3f8: *mask = 0x3fff3fff; break;
    case 0x3fc: *mask = 0x3fff3fff; break;
    case 0x400: *mask = 0xffffffff; break;
    case 0x404: *mask = 0xf; break;
    case 0x408: *mask = 0xffff; break;
    case 0x420: *mask = 0xffffffff; break;
    case 0x424: *mask = 0xf; break;
    case 0x428: *mask = 0xffff; break;
    default: break;
    }
    return true;
}


bool engine1540_parameter_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    unsigned off, bank; uint32_t mask;
    if (!engine1540_parameter_address(s, addr, &off, &mask, &bank)) { return false; }
    if (size != 4 || !mask) { unknown_access(s, addr, 0, size, false); *value = 0; return true; }
    /* Share44 with the existing boot/reset shadow; never fork its storage. */
    *value = off == 0x44 ? s->engine_pair_init[bank][2] : s->raw_transport[bank].parameters[off / 4]; return true;
}


bool engine1540_parameter_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    unsigned off, bank; uint32_t mask;
    if (!engine1540_parameter_address(s, addr, &off, &mask, &bank)) { return false; }
    if (size != 4 || !mask || (value & ~(uint64_t)mask)) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (s->raw_transport[bank].frame_pending || s->engine1540_waiting[bank]) { unknown_access(s, addr, value, size, true); return true; }
    if (off == 0x44) { s->engine_pair_init[bank][2] = value; }
    s->raw_transport[bank].parameters[off / 4] = value; s->raw_transport[bank].parameter_writes++;
    static const unsigned request_fields[] = {0x40,0x4c,0x50,0xd4,0x400,0x404,0x408,0x420,0x424,0x428};
    for (unsigned i=0;i<ARRAY_SIZE(request_fields);i++) {
        if (off==request_fields[i]) { s->raw_transport[bank].reprogram_fields |= 1u<<i; }
    }
    fprintf(stderr, "Z9_1540_PARAMETER offset=%x value=%" PRIx64 "; sparse params/LUT only, no processing\n", off, value);
    return true;
}




void engine1540_frame_update_irq(NikonZ9State *s, unsigned bank)
{
    if (s->raw_transport[bank].frame_irq) {
        qemu_set_irq(s->raw_transport[bank].frame_irq, s->engine1540_frame_pass_model &&
            (s->raw_transport[bank].frame_pending & s->raw_transport[bank].subscription));
    }
}


bool engine1540_frame_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    unsigned bank; hwaddr base;
    if (!s->engine1540_frame_pass_model || !raw_transport_bank(s, addr, &bank, &base) ||
        (addr != base + 0x194 && addr != base + 0x198 && addr != base + 0x19c)) { return false; }
    /* Original 40c245c0 -> driver+28 -> request+e0 -> 40e89174
     * carries 198 into the RAW owner's valid byte length. Native522 ties
     * that owner's pointer to this actual, fully read-back DMA target.
     * First/third results remain zero in this bounded neutral mode;
     * active auxiliary analysis and physical entropy coding are unproved. */
    if (size != 4 || !s->raw_transport[bank].frame_jobs ||
        s->raw_transport[bank].parameters[0x184 / 4] || s->raw_transport[bank].parameters[0x188 / 4] ||
        s->raw_transport[bank].parameters[0x18c / 4] || s->raw_transport[bank].parameters[0x190 / 4]) {
        unknown_access(s, addr, 0, size, false); *value = 0; return true;
    }
    *value = addr == base + 0x198 ? s->raw_transport[bank].frame_result_bytes : 0;
    return true;
}


/* Original Z9/ZR parameter leaves emit mode10009, control2 and budget0
 * for the equal packed14 conversion selected by the RAW fallback wrapper.
 * This is a memory-input operation, not a sensor exposure or a new151 frame.
 * Read the programmed RAM, including padding; never regenerate it from the
 * host Bayer image, apply the F0 encoder, or advance capture freshness.
 * Only this observed identity format pair is implemented. */
bool engine1540_packed_conversion(NikonZ9State *s, unsigned bank)
{
    Ex7RawTransport *t = &s->raw_transport[bank];
    const uint32_t *p = t->parameters;
    uint32_t w = p[0x4c / 4], h = p[0x50 / 4], pitch = p[0x408 / 4];
    uint64_t bytes = (uint64_t)pitch * h;
    uint64_t source = p[0x400 / 4] | ((uint64_t)p[0x404 / 4] << 32);
    uint64_t target = p[0x420 / 4] | ((uint64_t)p[0x424 / 4] << 32);
    if (t->frame_pending || s->engine1540_waiting[bank] ||
        s->raw_transport[1-bank].frame_pending || s->engine1540_waiting[1-bank] ||
        p[0x40 / 4] != 0x10009 || s->engine_pair_init[bank][2] != 2 ||
        p[0x48 / 4] || p[0x1a0 / 4] || p[0xd4 / 4] ||
        p[0x184 / 4] || p[0x188 / 4] || p[0x18c / 4] || p[0x190 / 4] ||
        p[0x1d8 / 4] || p[0x1dc / 4] || !w || !h || ((w | h) & 1) ||
        w > NIKON_RAW_MAX_DIMENSION || h > NIKON_RAW_MAX_DIMENSION ||
        (uint64_t)w * h > NIKON_RAW_MAX_SAMPLES || !bytes || bytes > 128 * MiB ||
        pitch != p[0x428 / 4] ||
        pitch != ((((uint64_t)w * 14 + 7) / 8 + 31) & ~UINT64_C(31)) ||
        (source & 31) || (target & 31) ||
        source < UINT64_C(0x840000000) || target < UINT64_C(0x840000000) ||
        source > UINT64_C(0x900000000) - bytes || target > UINT64_C(0x900000000) - bytes ||
        !dma_ram_range(s, source, bytes) || !dma_ram_range(s, target, bytes) ||
        (source < target + bytes && target < source + bytes)) {
        return false;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(t->descriptors); i++) {
        unsigned lane = i % 5;
        if (t->descriptors[i] != (lane == 0 ? 2 : lane == 1 ? 0xff : 0)) {
            return false;
        }
    }
    uint8_t *buffer = g_try_malloc(bytes);
    if (!buffer) { return false; }
    if (address_space_read(&address_space_memory, source, MEMTXATTRS_UNSPECIFIED,
                           buffer, bytes) != MEMTX_OK) {
        g_free(buffer); return false;
    }
    uint64_t hash = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < bytes; i++) { hash = (hash ^ buffer[i]) * UINT64_C(1099511628211); }
    if (address_space_write(&address_space_memory, target, MEMTXATTRS_UNSPECIFIED,
                            buffer, bytes) != MEMTX_OK ||
        address_space_read(&address_space_memory, target, MEMTXATTRS_UNSPECIFIED,
                           buffer, bytes) != MEMTX_OK) {
        g_free(buffer); return false;
    }
    uint64_t readback = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < bytes; i++) { readback = (readback ^ buffer[i]) * UINT64_C(1099511628211); }
    g_free(buffer);
    if (hash != readback) { return false; }
    t->frame_jobs++; t->frame_bytes += bytes;
    t->conversion_jobs++; t->conversion_bytes += bytes; t->last_conversion = true;
    t->reprogram_fields = 0;
    /* frame_frame is the last consumed151 generation. Keep its ownership
     * guard across conversion so an already encoded frame cannot be reused. */
    t->frame_source = source; t->frame_target = target;
    t->frame_hash = hash; t->frame_readback = readback;
    t->frame_result_bytes = bytes; t->frame_pending = 0x100;
    engine1540_frame_update_irq(s, bank);
    fprintf(stderr, "Z9_1540_PACKED_CONVERSION bank=%u source=%" PRIx64
        " target=%" PRIx64 " bytes=%" PRIu64 " fnv64=%" PRIx64
        "; actual RAM identity copy, no new sensor frame or compression\n",
        bank, source, target, bytes, hash);
    return true;
}


/* Native641/643 reprogram all RAW fields and submit the same source/target.
 * This is a codec job, not another exposure. Restrict the retained-source
 * path to the latest completed 151 generation and verify its entire RAM
 * hash before encoding; a queued producer still takes precedence at START. */
int engine1540_reencode_owner(NikonZ9State *s, unsigned bank, uint64_t source, uint64_t target)
{
    /* A bare repeated START is not a new descriptor. Every required field
     * must have been reprogrammed after the previous completed command. */
    if (s->raw_transport[bank].reprogram_fields != 0x3ff) { return -1; }
    if (!s->engine1540_lossless14_model || s->engine151_capture_waiting ||
        s->engine151_active[0] || s->engine151_capture_pending ||
        s->engine151_pending[0]) { return -1; }
    for (unsigned j=0;j<ARRAY_SIZE(s->engine151_owned_raw);j++) {
        const Ex7OwnedRaw *owned=&s->engine151_owned_raw[j];
        const uint32_t *p=s->raw_transport[bank].parameters;
        if (owned->frame && owned->acknowledged && owned->address==source &&
            owned->geometry==(p[0x4c/4] | (p[0x50/4]<<16)) &&
            owned->pitch==p[0x408/4] && owned->bytes==(uint64_t)p[0x408/4]*p[0x50/4]) { return j; }
    }
    return -1;
}


bool engine1540_transfer(NikonZ9State *s, unsigned bank, bool validate_only, bool future)
{
    uint32_t *p = s->raw_transport[bank].parameters;
    uint64_t source = p[0x400 / 4] | ((uint64_t)p[0x404 / 4] << 32);
    uint64_t target = p[0x420 / 4] | ((uint64_t)p[0x424 / 4] << 32);
    uint32_t w = p[0x4c / 4], h = p[0x50 / 4], pitch = p[0x408 / 4];
    uint64_t bytes = (uint64_t)pitch * h;
    bool routes = true;
    for (unsigned i = 0; i < ARRAY_SIZE(s->raw_transport[bank].descriptors); i++) {
        unsigned lane = i % 5;
        if (s->raw_transport[bank].descriptors[i] != (lane == 0 ? 2 : lane == 1 ? 0xff : 0)) { routes = false; }
    }
    /* Consume one completed, acknowledged151 full RAW side output. Never
     * synthesize the source from the host input/cache or alias unresolved
     * codec endpoints. Command14 is not a start prerequisite: native493
     * requests data8 with14=0. Its physical role remains unverified. */
    uint32_t *up=s->engine151_config[0];
    uint64_t producer=future ? (up[0x4c0/4] | ((uint64_t)up[0x4c4/4]<<32)) : s->engine151_raw_output_target;
    int retry = !future ? engine1540_reencode_owner(s,bank,source,target) : -1;
    bool consumed = MAX(s->raw_transport[0].frame_frame, s->raw_transport[1].frame_frame) >= s->engine151_raw_output_frame;
    bool reencode = !future && retry>=0 &&
        (consumed || source!=s->engine151_raw_output_target);
    const Ex7OwnedRaw *owned=reencode ? &s->engine151_owned_raw[retry] : NULL;
    if (owned) { producer=owned->address; }
    if (s->raw_transport[bank].frame_pending || !s->engine151_raw_output_model ||
        (!future && (!s->engine151_raw_output_jobs || s->engine151_capture_pending ||
         /* A later sensor DMA does not overwrite the independently owned
          * acknowledged151 output. Complete reprogramming, source identity
          * and whole-buffer hash below still prove a retained reencode. */
         (s->engine151_raw_output_frame != s->primary_d980_frames && !reencode) ||
         (consumed && !reencode))) ||
        s->raw_transport[1-bank].frame_pending || s->engine1540_waiting[1-bank] ||
        source != producer || !routes ||
        !s->primary_d980_packed14_model || s->primary_d980_cache_format != 1 ||
        p[0x40 / 4] != 0x10001 || s->engine_pair_init[bank][2] || p[0x48 / 4] || p[0x1a0 / 4] ||
        p[0x184 / 4] || p[0x188 / 4] || p[0x18c / 4] || p[0x190 / 4] ||
        p[0x1d8 / 4] || p[0x1dc / 4] || !w || !h || !bytes || bytes > (128U << 20) ||
        (w | (h << 16)) != (owned ? owned->geometry : s->engine151_config[0][0x4a0 / 4]) ||
        pitch != (owned ? owned->pitch : s->engine151_config[0][0x4d0 / 4]) || pitch != p[0x428 / 4] ||
        pitch != ((((uint64_t)w * 14 + 7) / 8 + 31) & ~UINT64_C(31)) ||
        p[0xd4 / 4] != bytes || (source & 31) || (target & 31) ||
        source < UINT64_C(0x840000000) || target < UINT64_C(0x840000000) ||
        source > UINT64_C(0x900000000) - bytes || target > UINT64_C(0x900000000) - bytes ||
        !dma_ram_range(s, source, bytes) || !dma_ram_range(s, target, bytes) ||
        (source < target + bytes && target < source + bytes)) {
        return false;
    }
    if (validate_only) { return true; }
    uint8_t *buffer = g_try_malloc(bytes);
    if (!buffer) { return false; }
    if (address_space_read(&address_space_memory, source, MEMTXATTRS_UNSPECIFIED, buffer, bytes) != MEMTX_OK) {
        g_free(buffer); return false;
    }
    uint64_t input_hash = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < bytes; i++) { input_hash = (input_hash ^ buffer[i]) * UINT64_C(1099511628211); }
    if (reencode && input_hash != owned->hash) {
        fprintf(stderr,"Z9_RAW_REENCODE_CHANGED bank=%u actual=%"PRIx64" expected=%"PRIx64"\n",
            bank,input_hash,owned->hash);
        g_free(buffer); return false;
    }
    uint64_t output_bytes=bytes;
    if (s->engine1540_lossless14_model) {
        /* Read-only Z9 C5.32/ZR C1.11 metadata inspection establishes F0
         * and four2048 seeds. Reused RdWing GPL encoder consumes this actual
         * acknowledged151 packed Bayer RAM, not the external source cache.
         * The existing full output reservation remains a hard capacity. */
        const uint16_t seeds[4]={2048,2048,2048,2048};
        uint8_t *encoded=g_try_malloc(bytes);size_t written=0;
        if (!encoded || !nikon_z8_lossless14_encode(buffer,bytes,w,h,pitch,
                seeds,encoded,bytes,&written)) {
            g_free(encoded);g_free(buffer);
            return false;
        }
        g_free(buffer);buffer=encoded;output_bytes=written;
    }
    uint64_t hash = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < output_bytes; i++) { hash = (hash ^ buffer[i]) * UINT64_C(1099511628211); }
    if (address_space_write(&address_space_memory, target, MEMTXATTRS_UNSPECIFIED, buffer, output_bytes) != MEMTX_OK ||
        address_space_read(&address_space_memory, target, MEMTXATTRS_UNSPECIFIED, buffer, output_bytes) != MEMTX_OK) {
        g_free(buffer); return false;
    }
    uint64_t readback = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < output_bytes; i++) { readback = (readback ^ buffer[i]) * UINT64_C(1099511628211); }
    g_free(buffer);
    if (hash != readback) { return false; }
    s->raw_transport[bank].frame_jobs++; s->raw_transport[bank].frame_bytes += output_bytes;
    s->raw_transport[bank].last_conversion = false;
    s->raw_transport[bank].frame_input_hash = input_hash;
    s->raw_transport[bank].reprogram_fields = 0;
    if (reencode) { s->raw_transport[bank].reencode_jobs++; }
    s->raw_transport[bank].frame_frame = owned ? owned->frame : s->engine151_raw_output_frame;
    s->raw_transport[bank].frame_source = source; s->raw_transport[bank].frame_target = target;
    s->raw_transport[bank].frame_hash = hash; s->raw_transport[bank].frame_readback = readback;
    /* Publish only the last successfully completed output, never a configured
     * capacity, cumulative total, guessed compression ratio or host file. */
    s->raw_transport[bank].frame_result_bytes = output_bytes;
    /* Actual registered callback40cb6a40/handler40cb74dc treats bit0 as
     * error; bit8 wakes the normal wait. Data and readback precede IRQ. */
    s->raw_transport[bank].frame_pending = 0x100;
    engine1540_frame_update_irq(s, bank);
    fprintf(stderr, "Z9_1540_FRAME_PASS source=%" PRIx64 " target=%" PRIx64
        " bytes=%" PRIu64 " frame=%" PRIu64 " fnv64=%" PRIx64
        "; %s, bit8 completion, physical codec unverified\n",
        source, target, output_bytes, s->raw_transport[bank].frame_frame, hash,
        s->engine1540_lossless14_model ? "F0 lossless14" : "packed14 RAM transport");
    return true;
}



/* The original worker submits, then waits for its hardware completion.
 * Queue only behind the already admitted matching151 future frame. Never
 * supply a software event or consume the last completed frame a second time. */
bool engine1540_frame_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    unsigned bank;hwaddr base;
    if (!s->engine1540_frame_pass_model || !raw_transport_bank(s,addr,&bank,&base) || addr!=base+8) { return false; }
    if (size!=4 || value!=1 || s->engine1540_waiting[bank]) { goto invalid; }
    if (s->raw_transport[bank].parameters[0x40 / 4] == 0x10009) {
        if (engine1540_packed_conversion(s, bank)) { return true; }
        goto invalid;
    }
    /* Native628 submits a new1540 request after ordered1510 reset has
     * cancelled the earlier wait. Its exact153 producer is still queued.
     * Admit that new request as a wait, never as a reuse of old RAW bytes.
     * Actual completion still requires fresh151 RAM and the original ACK. */
    unsigned producer_bank=s->engine151_capture_wait_bank;
    uint32_t *up=s->engine151_config[0];
    bool retained_producer=producer_bank<2 && s->engine151_capture_wait_cancels &&
        !s->engine151_capture_waiting && !s->engine151_active[0] &&
        !s->engine151_capture_pending && !s->engine151_pending[0] &&
        s->engine151_capture_wait_after==s->primary_d980_frames &&
        s->engine153_waiting[producer_bank] && !s->engine153_wait_failed[producer_bank] &&
        s->engine153_wait_after[producer_bank]==s->primary_d980_frames &&
        s->engine153_config[producer_bank][0xb4/4]==up[0x900/4] &&
        s->engine153_config[producer_bank][0xb0/4]==up[0x904/4];
    if (s->engine153_deferred_input_model &&
        ((s->engine151_capture_waiting && !s->engine151_capture_wait_failed &&
          s->engine151_active[0] && s->engine151_capture_wait_after==s->primary_d980_frames) ||
         retained_producer)) {
        if (!engine1540_transfer(s,bank,true,true)) { goto invalid; }
        s->engine1540_waiting[bank]=true;s->engine1540_wait_failed[bank]=false;
        s->engine1540_wait_after[bank]=s->primary_d980_frames;s->engine1540_wait_requests[bank]++;
        return true;
    }
    if (engine1540_transfer(s,bank,false,false)) { return true; }
invalid:
    fprintf(stderr,"Z9_RAW_START_REJECT bank=%u mode=%x programmed=%x raw_frame=%"PRIu64
        " consumed=%"PRIu64",%"PRIu64" pending151=%x active151=%u waiting151=%u"
        " waiting_raw=%u,%u source=%x:%x target=%x:%x\n",
        bank,s->raw_transport[bank].parameters[0x40/4],s->raw_transport[bank].reprogram_fields,
        s->engine151_raw_output_frame,s->raw_transport[0].frame_frame,s->raw_transport[1].frame_frame,
        s->engine151_pending[0],s->engine151_active[0],s->engine151_capture_waiting,
        s->engine1540_waiting[0],s->engine1540_waiting[1],
        s->raw_transport[bank].parameters[0x404/4],s->raw_transport[bank].parameters[0x400/4],
        s->raw_transport[bank].parameters[0x424/4],s->raw_transport[bank].parameters[0x420/4]);
    unknown_access(s,addr,value,size,true);return true;
}


void engine1540_wait_try(NikonZ9State *s)
{
    for (unsigned bank=0;bank<2;bank++) {
        if (!s->engine1540_waiting[bank] || s->engine1540_wait_failed[bank] ||
            s->engine151_capture_waiting || s->engine151_capture_pending ||
            s->engine151_raw_output_frame<=s->engine1540_wait_after[bank]) { continue; }
        /* An unrelated D980 buffer may arrive first. The matching151
         * request owns this output until ACK; validate its actual frame,
         * source, destination and fresh consumption, not global adjacency. */
        if (!engine1540_transfer(s,bank,false,false)) {
            s->engine1540_wait_failed[bank]=true;continue;
        }
        s->engine1540_waiting[bank]=false;s->engine1540_wait_completions[bank]++;
    }
}


bool engine1540_control_address(NikonZ9State *s, hwaddr addr, unsigned *off, unsigned *bank)
{
    hwaddr base;
    if (!s->engine1540_control_model || !raw_transport_bank(s, addr, bank, &base) ||
        (addr != base + 0x14 && addr != base + 0x20 && addr != base + 0x2c)) { return false; }
    *off = addr - base; return true;
}


bool engine1540_control_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    unsigned off, bank;
    if (!engine1540_control_address(s, addr, &off, &bank)) { return false; }
    if (size != 4) { unknown_access(s, addr, 0, size, false); *value = 0; return true; }
    *value = off == 0x14 ? s->raw_transport[bank].iface : off == 0x20 ? s->raw_transport[bank].subscription : s->raw_transport[bank].frame_pending;
    return true;
}


bool engine1540_control_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    unsigned off, bank;
    if (!engine1540_control_address(s, addr, &off, &bank)) { return false; }
    if (size != 4 || value > UINT32_MAX || (off == 0x14 && value > 1)) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (off == 0x14 && (s->raw_transport[bank].frame_pending || s->engine1540_waiting[bank])) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (off == 0x14) { s->raw_transport[bank].iface = value; }
    else if (off == 0x20) { s->raw_transport[bank].subscription = value; }
    else {
        uint32_t cleared = s->raw_transport[bank].frame_pending & value;
        s->raw_transport[bank].frame_pending &= ~value;
        if (cleared) { s->raw_transport[bank].frame_acks++; }
        else { s->raw_transport[bank].empty_w1cs++; }
    }
    engine1540_frame_update_irq(s, bank);
    s->raw_transport[bank].control_writes++;
    fprintf(stderr, "Z9_1540_CONTROL offset=%x value=%" PRIx64 "; interface/subscription/emptyW1C only, no processing\n", off, value);
    return true;
}


uint64_t unknown_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ9State *s = opaque;
    uint64_t task_global_value=0;
    if (task1500_global_pulse_access(s,addr,&task_global_value,size,false)) { return task_global_value; }
    unsigned task_ch;
    uint64_t engine15e2_value;
    if (engine15e2_config_read(s, addr, size, &engine15e2_value)) { return engine15e2_value; }
    uint64_t engine152c_value;
    if (engine152c_config_read(s, addr, size, &engine152c_value)) { return engine152c_value; }
    uint64_t engine1544_value;
    if (engine1544_config_read(s, addr, size, &engine1544_value)) { return engine1544_value; }
    uint64_t engine1540_value;
    if (engine1540_descriptor_read(s, addr, size, &engine1540_value)) { return engine1540_value; }
    if (engine1540_frame_read(s, addr, size, &engine1540_value)) { return engine1540_value; }
    if (engine1540_parameter_read(s, addr, size, &engine1540_value)) { return engine1540_value; }
    if (engine1540_control_read(s, addr, size, &engine1540_value)) { return engine1540_value; }
    uint64_t engine153_value;
    if (yuvcmp_config_access(s, addr, &engine153_value, size, false)) { return engine153_value; }
    engine153_value=0;
    if (wave5_access(s,addr,&engine153_value,size,false)) { return engine153_value; }
    if (video_processing_config_access(s,addr,&engine153_value,size,false)) { return engine153_value; }
    if (video_peripheral_access(s,addr,&engine153_value,size,false)) { return engine153_value; }
    if (engine1530_config_read(s, addr, size, &engine153_value)) { return engine153_value; }
    if (engine153_config_read(s, addr, size, &engine153_value)) { return engine153_value; }
    if (s->bootstrap_fixtures && s->service_controller_model &&
        s->service_controller_status_valid && addr == 0x0d150800c) {
        if (size != 4 || (addr & 3)) {
            unknown_access(s, addr, 0, size, false);
            return 0;
        }
        s->service_controller_status_reads++;
        return s->service_controller_status_input;
    }
    if (s->bootstrap_fixtures && s->low_service_ram_model &&
        s->low_service_status_valid && addr == 0x0c86a010) {
        if (size != 4 || (addr & 3)) {
            unknown_access(s, addr, 0, size, false);
            return 0;
        }
        s->low_service_status_reads++;
        return s->low_service_status_input;
    }
    if (s->bootstrap_fixtures && s->engine1524_mvd_model &&
        (addr == 0x1524002c || addr == 0x152401b4 || addr == 0x152401b8)) {
        if (size != 4 || (addr & 3)) {
            unknown_access(s, addr, 0, size, false);
            return 0;
        }
        if (addr == 0x1524002c) {
            return s->engine1524_status;
        }
        if (addr == 0x152401b4) {
            return (uint32_t)s->engine1524_result_pointer;
        }
        return (s->engine1524_result_pointer >> 32) & 0xf;
    }
    if (s->bootstrap_fixtures && s->task1500_control_model &&
        task1500_status_address(addr, &task_ch)) {
        if (size != 4) {
            unknown_access(s, addr, 0, size, false);
        }
        return 0; /* Explicit empty status: no task input/result producer. */
    }
    /* 40c1f444 reads retained +a0 before the unsupported +124 command.
     * No implicit reset value or neighboring metadata read is supplied. */
    if (s->bootstrap_fixtures && s->primary19d_config_model && size == 4 &&
        addr == 0x150c04a0 && (s->primary19d_config_valid & (UINT64_C(1) << 37))) {
        s->primary19d_config_reads++;
        return s->primary19d_config_words[37];
    }
    /* Native174: object19d base150c0400, getter40c1f634 reads +14c
     * and masks7f; wrapper40cb249c maps1/2/other to0/1/2. The producer
     * and field meaning remain unknown. Explicit input only, not reset,
     * retained config, Bayer/depth/compression or completed image status. */
    if (s->bootstrap_fixtures && s->primary_metadata14c_input_valid &&
        addr == 0x150c054c && size == 4) {
        s->primary_metadata14c_reads++;
        return s->primary_metadata14c_input;
    }
    if (s->bootstrap_fixtures && s->config1524_model &&
        s->config1524_control100_input_valid && addr == 0x15240100 && size == 4) {
        s->config1524_control100_reads++;
        return s->config1524_words[18];
    }
    uint64_t nor_value;
    if (nor_register_read(s, addr, size, &nor_value)) {
        return nor_value;
    }
    uint32_t config150d_mask;
    unsigned config150d_bank;
    uint32_t *config150d = config150d_word(s, addr, size, &config150d_mask, &config150d_bank);
    if (config150d) {
        return *config150d;
    }
    if (s->bootstrap_fixtures && s->config150d_model && s->engine150d_readback_valid &&
        size == 4 && !(addr & 3) && addr >= 0x150d1200 && addr <= 0x150d1210) {
        unsigned index = (addr - 0x150d1200) / 4;
        s->engine150d_readback_reads[index]++;
        return s->engine150d_readback[index];
    }
    unsigned aux_status_bank, aux_status_word;
    if (s->bootstrap_fixtures && s->event1508_aux_status_valid &&
        event_aux_status_index(addr, size, &aux_status_bank, &aux_status_word)) {
        s->event_aux_status_reads[aux_status_bank][aux_status_word]++;
        return s->event_aux_status[aux_status_bank][aux_status_word];
    }
    uint64_t control1380_value;
    if (s->event1508_aux_model && size == 4 && addr == 0x15085108) {
        return s->event_aux0_pending;
    }
    if (s->event1508_aux1_model && size == 4 && addr == 0x15085508) {
        return s->event_aux1_pending;
    }
    if (control1380_read(s, addr, size, &control1380_value)) {
        return control1380_value;
    }
    if (multi_counter_address(s, addr)) {
        uint64_t value;
        if (size == 4 && !(addr & 3) && multi_counter_read(s, addr, &value)) {
            return value;
        }
        unknown_access(s, addr, 0, size, false);
        return 0;
    }
    uint64_t adc_value;
    if (adc_read(s, addr, size, &adc_value)) {
        return adc_value;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540000) {
        return ARRAY_SIZE(s->graphics.fifo) - s->graphics.queued;
    }
    if (s->bootstrap_fixtures && size == 4) {
        switch (addr) {
        case 0x1554000c: return s->graphics.irq_mask;
        case 0x15540014: return s->graphics.pending;
        case 0x15540020:
            /* 4023b81c polls mask 0x2a4 after its finish barrier. Only the
             * all-idle state is established: accepted work is synchronous.
             * Busy bit assignments are unknown; partial/faulted streams
             * must not report idle or get a fabricated status mask. */
            if (!s->graphics.queued && !s->graphics.header && !s->graphics.image_pending &&
                !s->graphics.path_pending &&
                !s->graphics.clear_phase &&
                !s->graphics.queued2 && !s->graphics.phase2 &&
                !s->graphics.ring_pending && !s->graphics.fault &&
                !s->graphics.fault2 && !s->graphics.ring_fault) {
                return 0;
            }
            break;
        case 0x15540060: return ARRAY_SIZE(s->graphics.fifo2) - s->graphics.queued2;
        case 0x15540034:
            /* 40220758 reads capability bits2/3 into parameter11 bits16/17.
             * Explicit unmeasured zero capability input, not FIFO status. */
            fprintf(stderr, "Z9_FIXTURE graphics capability 15540034=0; unmeasured\n");
            return 0;
        case 0x15540070: return s->graphics.buffer70;
        case 0x15540074: return s->graphics.config74;
        case 0x15540078: return s->graphics.ring_pending;
        }
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540018) {
        /* Native 4026ec74/eccc setter/getter, two software-shadowed flags;
         * original caller 40221204 also writes bit2.
         * Initial zero is provisioned, not a measured silicon default. */
        return s->graphics_config18;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540080) {
        return s->graphics_config80;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x0d154248) {
        /* 402009e4 reads then ORs bits29..31. Retained request latch,
         * not a claim that the external engines have executed or are ready. */
        return s->peripheral_release8;
    }
    uint32_t usb_mask;
    uint32_t *zr_control = zr_control1782_word(s, addr, size, &usb_mask);
    if (zr_control) {
        /* ZR 40291648..402916a4 consumes inverted bit0 as card presence.
         * Empty-slot input is explicit and independent of retained setup;
         * a configuration write cannot attach a card or finish a transfer. */
        if (addr == 0x17a0000c && s->zr_sd_empty_fixture) {
            return (*zr_control & ~1u) | 1;
        }
        return *zr_control;
    }
    uint32_t *usb = usb_soc_word(s, addr, size, &usb_mask);
    if (usb) {
        return *usb;
    }
    uint32_t phy6_allowed;
    uint32_t *phy6 = usb_phy6_word(s, addr, size, &phy6_allowed);
    if (phy6) {
        return *phy6;
    }
    if (s->bootstrap_fixtures && size == 8 && !(addr & 7) &&
        addr >= 0x16807f00 && addr < 0x16807f40) {
        return s->general_dma_fill[(addr - 0x16807f00) / 8];
    }
    uint64_t i2c_value;
    if (i2c_read(s, addr, size, &i2c_value)) {
        return i2c_value;
    }
    uint64_t ipu_value;
    if (ipu_init_read(s, addr, size, &ipu_value)) {
        return ipu_value;
    }
    uint64_t dsp_boot_value = 0;
    if (dsp_boot_status_access(s, addr, &dsp_boot_value, size, false) ||
        dsp_boot_mailbox_access(s, addr, &dsp_boot_value, size, false)) {
        return dsp_boot_value;
    }
    int dsp_ch = dsp_init_channel(s, addr, size);
    if (dsp_ch >= 0) {
        return s->dsp_init[dsp_ch][(addr & 0xff) / 4];
    }
    uint32_t task_mask;
    uint32_t *task_word = task_1500_word(s, addr, size, &task_mask);
    if (task_word) {
        return *task_word;
    }
    uint32_t core1b_mask;
    uint32_t *core1b = core1b_word(s, addr, size, &core1b_mask);
    if (core1b) {
        return *core1b;
    }
    uint32_t stream_mask;
    uint32_t *stream_word = stream154c_word(s, addr, size, false, &stream_mask);
    if (stream_word) {
        return *stream_word;
    }
    uint64_t engine1518_value;
    if (s->pipeline_aux_zero_input && size == 4 && !(addr & 3) &&
        addr >= 0x150d3200 && addr <= 0x150d3210) {
        s->pipeline_aux_result_reads++;
        return 0; /* Original40c2212c..184 readers, explicit diagnostic input. */
    }
    if (s->pipeline_aux_zero_input && size == 4 && !(addr & 3) &&
        ((addr >= 0x150d4390 && addr <= 0x150d43a4) ||
         (addr >= 0x150d4490 && addr <= 0x150d449c) ||
         (addr >= 0x150d4588 && addr <= 0x150d459c))) {
        /* Original40c1bd4c result packet:16 result words packed as flags
         * and36-bit values. Explicit zero diagnostic, not pixel results. */
        s->pipeline_aux_result_reads++;
        return 0;
    }
    if (s->primary19bc_zero_results_input && size == 4 && !(addr & 3)) {
        for (unsigned bank = 0; bank < 2; bank++) {
            hwaddr result = primary19bc_bases[bank] + 0x100;
            if (addr >= result && addr < result + 0x30) {
                /* Explicit diagnostic input only. No reset-value claim and
                 * no invented pixel-derived result or completion event. */
                s->primary19bc_result_reads[bank]++;
                return 0;
            }
        }
    }
    if (s->raw_pipeline_model && addr >= 0x15c00000 && addr < 0x15c00c00 &&
        size == 4 && !(addr & 3)) {
        unsigned word = (addr - 0x15c00000) / 4;
        return s->raw_histogram[word / 256][word % 256];
    }
    if (engine1542_read(s, addr, size, &engine1518_value)) {
        return engine1518_value;
    }
    if (engine151_read(s, addr, size, &engine1518_value)) {
        return engine1518_value;
    }
    if (engine152_read(s, addr, size, &engine1518_value)) {
        return engine1518_value;
    }
    if (engine1518_read(s, addr, size, &engine1518_value)) {
        return engine1518_value;
    }
    uint32_t *engine_init = engine_init_word(s, addr, size);
    if (engine_init) {
        return *engine_init;
    }
    int dma_off = dma_extra_offset(addr, size);
    if (dma_off >= 0) {
        return dma_read(s, dma_off, size);
    }
    uint32_t *multi = multi_io_word(s, addr, size);
    if (multi) {
        return *multi;
    }
    uint32_t *gpio = gpio_irq_word(s, addr, size);
    if (gpio) {
        return *gpio;
    }
    uint64_t nand_value;
    if (nand_register_read(s, addr, size, &nand_value)) {
        return nand_value;
    }
    if (s->nand_fixture && addr == 0x17a00304 && size == 4) {
        return 0; /* virtual part present; no physical board presence claim */
    }
    unsigned word;
    int dma_ch = general_dma_channel(addr, size, &word);
    if (dma_ch >= 0) {
        return s->general_dma[dma_ch][word];
    }
    uint32_t *serial11 = serial11_config(s, addr, size);
    if (serial11) {
        return *serial11;
    }
    if (s->bootstrap_fixtures && addr == 0x17a0032c && size == 4) {
        return s->control_17a032c;
    }
    if (s->bootstrap_fixtures && addr == 0x17a00300 && size == 4) {
        return s->reset_17a0300;
    }
    uint64_t serial5_value = 0;
    if (serial5_audio_sample_access(s, addr, &serial5_value, size, false)) { return serial5_value; }
    if (serial5_audio_config_access(s, addr, &serial5_value, size, false)) { return serial5_value; }
    uint32_t *serial_config = serial5_config(s, addr, size);
    if (serial_config) {
        return *serial_config;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x0e001000 || addr == 0x0e00100c || addr == 0x0e001010)) {
        return s->multi_io_control[addr == 0x0e001000 ? 0 :
                                   addr == 0x0e00100c ? 1 : 2];
    }
    uint32_t *event_config = event_config_1508(s, addr, size);
    if (event_config) {
        return *event_config;
    }
    uint32_t event_field_mask;
    uint32_t *event_field = event_field_1508(s, addr, size, &event_field_mask);
    if (event_field) {
        return *event_field;
    }
    if (s->bootstrap_fixtures && size == 4 && !(addr & 3) &&
        addr >= 0x15080000 && addr <= 0x1508000c) {
        return s->event_global_1508[(addr - 0x15080000) / 4];
    }
    uint64_t *control = bus_control(s, addr, size);
    if (control) {
        return *control;
    }
    if (s->bootstrap_fixtures && addr == 0x15080044 && size == 4) {
        return s->event_mask_1508;
    }
    if (s->bootstrap_fixtures && addr == 0x15080048 && size == 4) {
        return s->event_pending_1508;
    }
    if (s->bootstrap_fixtures && s->event1508_global1_model &&
        addr == 0x1508006c && size == 4) {
        return s->event_global1_pending;
    }
    if (s->bootstrap_fixtures && s->event1508_global0_model &&
        addr == 0x15080054 && size == 4) {
        return s->event_global0_pending;
    }
    if (s->bootstrap_fixtures && size == 4 && !(addr & 3) &&
        addr >= 0x1508008c && addr <= 0x150800cc) {
        return s->event_mode_1508[(addr - 0x1508008c) / 4];
    }
    if (s->bootstrap_fixtures && size == 4 &&
        addr >= 0x15080010 && addr <= 0x15080028 && !(addr & 7)) {
        return s->event_control_1508[(addr - 0x15080010) / 8];
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15083408 || addr == 0x15083418)) {
        return s->event_group_1508[addr == 0x15083418];
    }
    if (s->bootstrap_fixtures && s->event1508_group_model && size == 4 &&
        (addr == 0x1508340c || addr == 0x1508341c)) {
        return 0; /* explicit quiescent command readback hypothesis */
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15481100 || addr == 0x15485100 || addr == 0x15485104)) {
        unsigned index = addr == 0x15481100 ? 0 : (addr == 0x15485100 ? 1 : 2);
        return s->engine_config[index];
    }
    uint32_t *engine_word = engine_setup_word(s, addr, size);
    if (engine_word) {
        return *engine_word;
    }
    uint32_t *output_select = engine_output_select_word(s, addr, size);
    if (output_select) {
        return *output_select;
    }
    uint32_t field_mask;
    uint64_t zr_dsi_value;
    if (zr_dsi_read(s, addr, size, &zr_dsi_value)) {
        return zr_dsi_value;
    }
    uint32_t *engine_field = engine1548_field_word(s, addr, size, &field_mask);
    if (engine_field) {
        return *engine_field;
    }
    uint64_t stop_value;
    if (zr_primary_bank1_read(s, addr, size, &stop_value) ||
        engine150c_stop_read(s, addr, size, &stop_value)) {
        return stop_value;
    }
    uint32_t *coefficient = engine1548_coefficient_word(s, addr, size, &field_mask);
    if (coefficient) {
        return *coefficient;
    }
    uint32_t *engine_pending = engine1548_pending_word(s, addr, size);
    if (engine_pending) {
        return *engine_pending;
    }
    uint32_t *output_field = engine1548_output_word(s, addr, size, &field_mask);
    if (output_field) {
        return *output_field;
    }
    if (s->engine1548_config_model && s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15480100 || addr == 0x15484100 ||
         addr == 0x15482100 || addr == 0x15483100 ||
         addr == 0x15486100 || addr == 0x15487100)) {
        /* Same retained status used by 402aa884 and raw-table guard
         * 402ae1d4. Without the opt-in control model, initial idle only. */
        uint32_t *subunit_control = engine1548_control_word(s, addr, size);
        return subunit_control ? *subunit_control : 0;
    }
    if (s->engine1548_control_model && size == 4 &&
        (addr == 0x15482684 || addr == 0x15483684 ||
         addr == 0x15486684 || addr == 0x15487684)) {
        return s->engine1548_layer_request[(addr - 0x15480000) / 0x4000]
                                         [((addr - 0x15480000) % 0x4000) >= 0x3000];
    }
    if (s->engine1548_config_model && s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15482214 || addr == 0x15483214 ||
         addr == 0x15486214 || addr == 0x15487214)) {
        unsigned unit = (addr - 0x15480000) / 0x4000;
        unsigned off = (addr - 0x15480000) % 0x4000;
        /* 402ab3ec requests in bits 8..9 of +2214; selector 3 merely
         * reads +3214. +16..17 current bank remains zero without scanout. */
        return off == 0x2214 ? s->engine1548_requested_bank[unit] : 0;
    }
    if (s->engine1548_config_model && s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15481200 || addr == 0x15481280 ||
         addr == 0x15485200 || addr == 0x15485280)) {
        uint32_t *engine_control = engine1548_control_word(s, addr, size);
        /* Without the opt-in control model, writes remain unknown. */
        return engine_control ? *engine_control : 0;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x0c850000 || addr == 0x16808000)) {
        return s->peripheral_pair[addr == 0x16808000];
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x0e200000) {
        return 0; /* 40c171f8: five channels initially disabled; enable unsupported */
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15600000 || addr == 0x15600080 ||
         addr == 0x15680000 || addr == 0x15680080)) {
        return 0; /* 40c18e4c: extra DMA control banks, disabled */
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x0e100000 || addr == 0x0e110000 || addr == 0x0e120000)) {
        return s->peripheral_global[(addr - 0x0e100000) >> 16];
    }
    /* Original 40c140bc: eleven serial channels, 0x100-byte banks.
     * Only reset and capacity discovery exist here. No fabricated RX or IRQ.
     * Capacity is a provisioned fixture, not a hardware measurement.
     */
    if (s->bootstrap_fixtures && size == 4 &&
        addr >= 0x0e700000 && addr < 0x0e700b00) {
        unsigned ch = (addr - 0x0e700000) / 0x100;
        if ((addr & 255) == 0x60) {
            return s->serial_reset[ch];
        }
        if (s->serial_fixture && (addr & 255) == 0x14) {
            Z9SerialPIO *p = &s->serial_pio[ch];
            if (p->active) {
                return (!p->rx_queued ? 0x20 : 0) |
                       (p->tx_queued == 64 ? 0x10 : 0) | (!p->tx_queued ? 4 : 0);
            }
            /* Paired RX DMA consumes each incoming word synchronously. */
            unsigned queued = s->serial_transfer[ch].queued;
            return 0x20 | (queued == 64 ? 0x10 : 0) | (!queued ? 4 : 0);
        }
        if (s->serial_fixture && (addr & 255) == 0x24) {
            return s->serial_pio[ch].pending;
        }
        if (s->serial_fixture && (addr & 255) == 0x64) {
            return s->serial_pio[ch].start;
        }
        if (s->serial_fixture && (addr & 255) == 4) {
            Z9SerialPIO *p = &s->serial_pio[ch];
            if (p->active && p->rx_queued) {
                uint16_t value = p->rx[p->rx_head];
                p->rx_head = (p->rx_head + 1) % ARRAY_SIZE(p->rx);
                p->rx_queued--;
                p->read++;
                serial_pio_update(s, ch);
                serial_write_peer_schedule(s, ch);
                return value;
            }
        }
        if ((addr & 255) == 0x48) {
            fprintf(stderr, "Z9_FIXTURE serial ch=%u FIFO capacity=64 (unmeasured)\n", ch);
            return 64;
        }
    }
    uint64_t *window = bus_window(s, addr, size);
    if (s->bootstrap_fixtures && window) {
        return *window;
    }
    if (s->bootstrap_fixtures && addr == 0x1180002c && size == 4) {
        fprintf(stderr, "Z9_FIXTURE unmeasured memory-controller mode=0\n");
        return 0;
    }
    uint32_t *peripheral24 = peripheral24_word(s, addr, size);
    if (peripheral24) {
        return *peripheral24;
    }
    if (s->bootstrap_fixtures && size == 4 && !(addr & 3) &&
        addr >= 0x17a00010 && addr <= 0x17a0001c) {
        return s->control_17a0010[(addr - 0x17a00010) / 4];
    }
    /* APcieDriver 4028fe00 queries bit 1 through 402b564c and the
     * original halfword offset table a02808508. Explicit no-link input;
     * other status bits are unmeasured zero, not a trained PCIe controller.
     * Link training, config accesses, BARs, DMA and all writes stay unknown. */
    if (s->pcie_empty_fixture && size == 4 &&
        addr >= 0x17a00034 && addr <= 0x17a0004c && (addr & 7) == 4) {
        /* Explicit diagnostic link input only. Config/BAR/DMA remain
         * strict until a real virtual endpoint has been implemented. */
        return (s->pcie_link_diagnostic_mask & (1u << ((addr - 0x17a00034) / 8))) ? 2 : 0;
    }
    if (s->bootstrap_fixtures && addr == 0x0d15000c && size == 4) {
        fprintf(stderr, "Z9_FIXTURE unmeasured secondary SoC identification=0\n");
        return 0;
    }
    if (s->bootstrap_fixtures && addr == 0x0d153000 && size == 4) {
        /* 40d6e264 optional system probe: subsequent words only inspected
         * for magic 0x53. Absent/unmeasured input, no identity fabricated. */
        fprintf(stderr, "Z9_FIXTURE unmeasured system probe d153000=0\n");
        return 0;
    }
    if (s->bootstrap_fixtures && s->pcie_link_diagnostic_mask &&
        addr == 0x17a00080 && size == 4) {
        return s->pcie_port_selection;
    }
    if (s->pcie_intx_model && addr == 0x17b800e8 && size == 4) {
        return s->pcie_intx_pending;
    }
    if (s->pcie_dbi_model && addr == 0x17b800b4 && size == 4) {
        return z9_pcie_wrapper_link_input(s);
    }
    uint32_t pcie_wrapper_mask;
    uint32_t *pcie_wrapper = pcie_wrapper_word(s, addr, size, &pcie_wrapper_mask);
    if (pcie_wrapper) {
        return *pcie_wrapper;
    }
    uint32_t pcie_syscon_mask;
    uint32_t *pcie_syscon = pcie_syscon_word(s, addr, size, &pcie_syscon_mask);
    if (pcie_syscon) {
        return *pcie_syscon;
    }
    uint32_t *pcie_qos = pcie_qos_word(s, addr, size);
    if (pcie_qos) {
        return *pcie_qos;
    }
    if (s->bootstrap_fixtures && bus_retention(addr, size)) {
        return s->bus_config[((addr - 0x14000000) >> 14) * 2 + ((addr & 8) >> 3)];
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x0d150000 || addr == 0x0d151060)) {
        uint64_t value = addr == 0x0d150000 ? 0x10000000 : 0;
        fprintf(stderr, "Z9_FIXTURE read addr=0x%" HWADDR_PRIx
                " value=0x%" PRIx64 " (unmeasured SoC revision/strap)\n",
                addr, value);
        return value;
    }
    if (s->bootstrap_fixtures && size == 4 && syscon_retention(s, addr)) {
        return s->syscon[(addr - 0x0d150000) / 4];
    }
    if (addr >= 0x0f000000 && addr + size <= 0x0f000040) {
        uint64_t value = 0;
        for (unsigned i = 0; i < size; i++) {
            unsigned off = addr - 0x0f000000 + i;
            uint8_t byte = s->uart[off];
            if ((off & 15) == 3) {
                byte = 2; /* TX empty, no RX producer; original NKJ UART driver */
            }
            if ((off & 15) == 14 || (off & 15) == 15) {
                byte = 0; /* no buffered TX/RX bytes */
            }
            value |= (uint64_t)byte << (i * 8);
        }
        return value;
    }
    if (size == 4 && addr == 0x0d154044) {
        return s->power_status;
    }
    uint64_t service_cluster_value;
    if (service_cluster_read(s, addr, size, &service_cluster_value)) {
        return service_cluster_value;
    }
    unknown_access(opaque, addr, 0, size, false);
    return 0;
}


void unknown_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    NikonZ9State *s = opaque;
    if (engine15e2_config_write(s, addr, value, size)) { return; }
    if (engine152c_config_write(s, addr, value, size)) { return; }
    if (engine1544_copy_write(s, addr, value, size)) { return; }
    if (engine1544_config_write(s, addr, value, size)) { return; }
    if (engine1540_descriptor_write(s, addr, value, size)) { return; }
    if (engine1540_frame_write(s, addr, value, size)) { return; }
    if (engine1540_parameter_write(s, addr, value, size)) { return; }
    if (engine1540_control_write(s, addr, value, size)) { return; }
    if (yuvcmp_config_access(s, addr, &value, size, true)) { return; }
    uint64_t video_peripheral_value=value;
    if (wave5_access(s,addr,&video_peripheral_value,size,true)) { return; }
    if (video_processing_config_access(s,addr,&video_peripheral_value,size,true)) { return; }
    if (video_peripheral_access(s,addr,&video_peripheral_value,size,true) ||
        engine1530_stream_control(s,addr,value,size)) { return; }
    if (engine1530_config_write(s, addr, value, size)) { return; }
    if (engine153_config_write(s, addr, value, size)) { return; }
    if (s->bootstrap_fixtures && s->engine1524_mvd_model &&
        addr == 0x1524002c) {
        if (size != 4 || (value & ~0x7fffULL) ||
            (value & ~s->engine1524_status)) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        /* The native successful wait loops straight back to configuration
         * and its +0 reset pulse, without a +4 disable. Once the ISR has
         * consumed normal completion, this functional job is no longer busy. */
        if (value & s->engine1524_status & 1) {
            s->engine1524_armed = false;
        }
        s->engine1524_status &= ~(uint32_t)value;
        if (value) {
            s->engine1524_acks++;
        }
        engine1524_irq_update(s);
        return;
    }
    uint64_t task_global_value=value;
    if (task1500_global_pulse_access(s,addr,&task_global_value,size,true)) { return; }
    if (task1500_control_write(s, addr, value, size)) {
        return;
    }
    if (nor_register_write(s, addr, size, value)) {
        return;
    }
    uint32_t config150d_mask;
    unsigned config150d_bank;
    uint32_t *config150d = config150d_word(s, addr, size, &config150d_mask, &config150d_bank);
    if (config150d) {
        if (value & ~config150d_mask) {
            unknown_access(s, addr, value, size, true);
        } else {
            *config150d = value;
            s->config150d_writes[config150d_bank]++;
            if (config150d_bank == 1) {
                s->secondary150d_valid[((addr - 0x150d2000) & 0x1fff) / 4] = true;
                s->engine150c_configured &= ~0x40000u;
            }
        }
        return;
    }
    if (control1380_write(s, addr, value, size)) {
        return;
    }
    unsigned aux_status_bank, aux_status_word;
    if (s->bootstrap_fixtures && s->event1508_aux_status_valid &&
        event_aux_status_index(addr, size, &aux_status_bank, &aux_status_word)) {
        s->event_aux_status[aux_status_bank][aux_status_word] &= ~(uint32_t)value;
        s->event_aux_status_acks[aux_status_bank][aux_status_word]++;
        return;
    }
    if (s->event1508_aux_model && size == 4 && addr == 0x15085108 && !(value & ~3u)) {
        s->event_aux0_pending &= ~value;
        s->event_aux0_acks++;
        event_aux0_update_irq(s);
        return;
    }
    if (s->event1508_aux_model && size == 4 && addr == 0x1508510c && !(value & ~0xf3u)) {
        s->event_capture_config_1508[0][0x10c / 4] = value;
        event_aux0_update_irq(s);
        return;
    }
    if (s->event1508_aux1_model && size == 4 && addr == 0x15085508 && !(value & ~3u)) {
        s->event_aux1_pending &= ~value;
        s->event_aux1_acks++;
        event_aux1_update_irq(s);
        return;
    }
    if (s->event1508_aux1_model && size == 4 && addr == 0x1508550c && !(value & ~0xf3u)) {
        s->event_capture_config_1508[1][0x10c / 4] = value;
        event_aux1_update_irq(s);
        return;
    }
    if (multi_counter_address(s, addr)) {
        if (size != 4 || (addr & 3) || !multi_counter_write(s, addr, value)) {
            unknown_access(s, addr, value, size, true);
        }
        return;
    }
    if (adc_write(s, addr, value, size)) {
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540000 &&
        graphics_fifo_write(s, value)) {
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540060 &&
        graphics_secondary_write(s, value)) {
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540078 &&
        graphics_submit(s, value)) {
        return;
    }
    if (s->bootstrap_fixtures && size == 4) {
        switch (addr) {
        case 0x1554000c:
            s->graphics.irq_mask = value;
            return; /* no event producer yet */
        case 0x15540010:
            s->graphics.pending &= ~value; /* original 4026ebb0/ebf0 ack */
            return;
        case 0x1554005c:
            if (value == 0) {
                return; /* exact 402207b4 init, active operation unknown */
            }
            break;
        case 0x15540070:
            if (!s->graphics.ring_pending && !s->graphics.ring_fault) {
                s->graphics.buffer70 = value;
                s->graphics.ring_head = 0;
                return;
            }
            break;
        case 0x15540074:
            if (value == 0x1f) {
                s->graphics.config74 = value;
                return;
            }
            break;
        }
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540018 &&
        !(value & ~UINT32_C(7))) {
        s->graphics_config18 = value;
        return; /* configuration itself never produces commands or events */
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x15540080 && value == 1) {
        s->graphics_config80 = value; /* exact original 402212a8 init write */
        return;
    }
    uint32_t usb_mask;
    uint32_t *zr_control = zr_control1782_word(s, addr, size, &usb_mask);
    if (zr_control && !(value & ~usb_mask)) {
        *zr_control = (addr == 0x17a0000c && s->zr_sd_empty_fixture) ? value & ~1u : value;
        fprintf(stderr, "ZR_1782_CONFIG addr=%" HWADDR_PRIx " value=%x; no transfer/IRQ\n",
                addr, (uint32_t)value);
        return;
    }
    uint32_t *usb = usb_soc_word(s, addr, size, &usb_mask);
    if (usb && !(value & ~usb_mask)) {
        *usb = value;
        fprintf(stderr, "Z9_USB_SOC_INIT addr=%" HWADDR_PRIx " value=%x; configuration only\n",
                addr, (uint32_t)value);
        return;
    }
    uint32_t phy6_allowed;
    uint32_t *phy6 = usb_phy6_word(s, addr, size, &phy6_allowed);
    if (phy6 && (value == phy6_allowed || (addr == 0x17a60010 && value == 0))) {
        *phy6 = value;
        fprintf(stderr, "Z9_USB_PHY6_INIT addr=%" HWADDR_PRIx " value=%x; configuration only\n",
                addr, (uint32_t)value);
        return;
    }
    /* Native 40cab714 fills an eight-byte pattern per allocated GDMA channel.
     * This is data storage; it does not initiate or complete a DMA request. */
    if (s->bootstrap_fixtures && size == 8 && !(addr & 7) &&
        addr >= 0x16807f00 && addr < 0x16807f40) {
        s->general_dma_fill[(addr - 0x16807f00) / 8] = value;
        return;
    }
    if (i2c_write(s, addr, value, size)) {
        return;
    }
    if (ipu_init_write(s, addr, value, size)) {
        return;
    }
    if (dsp_boot_csr_write(s, addr, value, size) ||
        dsp_boot_status_access(s, addr, &value, size, true) ||
        dsp_boot_mailbox_access(s, addr, &value, size, true)) {
        return;
    }
    int dsp_ch = dsp_init_channel(s, addr, size);
    if (dsp_ch >= 0) {
        unsigned off = addr & 0xff;
        if (((off == 0 || off == 8 || off == 0x20) && value == 0) ||
            ((off == 4 || off == 0x24) && value <= 1) ||
            (off == 0x28 && value <= 1) ||
            off == 0x40) {
            s->dsp_init[dsp_ch][off / 4] = value;
            fprintf(stderr, "Z9_DSP_INIT ch=%d offset=%x value=%x; no DSP execution\n",
                    dsp_ch, off, (uint32_t)value);
            if (off == 0x28 && value == 0) {
                fprintf(stderr, "Z9_DSP_BOOT_REQUEST ch=%d; execution pending, no ready/IRQ fabricated\n",
                        dsp_ch);
            }
            return;
        }
    }
    uint32_t task_mask;
    uint32_t *task_word = task_1500_word(s, addr, size, &task_mask);
    if (task_word && !(value & ~task_mask)) {
        *task_word = value;
        if (s->task1500_control_model) {
            if (addr < 0x15000100) {
                s->task1500_route_valid[(addr - 0x15000020) / 4] = true;
            } else {
                s->task1500_valid[(addr - 0x15000100) / 0x100] |= 1u << ((addr & 0xff) / 4);
            }
        }
        if (addr < 0x15000100) {
            fprintf(stderr, "Z9_1500_SELECTOR id=%u channel=%u mode=%u; configuration only\n",
                    (unsigned)((addr - 0x15000020) / 4), (unsigned)value & 31,
                    (unsigned)value >> 5);
        }
        return;
    }
    uint32_t core1b_mask;
    uint32_t *core1b = core1b_word(s, addr, size, &core1b_mask);
    if (core1b && !(value & ~core1b_mask)) {
        *core1b = value;
        fprintf(stderr, "Z9_CORE1B_INIT offset=%x value=%x; no core execution\n",
                (unsigned)(addr - 0x1b800000), (uint32_t)value);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x0e001004) {
        s->multi_io_preload = value;
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && addr == 0x0e001008 &&
        !(value & ~UINT32_C(0x1fff))) {
        /* Native 40c19aec writes a shared preload and selected-channel
         * strobe. Preserve the request, without counter ticks or IRQ. */
        for (unsigned ch = 0; ch < 13; ch++) {
            if (value & (1u << ch)) {
                s->multi_io_loaded[ch] = s->multi_io_preload;
            }
        }
        fprintf(stderr, "Z9_MULTI_LOAD mask=%x value=%x; no counter clock\n",
                (uint32_t)value, s->multi_io_preload);
        return;
    }
    if (engine1542_write(s, addr, value, size) ||
        engine151_write(s, addr, value, size) ||
        engine152_write(s, addr, value, size) ||
        engine1518_write(s, addr, value, size)) {
        return;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        ((addr == 0x160207f8 && value == 0x544d3234) ||
         (addr == 0x160207fc && value == 0x36332020))) {
        /* Original 40c5bbdc writes this exact pair, then gates off in
         * 40c5b8fc. No status, connection, processing or IRQ is invented.
         * Other initialization and active-use operations stay strict. */
        fprintf(stderr, "Z9_1602_INIT addr=%" HWADDR_PRIx " value=%x\n", addr, (uint32_t)value);
        return;
    }
    uint32_t stream_mask;
    uint32_t *stream_word = stream154c_word(s, addr, size, true, &stream_mask);
    if (stream_word) {
        unsigned off = addr & 0x3ff;
        bool reset = off == 0x100 || off == 0x200 || off == 0x300;
        bool stop = reset && s->stream154c_stop_model && value == 2;
        bool pulse = off == 0x10 || off == 0x14;
        unsigned channel = (addr - 0x154c0000) / 0x400;
        if ((value & ~stream_mask) || (reset && value != 1 && !stop) ||
            (pulse && value != 1) ||
            ((stop || pulse) && (s->stream154c_config[channel][0x100 / 4] ||
                                s->stream154c_config[channel][0x200 / 4] ||
                                s->stream154c_config[channel][0x300 / 4]))) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        if (reset) {
            *stream_word = 0; /* initial reset only; no active transfer yet */
            if (stop) {
                s->stream154c_stop_requests[channel]++;
            }
        } else if (pulse) {
            *stream_word = 0; /* empty reset/stop strobe, not retained active */
            s->stream154c_reset_commands[channel]++;
        } else if (off == 0x108 || off == 0x214 || off == 0x314) {
            *stream_word &= ~value;
        } else {
            *stream_word = value;
        }
        if (stop || pulse) {
            fprintf(stderr, "Z9_154C_EMPTY cpu=%d pc=%" PRIx64 " addr=%" HWADDR_PRIx
                    " value=%" PRIx64 "; empty stop/reset, no DMA/event\n",
                    current_cpu ? current_cpu->cpu_index : -1,
                    current_cpu ? ARM_CPU(current_cpu)->env.pc : 0, addr, value);
        }
        return;
    }
    if (primary_d980_write(s, addr, value, size) ||
        zr_primary_bank1_write(s, addr, value, size) ||
        engine150c_stop_write(s, addr, value, size) ||
        engine150c_control_write(s, addr, value, size)) {
        return;
    }
    /* Native194 completes original selector40000 on actual1a4/base150d2000
     * and tail-calls40c20018. Submission only; bit18 latch/start stay strict. */
    if (s->bootstrap_fixtures && s->secondary150d_submit_model &&
        addr == 0x150c0060 && value == 0x40000) {
        if (size != 4 || !s->config150d_model || !s->engine150c_control_model ||
            !secondary150d_ready(s)) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        memcpy(s->secondary150d_submitted, s->config150d_words[1], sizeof(s->secondary150d_submitted));
        s->secondary150d_submits++;
        s->engine150c_configured |= 0x40000;
        s->engine_150c_init[0x60 / 4] = value;
        fprintf(stderr, "Z9_SECONDARY150D_SUBMIT count=%" PRIu64 "; no start/pixels/IRQ\n", s->secondary150d_submits);
        return;
    }
    /* Native190's complete40cb1e1c reaches actual1a0's original40c20018
     * with request40. Snapshot only; this does not admit latch/start bit6. */
    if (s->bootstrap_fixtures && s->primary194_submit_model && addr == 0x150c0060 && value == 0x40) {
        uint32_t mask;
        if (size != 4 || !s->primary194_config_model || !s->engine150c_control_model) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        for (unsigned off = 0; off < sizeof(s->primary194_words); off += 4) {
            if (primary194_field_mask(off, &mask) && !s->primary194_valid[off / 4]) {
                unknown_access(s, addr, value, size, true);
                return;
            }
        }
        memcpy(s->primary194_submitted_words, s->primary194_words, sizeof(s->primary194_words));
        s->primary194_submits++;
        s->engine150c_configured |= 0x40;
        s->engine_150c_init[0x60 / 4] = value;
        fprintf(stderr, "Z9_PRIMARY194_SUBMIT count=%" PRIu64 "; no start/pixels/IRQ\n", s->primary194_submits);
        return;
    }
    /* Original40cad8fc maps selector10 to19b,20 to19c and tail-calls
     * 40c20018 with that exact request. Do not admit their latch/start. */
    if (s->bootstrap_fixtures && s->primary19bc_submit_model && addr == 0x150c0060 &&
        (value == 0x10 || value == 0x20)) {
        unsigned bank = value == 0x10 ? 0 : 1;
        if (size != 4 || !s->primary19bc_config_model || !s->engine150c_control_model ||
            s->primary19bc_valid[bank] != ((1u << 13) - 1)) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        memcpy(s->primary19bc_submitted_words[bank], s->primary19bc_words[bank],
               sizeof(s->primary19bc_submitted_words[bank]));
        s->primary19bc_submits[bank]++;
        s->engine150c_configured |= value;
        s->engine_150c_init[0x60 / 4] = value;
        fprintf(stderr, "Z9_PRIMARY19BC_SUBMIT bank=%u count=%" PRIu64 "; no start/pixels/IRQ\n",
                bank, s->primary19bc_submits[bank]);
        return;
    }
    /* Native179: the completed five-leaf 40cb21a8 tail-calls40c20018
     * with request1, returning directly to40caf8f4. This is submission
     * only. Do not add bit0 to the separate +64 latch/+8 start contract. */
    if (s->bootstrap_fixtures && s->primary19d_submit_model && addr == 0x150c0060 && value == 1) {
        if (size != 4 || !s->primary19d_config_model || !s->engine150c_control_model ||
            s->primary19d_config_valid != ((UINT64_C(1) << 61) - 1)) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        memcpy(s->primary19d_submitted_words, s->primary19d_config_words,
               sizeof(s->primary19d_submitted_words));
        s->primary19d_submits++;
        s->engine150c_configured |= 1;
        s->engine_150c_init[0x60 / 4] = 1;
        fprintf(stderr, "Z9_PRIMARY19D_SUBMIT count=%" PRIu64 "; no start/pixels/IRQ\n",
                s->primary19d_submits);
        return;
    }
    uint32_t *engine_init = engine_init_word(s, addr, size);
    if (engine_init) {
        unsigned rb;hwaddr rbase;
        if (s->engine1540_frame_pass_model && raw_transport_bank(s,addr,&rb,&rbase) &&
            s->engine1540_waiting[rb]) {
            unknown_access(s,addr,value,size,true);return;
        }
        uint32_t mask = (addr & 0xffff) == 0x44 ? 0x70000 : 1;
        if (engine_150c_upper_word(s, addr, size, &mask)) {
            /* mask supplied by the native upper-block field contract */
        } else if (addr >= 0x150c0000 && addr <= 0x150c0320) {
            unsigned off = addr & 0xffff;
            /* +8/+64 have a separate opt-in control model; +c stop and
             * pending/ack remain unsupported.
             * 40caef04 passes c00000 to native 40c1faac (+10). */
            /* ZR306 original40eb98f0 pairs control writes for routes
             * 100000 and200000 through40e201f4/40e20238. The readback
             * +18 hold is separate; +10/+14 retain their own commands.
             * No engine START, frame DMA or completion follows retention. */
            mask = off == 0x18 ? 0x37ff7f :
                   off == 0x10 ? (s->config150d_model ? 0xf7ff7f : 0xd7ff7f) :
                   (off == 0x14 && s->config150d_model) ? 0x37ff7f :
                   off <= 0x14 ? 0x17ff7f :
                   (off == 0x20 || off == 0x24) ? 7 :
                   off == 0x28 ? 0xff : off == 0x2c ? 1 :
                   off == 0x30 ? 0x3f7 : off == 0x60 ? (s->config150d_model ? 0x3bf0e : 0x33f06) : off == 0x13c ? 1 : UINT32_MAX;
            /* 40cad41c/610 -> 40c20018 writes request 2 or 10000;
             * 40cac4dc uses 4 or 20000 for the 150ce configuration.
             * after configuration; retain the request only. Its optional
             * separate commit at +64 remains unsupported. */
            if (off == 0x60 && value != 2 && value != 0x10000 &&
                value != 4 && value != 0x20000 && value != 0x100 && value != 0x200 &&
                value != 0x400 && value != 0x800 && value != 0x1000 && value != 0x2000 &&
                !(s->config150d_model && (value == 8 || value == 0x8000))) {
                unknown_access(s, addr, value, size, true);
                return;
            }
            if (off >= 0x70 && off <= 0x134) {
                unsigned field = (off - 0x70) % 0x14;
                mask = field == 4 ? 0xfff : field == 0x10 ? 2 : UINT32_MAX;
            }
            if (off <= 4 && value != mask) {
                unknown_access(s, addr, value, size, true);
                return;
            }
        }
        if (addr == 0x15000000) {
            mask = UINT32_MAX;
            if (value != UINT32_MAX) {
                unknown_access(s, addr, value, size, true);
                return;
            }
        }
        if (addr >= 0x15040000 && addr <= 0x15040800) {
            unsigned off = addr - 0x15040000;
            mask = off == 4 ? 2 :
                   (off == 0 || off == 8 || off == 0x800) ? 1 : UINT32_MAX;
            if (off == 8 && value == 1) {
                fprintf(stderr, "Z9_1504_TABLE configuration commit; no transfer/event\n");
            }
        }
        if (value & ~mask) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        /* Native 40c2462c / 40c23574 / 40c23fe4 initialize these words.
         * Retention only; no image processing or completion is inferred. */
        *engine_init = value;
        if (s->zr_primary_bank1_model && addr == 0x150c0248) {
            zr_primary_bank1_irq_update(s);
        }
        if (s->engine150c_control_model && addr == 0x150c0060) {
            s->engine150c_configured |= value;
        }
        if (s->engine150c_stop_model && (addr == 0x150c0200 || addr == 0x150c020c || addr == 0x150c0218)) {
            engine150c_stop_irq_update(s);
        }
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && value == 0 &&
        (addr == 0x15340014 || addr == 0x15380014)) {
        /* Native 40c27bfc / 40c27c00 initializes both interfaces disabled.
         * Actual processing, pending/IRQ and all other words remain strict. */
        fprintf(stderr, "Z9_153_INIT addr=%" HWADDR_PRIx " disabled\n", addr);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && value == 0 && !(addr & 3) &&
        addr >= 0x15440308 && addr <= 0x15440314) {
        /* Original 40c25274..80 disables four paths at initialization. */
        fprintf(stderr, "Z9_1544_INIT addr=%" HWADDR_PRIx " disabled\n", addr);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        ((addr == 0x15240044 && (value == 2 || value == 3)) ||
         (addr == 0x15240048 && (value == 0 || value == 7)))) {
        /* Original 40c135d8 ends inactive initialization with 2/0.
         * Native Z9 168 reaches 40c1362c, whose complete pulse setup uses
         * +44=3, +48=7, a separate bridge pulse, then +44=2, +48=0.
         * Retain these setup stores without inventing MMIO readback,
         * reset completion, transfer enable (+4/+14), data or IRQ. */
        if (s->setup1524_pulse_asserted) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        if (addr == 0x15240044) {
            s->setup1524_control44 = value;
        } else {
            s->setup1524_control48 = value;
        }
        fprintf(stderr, "Z9_1524_INIT addr=%" HWADDR_PRIx " value=%x\n", addr, (uint32_t)value);
        return;
    }
    if (s->bootstrap_fixtures && addr == 0x15240000) {
        /* Original 40c1369c/40c136a0 write 1 then 0 after 3/7 setup;
         * native 169 binds both objects to this MMIO base. Semantics beyond
         * this control pulse are unknown: no DMA, event or reset completion.
         * Validate the observed setup and pair; do not gate on guest PC. */
        if (size != 4 || s->engine1524_armed || s->setup1524_control44 != 3 ||
            s->setup1524_control48 != 7 || value > 1 ||
            !!value == s->setup1524_pulse_asserted) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        s->setup1524_pulse_asserted = value;
        if (!value) {
            s->setup1524_control_pulses++;
        }
        fprintf(stderr, "Z9_1524_CONTROL value=%x pairs=%" PRIu64 "; no pixels/IRQ\n",
                (uint32_t)value, s->setup1524_control_pulses);
        return;
    }
    if (s->bootstrap_fixtures && s->engine1524_control_model && addr == 0x15240004) {
        if (size != 4 || value > 1 || (value &&
            (s->engine1524_armed || !s->config1524_control100_input_valid ||
             s->config1524_valid != ((1u << 18) - 1) ||
             s->config1524_extended_valid != ((UINT64_C(1) << 47) - 1) ||
             s->setup1524_pulse_asserted || s->setup1524_control44 != 2 ||
             s->setup1524_control48 != 0))) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        if (value) {
            memcpy(s->engine1524_enable_fields, s->config1524_words,
                   sizeof(s->engine1524_enable_fields));
            s->engine1524_starts++;
        } else if (s->engine1524_armed) {
            s->engine1524_disables++;
        }
        s->engine1524_armed = value;
        if (value && s->engine1524_mvd_model && !engine1524_mvd_process(s)) {
            s->engine1524_armed = false;
            unknown_access(s, addr, value, size, true);
            return;
        }
        fprintf(stderr, "Z9_1524_ENABLE value=%u starts=%" PRIu64
                "; %s\n", (unsigned)value, s->engine1524_starts,
                s->engine1524_mvd_model ? "functional MVD input/result model" :
                "no input/pixels/IRQ");
        return;
    }
    if (s->bootstrap_fixtures && s->primary194_config_model &&
        addr >= 0x150d4000 && addr <= 0x150d45a0) {
        unsigned off = addr - 0x150d4000;
        uint32_t mask;
        if (size != 4 || !primary194_field_mask(off, &mask) || (value & ~((uint64_t)mask))) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        s->primary194_words[off / 4] = value;
        s->primary194_valid[off / 4] = true;
        s->primary194_writes++;
        s->engine150c_configured &= ~0x40u;
        fprintf(stderr, "Z9_PRIMARY194_PARAMETER addr=%" HWADDR_PRIx " value=%x; retained only\n",
                addr, (uint32_t)value);
        return;
    }
    if (s->bootstrap_fixtures && s->primary19bc_config_model) {
        for (unsigned bank = 0; bank < 2; bank++) {
            hwaddr base = primary19bc_bases[bank];
            if (addr < base || addr > base + 0x48) {
                continue;
            }
            for (unsigned i = 0; i < ARRAY_SIZE(primary19bc_fields); i++) {
                if (addr != base + primary19bc_fields[i].offset) {
                    continue;
                }
                if (size != 4 || (value & ~((uint64_t)primary19bc_fields[i].mask))) {
                    unknown_access(s, addr, value, size, true);
                    return;
                }
                s->primary19bc_words[bank][i] = value;
                s->primary19bc_valid[bank] |= 1u << i;
                s->primary19bc_writes[bank]++;
                s->engine150c_configured &= ~(0x10u << bank);
                fprintf(stderr, "Z9_PRIMARY19BC_PARAMETER bank=%u addr=%" HWADDR_PRIx
                        " value=%x; retained only\n", bank, addr, (uint32_t)value);
                return;
            }
            unknown_access(s, addr, value, size, true);
            return;
        }
    }
    if (s->bootstrap_fixtures && s->primary19d_config_model &&
        addr >= 0x150c0400 && addr <= 0x150c0520) {
        for (unsigned i = 0; i < ARRAY_SIZE(primary19d_config_fields); i++) {
            if (addr != 0x150c0400 + primary19d_config_fields[i].offset) {
                continue;
            }
            if (size != 4 || (value & ~((uint64_t)primary19d_config_fields[i].mask))) {
                unknown_access(s, addr, value, size, true);
                return;
            }
            s->primary19d_config_words[i] = value;
            s->primary19d_config_valid |= UINT64_C(1) << i;
            s->engine150c_configured &= ~1u;
            s->primary19d_config_writes++;
            fprintf(stderr, "Z9_PRIMARY19D_PARAMETER addr=%" HWADDR_PRIx
                    " value=%x; retained only\n", addr, (uint32_t)value);
            return;
        }
        unknown_access(s, addr, value, size, true);
        return;
    }
    if (s->bootstrap_fixtures && s->config1524_model &&
        addr >= 0x15240020 && addr <= 0x15240224) {
        for (unsigned i = 0; i < ARRAY_SIZE(config1524_fields); i++) {
            if (addr != 0x15240000 + config1524_fields[i].offset) {
                continue;
            }
            if (size != 4 || (value & ~((uint64_t)config1524_fields[i].mask)) ||
                (i == 18 && !s->config1524_control100_input_valid)) {
                unknown_access(s, addr, value, size, true);
                return;
            }
            s->config1524_words[i] = value;
            if (i < 18) {
                s->config1524_valid |= 1u << i;
            } else {
                s->config1524_extended_valid |= UINT64_C(1) << (i - 18);
            }
            s->config1524_writes++;
            if (s->engine1524_mvd_model && addr == 0x15240020) {
                engine1524_irq_update(s);
            }
            fprintf(stderr, "Z9_1524_PARAMETER addr=%" HWADDR_PRIx " value=%x; retained only\n",
                    addr, (uint32_t)value);
            return;
        }
        unknown_access(s, addr, value, size, true);
        return;
    }
    int dma_off = dma_extra_offset(addr, size);
    if (dma_off >= 0) {
        dma_write(s, dma_off, value, size);
        return;
    }
    uint32_t *multi = multi_io_word(s, addr, size);
    if (multi) {
        unsigned off = addr & 255;
        if ((addr >= 0x0e001100 && (off == 4 || off == 8 ||
             (off == 0 && value <= 1) || value == 0 ||
             (addr < 0x0e001b00 &&
              (((off == 0x24 || off == 0x38 || off == 0x3c) && value == 1) ||
               (off == 0x28 && value <= 255) || off == 0x2c)) ||
             (addr >= 0x0e001b00 && off == 0x10 && value == 1))) ||
            (addr < 0x0e001100 && ((off == 0 && !(value & ~15u)) ||
             (off == 8 && !(value & ~0x20u)) || value == 0))) {
            *multi = value;
            return;
        }
        unknown_access(s, addr, value, size, true);
        return;
    }
    if (nand_register_write(s, addr, size, value)) {
        return;
    }
    uint32_t *peripheral24 = peripheral24_word(s, addr, size);
    if (peripheral24) {
        unsigned ch = ((addr - 0x0e100000) >> 16) * 8 +
                      ((addr & 0xffff) - 0x100) / 0x20;
        if (s->serial_fixture) {
            if (!pdma_write(s, ch, (addr & 0x1f) / 4, value)) {
                unknown_access(s, addr, value, size, true);
                return;
            }
        } else {
            *peripheral24 = value;
        }
        if ((addr & 0x1f) == 0 && (value & 0x80000000)) {
            uint32_t *r = s->peripheral24[ch];
            fprintf(stderr, "Z9_PDMA armed ch=%u r0=%08x r4=%08x r8=%08x "
                    "rc=%08x src=%08x dst=%08x; waiting for peripheral\n",
                    ch, r[0], r[1], r[2], r[3], r[4], r[6]);
        }
        return;
    }
    /* 40c6cd10 init RMW: retain the two control pairs only. No IRQ producer. */
    if (s->bootstrap_fixtures && size == 4 && !(addr & 3) &&
        addr >= 0x17a00010 && addr <= 0x17a0001c &&
        !(value & ((addr & 4) ? ~UINT32_C(0x01000300) : ~UINT32_C(1)))) {
        s->control_17a0010[(addr - 0x17a00010) / 4] = value;
        return;
    }
    unsigned word;
    int dma_ch = general_dma_channel(addr, size, &word);
    if (dma_ch >= 0) {
        general_dma_write(s, dma_ch, word, addr, value);
        return;
    }
    uint32_t *serial11 = serial11_config(s, addr, size);
    if (serial11 && s->serial_fixture) {
        unsigned ch = (addr - 0x0e700000) / 0x100;
        unsigned off = addr & 255;
        if (off == 0x3c && value <= 1) {
            if (value && !serial_enable(s, ch)) {
                unknown_access(s, addr, value, size, true);
                return;
            }
            if (!value) {
                serial_abort(s, ch);
            }
            *serial11 = value;
            return;
        }
        if ((off == 0x20 && (value & ~0x87u)) ||
            (s->serial_transfer[ch].linked && value != *serial11)) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        if (s->serial_pio[ch].active && off != 0x20 && off != 0x4c && value != *serial11) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        if (off == 0x20 || off == 0x4c) {
            *serial11 = value;
            serial_pio_update(s, ch);
            return;
        }
    }
    if (serial11 && !((addr & 255) == 0x3c && (value & 1))) {
        *serial11 = value;
        return;
    }
    if (serial11 && !s->stopped_unknown) {
        unsigned ch = (addr - 0x0e700000) / 0x100;
        uint32_t *r = s->serial_config[ch];
        fprintf(stderr, "Z9_SERIAL unmodeled enable ch=%u r8=%08x rc=%08x "
                "r10=%08x r18=%08x r1c=%08x r34=%08x r38=%08x "
                "r3c=%08x r4c=%08x mask=%08x\n",
                ch, r[0], r[1], r[2], r[3], r[4], r[5], r[6],
                (uint32_t)value, r[8], r[9]);
    }
    if (s->bootstrap_fixtures && addr == 0x17a0032c && size == 4 && value <= 1) {
        s->control_17a032c = value;
        return; /* original 40c5d32c -> 402b5618; no output/IRQ fabricated */
    }
    if (s->bootstrap_fixtures && addr == 0x17a00300 && size == 4 && !(value & ~7u)) {
        s->reset_17a0300 = value;
        if (s->nand_fixture && value != 7) {
            nand_reset(s);
        }
        fprintf(stderr, "Z9_NAND_RESET lines=%x fixture=%u\n", (uint32_t)value, s->nand_fixture);
        return; /* original 40c5ed68 sequential reset release; no ready bit */
    }
    if (serial5_audio_sample_access(s, addr, &value, size, true)) { return; }
    if (serial5_audio_config_access(s, addr, &value, size, true)) { return; }
    uint32_t *serial_config = serial5_config(s, addr, size);
    if (serial_config && !((addr & 255) == 8 && (value & 0x3000))) {
        *serial_config = value;
        return;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x0e001000 || addr == 0x0e00100c || addr == 0x0e001010) &&
        !(value & ~UINT32_C(0x1fff))) {
        s->multi_io_control[addr == 0x0e001000 ? 0 :
                            addr == 0x0e00100c ? 1 : 2] = value;
        return; /* 40c198dc/938/994: read-modify-write channel bitmap */
    }
    uint32_t *event_config = event_config_1508(s, addr, size);
    if (event_config) {
        *event_config = value;
        return;
    }
    uint32_t event_field_mask;
    uint32_t *event_field = event_field_1508(s, addr, size, &event_field_mask);
    if (event_field && !(value & ~event_field_mask)) {
        *event_field = value;
        if (addr == 0x15080050) {
            event_global0_update_irq(s);
        }
        if (addr == 0x15080068) {
            event_global1_update_irq(s);
        }
        return;
    }
    if (s->bootstrap_fixtures && s->event1508_global1_model &&
        addr == 0x1508006c && size == 4 &&
        !(value & ~(s->raw_pipeline_model ? UINT64_C(0x90) : UINT64_C(0x80)))) {
        s->event_global1_pending &= ~value;
        s->event_global1_acks++;
        event_global1_update_irq(s);
        return;
    }
    if (s->bootstrap_fixtures && s->event1508_global0_model &&
        addr == 0x15080054 && size == 4 &&
        !(value & ~((s->event1508_stop_model ? UINT64_C(0x40090) : UINT64_C(0x90)) |
                    (s->event1508_global0_bit26_model ? UINT64_C(0x04000000) : 0) |
                    (s->event1508_global0_bit10_model ? UINT64_C(0x400) : 0)))) {
        s->event_global0_pending &= ~value;
        s->event_global0_acks++;
        event_global0_update_irq(s);
        return;
    }
    if (event_commit_1508(s, addr, value, size)) {
        return;
    }
    if (s->bootstrap_fixtures && addr == 0x15083030 && size == 4 && value == 0) {
        /* Captured 40c2ca3c setup ends with zero here. This address is
         * also channel-zero 40c2cae4 request+8: accept only quiescent
         * initialization, no event or claimed request execution.
         * Nonzero requests and command readback stay strict. */
        return;
    }
    if (s->bootstrap_fixtures && s->event1508_front_model &&
        (addr == 0x15080030 || addr == 0x15080034) && size == 4 && value == 1) {
        /* Original 40c2b7bc, W1 zero/nonzero. Explicit functional
         * hypothesis: snapshot this bank's independent configuration.
         * Physical latch timing is unknown; no event, sensor/scan
         * completion, DMA or command readback is supplied here. */
        unsigned bank = addr == 0x15080034;
        uint64_t count;
        if (bank) {
            memcpy(s->event_secondary_front_latched_1508, s->event_secondary_front_1508,
                   sizeof(s->event_secondary_front_latched_1508));
            count = ++s->event_secondary_front_requests_1508;
        } else {
            memcpy(s->event_front_latched_1508, s->event_front_1508,
                   sizeof(s->event_front_latched_1508));
            count = ++s->event_front_requests_1508;
        }
        if (!bank && s->event_front_boundary_model &&
            !(s->event_control_1508[0] & 1)) {
            s->event_front_boundary_requests++;
            if (s->event_front_boundary_pending) { s->event_front_boundary_coalesced++; }
            s->event_front_boundary_pending = true;
            event_front_boundary_update(s);
        }
        fprintf(stderr, "Z9_1508_FRONT request=%" PRIu64
                " bank=%u configuration snapshot (no frame/pixel event)\n", count, bank);
        return;
    }
    if (s->bootstrap_fixtures && s->event1508_command_model &&
        (addr == 0x15080038 || addr == 0x1508003c || addr == 0x15080040)) {
        if (size != 4 || value != 1) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        unsigned lane = (addr - 0x15080038) / 4;
        uint64_t count = ++s->event_command_requests[lane];
        fprintf(stderr, "Z9_1508_COMMAND lane=%u requests=%" PRIu64
                " (write-only request recorded; physical effect unknown)\n", lane, count);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15083408 || addr == 0x15083418) && !(value & ~UINT32_C(0x7fff))) {
        s->event_group_1508[addr == 0x15083418] = value;
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && value == 1 &&
        (addr == 0x1508340c || addr == 0x1508341c)) {
        unsigned group = addr == 0x1508341c;
        if (s->event1508_group_model) {
            s->event_group_latched[group] = s->event_group_1508[group];
            s->event_group_requests[group]++;
            if (s->event_secondary_timing_model || s->event_output0_boundary_model ||
                s->event_programmed_clock_model) {
                /* Explicit opt-in command consumption: subsequent original
                 * read/OR/write requests must not replay historical lanes. */
                s->event_group_1508[group] = 0;
                if (group) {
                    s->event_output_group_running &= ~s->event_group_latched[group];
                } else {
                    s->event_output_group_running |= s->event_group_latched[group];
                }
                event_secondary_timing_update(s);
                event_front_boundary_update(s);
            }
        }
        fprintf(stderr, "Z9_1508_GROUP group=%u bitmap=%x (unmodeled output)\n",
                group, s->event_group_1508[group]);
        return; /* observed 40c2c764/784 group strobe; not a completion */
    }
    /* 40c2b734 / 40c2b778: paired requests with readable state. Bit-map
     * retention and W1S/W1C hypothesis only; no timed channel output yet.
     */
    if (s->bootstrap_fixtures && size == 4 && !(addr & 3) &&
        addr >= 0x15080010 && addr <= 0x1508002c) {
        unsigned group = (addr - 0x15080010) / 8;
        uint32_t mask = group == 3 ? 0x7fff : 1;
        if (!(value & ~mask)) {
            bool stopped_source = s->event1508_stop_model && group == 0 &&
                (addr & 4) && (value & s->event_control_1508[0] & 1) &&
                s->event_timing_active;
            uint32_t prev_g3 = s->event_control_1508[3];
            if (addr & 4) {
                s->event_control_1508[group] &= ~value;
            } else {
                s->event_control_1508[group] |= value;
            }
            if (group == 3 && s->z63_still) {
                if (!(prev_g3 & 0x200) && (s->event_control_1508[3] & 0x200)) {
                    s->z63_still_window_consumed = false;
                    s->event_control_1508[0] &= ~1u;
                }
                if (!s->z63_still_window_consumed && s->primary_d980_prepared &&
                    (s->event_control_1508[3] & 0x201) == 0x201) {
                    s->z63_still_source200_seen = true;
                }
            }
            fprintf(stderr, "Z9_1508_CONTROL group=%u state=%x (no output producer)\n",
                    group, s->event_control_1508[group]);
            event_timing_update(s);
            event_secondary_timing_update(s);
            if (s->event_front_boundary_pending &&
                ((s->event_control_1508[0] & 1) || !(s->event_control_1508[3] & 1))) {
                s->event_front_boundary_pending = false;
                s->event_front_boundary_cancelled++;
            }
            event_front_boundary_update(s);
            if (stopped_source) {
                /* 41166b34 clears OS mask40, 4116e9c0 -> 40c29b88
                 * clears group0, then waits for mask40. Original
                 * 4115a590 consumes primary global bit18 and sets mask40.
                 * Immediate drain of this status-only source is an explicit
                 * empty-pipeline assumption, never an image completion. */
                s->event_global0_pending |= 0x40000;
                s->event_stop_notifications++;
                event_global0_update_irq(s);
                fprintf(stderr, "Z9_1508_STOP cpu=%d pc=%" PRIx64
                        " group=0 pending=%x; empty source stopped, no pixels\n",
                        current_cpu ? current_cpu->cpu_index : -1,
                        current_cpu ? ARM_CPU(current_cpu)->env.pc : 0,
                        s->event_global0_pending);
            }
            return;
        }
    }
    if (s->bootstrap_fixtures && size == 4 && !(addr & 3) &&
        addr >= 0x1508008c && addr <= 0x150800cc &&
        (value == 0 || value == 2 || value == 3)) {
        /* 40c2bb98/40c2bcb4 channel control encodings. Retention only. */
        unsigned channel = (addr - 0x1508008c) / 4;
        uint32_t previous = s->event_mode_1508[channel];
        s->event_mode_1508[channel] = value;
        event_secondary_timing_update(s);
        primary_d980_single_mode(s, channel, previous, value);
        if (s->event1508_front_model && value == 3) {
            s->event_mode3_writes_1508[(addr - 0x1508008c) / 4]++;
        }
        return;
    }
    uint64_t *control = bus_control(s, addr, size);
    if (control && !(value & ~UINT64_C(0x10))) {
        *control = value;
        return;
    }
    /* 40c2c600 registers 15 callbacks then enables their bits; 40c2b83c
     * clears stale pending by W1C. There are still no event producers.
     */
    if (s->bootstrap_fixtures && addr == 0x15080044 && size == 4 &&
        !(value & ~UINT32_C(0x7fff))) {
        s->event_mask_1508 = value;
        event_channel_update_irq(s);
        return;
    }
    if (s->bootstrap_fixtures && addr == 0x15080048 && size == 4 &&
        !(value & ~UINT32_C(0x7fff))) {
        s->event_pending_1508 &= ~value;
        if (s->event1508_channel_model) {
            s->event_channel_acks++;
        }
        event_channel_update_irq(s);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && !(addr & 3) &&
        addr >= 0x15080000 && addr <= 0x1508000c &&
        !(value & ~(addr < 0x15080008 ? UINT32_C(0x7f) : UINT32_C(0x7ffff)))) {
        s->event_global_1508[(addr - 0x15080000) / 4] = value;
        fprintf(stderr, "Z9_FIXTURE 1508 setup addr=0x%" HWADDR_PRIx
                " value=0x%" PRIx64 "\n", addr, value);
        return; /* 40c2b6c0 splits a parameter into 7-bit / 19-bit fields.
                 * Retention only; no event source or frequency is inferred. */
    }
    /* Exact inactive engine setup in original 402aa0a8..402aa14c.
     * No accelerator data path or completion is claimed.
     */
    uint32_t *engine_word = engine_setup_word(s, addr, size);
    if (engine_word && value <= 1) {
        *engine_word = value;
        fprintf(stderr, "Z9_ENGINE_SETUP addr=%" HWADDR_PRIx " value=%" PRIx64
                "; retained configuration state, no frame/IRQ\n", addr, value);
        return;
    }
    uint32_t *output_select = engine_output_select_word(s, addr, size);
    if (output_select && !(value & ~UINT32_C(0x010f0f03))) {
        *output_select = value;
        return;
    }
    if (engine1548_control_write(s, addr, value, size)) {
        return;
    }
    if (s->engine1548_control_model && size == 4 && value == 1 &&
        (addr == 0x15482684 || addr == 0x15483684 ||
         addr == 0x15486684 || addr == 0x15487684)) {
        unsigned unit = (addr - 0x15480000) / 0x4000;
        unsigned lane = ((addr - 0x15480000) % 0x4000) >= 0x3000;
        /* Original 402ad800 writes request 1 unless low bits already 3.
         * Retain an outstanding request only: neither status bit 1 nor a
         * frame/IRQ is manufactured. Actual application remains unmodeled. */
        s->engine1548_layer_request[unit][lane] = 1;
        s->engine1548_layer_request_writes++;
        fprintf(stderr, "Z9_1548_LAYER_REQUEST addr=%" HWADDR_PRIx
                " value=1; retained request, no applied frame/IRQ\n", addr);
        return;
    }
    if (s->engine1548_config_model && s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15482214 || addr == 0x15486214) && !(value & ~UINT64_C(0x300))) {
        s->engine1548_requested_bank[(addr - 0x15480000) / 0x4000] = value;
        return; /* request retained, not acknowledged as an active frame */
    }
    uint32_t field_mask;
    if (zr_dsi_write(s, addr, value, size)) {
        return;
    }
    uint32_t *engine_field = engine1548_field_word(s, addr, size, &field_mask);
    if (engine_field && !(value & ~field_mask)) {
        *engine_field = value;
        engine1548_scanout_irq_update(s);
        return;
    }
    uint32_t *coefficient = engine1548_coefficient_word(s, addr, size, &field_mask);
    if (coefficient && !(value & ~field_mask)) {
        *coefficient = value;
        return;
    }
    uint32_t *engine_pending = engine1548_pending_word(s, addr, size);
    if (engine_pending) {
        *engine_pending &= ~value;
        if (s->engine1548_scanout_model && addr == 0x15485214 && value) {
            s->engine1548_scanout_acks++;
        }
        engine1548_scanout_irq_update(s);
        return;
    }
    uint32_t *output_field = engine1548_output_word(s, addr, size, &field_mask);
    if (output_field && !(value & ~field_mask)) {
        *output_field = value;
        return;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x15481100 || addr == 0x15485100 || addr == 0x15485104)) {
        unsigned index = addr == 0x15481100 ? 0 : (addr == 0x15485100 ? 1 : 2);
        s->engine_config[index] = value;
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && !(value & ~UINT32_C(0x11100000)) &&
        (addr == 0x0c850000 || addr == 0x16808000)) {
        s->peripheral_pair[addr == 0x16808000] = value;
        return; /* 40c1b1c4/308/340: global bits 28/24/20, no channel traffic */
    }
    if (s->bootstrap_fixtures && size == 4 &&
        ((addr == 0x0e000000 && value <= 1) ||
         (addr == 0x0e000004 && value == 1))) {
        fprintf(stderr, "Z9_FIXTURE multi-I/O init addr=0x%" HWADDR_PRIx " value=%" PRIx64 "\n", addr, value);
        return;
    }
    /* Original 40c16408 asserts/releases unit 0x20 then configures three banks.
     * Config retention only; per-channel traffic still stops as unmodeled.
     */
    if (s->bootstrap_fixtures && size == 4 && value == 0x2ff &&
        addr >= 0x0e005028 && addr <= 0x0e005c28 &&
        (addr - 0x0e005028) % 0x400 == 0) {
        fprintf(stderr, "Z9_FIXTURE four-channel init addr=0x%" HWADDR_PRIx " value=2ff\n", addr);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (addr == 0x0e100000 || addr == 0x0e110000 || addr == 0x0e120000) &&
        !(value & ~UINT32_C(0x90000000))) {
        if (s->serial_fixture && !(value & 0x80000000)) {
            unsigned bank = (addr - 0x0e100000) >> 16;
            for (unsigned ch = 0; ch < 11; ch++) {
                Z9SerialTransfer *t = &s->serial_transfer[ch];
                if (t->linked && (t->txch / 8 == bank || t->rxch / 8 == bank)) {
                    serial_abort(s, ch);
                }
            }
        }
        s->peripheral_global[(addr - 0x0e100000) >> 16] = value;
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && value == 0x4000 &&
        (addr == 0x0d154344 || addr == 0x0d154244)) {
        /* ZR YUVCMPM2 original40ed09ec/40ed0c10 use reset-ID0x27;
         * both pinned reset tables map it to bank+4 bit14. No YUVCMP
         * processing jobs are implemented. Revisit ownership when adding
         * that codec; this empty lifecycle never supplies data or an IRQ. */
        s->yuvcmp_released = addr == 0x0d154244;
        if (s->yuvcmp_released) { s->yuvcmp_reset_releases++; }
        else { s->yuvcmp_reset_asserts++; }
        fprintf(stderr, "Z9_YUVCMP_EMPTY_RESET released=%d; no codec work/completion\n", s->yuvcmp_released);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && value == 0x80 &&
        (addr == 0x0d154344 || addr == 0x0d154244)) {
        fprintf(stderr, "Z9_FIXTURE peripheral reset addr=0x%" HWADDR_PRIx " mask=80\n", addr);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 &&
        (value == 0x10000000 || value == 0x20000000 ||
         value == 0x40000000 || value == 0x80000000) &&
        (addr == 0x0d154344 || addr == 0x0d154244)) {
        /* Native 40c0a4ac/40c2da54, reset IDs 0x34..37; no core execution. */
        fprintf(stderr, "Z9_FIXTURE coprocessor reset addr=%" HWADDR_PRIx " mask=%x\n",
                addr, (uint32_t)value);
        return;
    }
    if (s->bootstrap_fixtures && s->primary20_empty_reset_model && size == 4 &&
        (value == 2 || (s->config150d_model && value == 0x200000)) &&
        (addr == 0x0d154340 || addr == 0x0d154240)) {
        /* ZR40e20954 pairs route20/reset-ID1 and route21/reset-ID21.
         * Original reset tables place them at bank0 bits1/21 respectively.
         * Retain independent reset ownership, never complete active work. */
        bool route21 = value == 0x200000;
        uint32_t unit = route21 ? 0x200000 : 0x100000;
        bool *asserted = route21 ? &s->primary21_reset_asserted : &s->primary20_reset_asserted;
        uint64_t *asserts = route21 ? &s->primary21_reset_asserts : &s->primary20_reset_asserts;
        uint64_t *releases = route21 ? &s->primary21_reset_releases : &s->primary20_reset_releases;
        if (s->engine150c_active & unit) {
            unknown_access(s, addr, value, size, true); return;
        }
        *asserted = addr == 0x0d154340;
        if (*asserted) { (*asserts)++; } else { (*releases)++; }
        fprintf(stderr, "Z9_PRIMARY_ROUTING_EMPTY_RESET unit=%u asserted=%d; no data/status/IRQ completion\n",
            route21 ? 21 : 20, *asserted);
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && value == 1 &&
        (addr == 0x0d154340 || addr == 0x0d154240)) {
        fprintf(stderr, "Z9_FIXTURE peripheral unit0 reset addr=0x%" HWADDR_PRIx "\n", addr);
        return; /* exact 40cbd698 -> 40c2d790/7d8 unit-0 initialization */
    }
    if (video_reset15_access(s,addr,value,size)) { return; }
    if (video_nr_reset_access(s,addr,value,size)) { return; }
    if (s->bootstrap_fixtures && size == 4 && value &&
        !(value & ~UINT32_C(0xfe7ff000)) &&
        (addr == 0x0d154348 || addr == 0x0d154248)) {
        /* Original table 416064b4, entries 0x40..49 -> bank+8, bits13..22;
         * IPU init entries 0x3f,0x4c..4f -> bit12 and bits25..28.
         * Original 402009e4 also releases bits29..31 as one RMW request.
         * Unmodeled devices have no active transactions to reset yet. */
        if (!wave5_external_reset(s,addr,value)) {
            unknown_access(s,addr,value,size,true);return;
        }
        if (addr == 0x0d154248) {
            s->peripheral_release8 |= value;
        } else {
            s->peripheral_release8 &= ~value;
        }
        fprintf(stderr, "Z9_FIXTURE peripheral reset addr=%" HWADDR_PRIx " mask=%x\n", addr, (uint32_t)value);
        return;
    }
    uint32_t *gpio = gpio_irq_word(s, addr, size);
    if (gpio && (addr & 0x1f) != 8) {
        if ((addr & 0x1f) == 0x10) {
            if (s->ccomp_gpio_model && !((addr >> 12) & 1)) {
                s->ccomp_gpio_acks += !!(s->gpio_irq_config[0][2] & value & 0x80);
            }
            if (s->capture_gpio_model && !((addr >> 12) & 1)) {
                s->capture_gpio_acks += ctpop32(s->gpio_irq_config[0][2] & value & 0x30);
            }
            s->gpio_irq_config[(addr >> 12) & 1][2] &= ~value;
        } else {
            *gpio = value;
        }
        capture_gpio_update(s);
        ccomp_gpio_update(s);
        return;
    }
    if (ccomp_gpio_write(s, addr, value, size)) { return; }
    if (s->bootstrap_fixtures && size == 4 &&
        addr >= 0x0e700000 && addr < 0x0e700b00 &&
        (addr & 255) == 0x60 && !(value & ~1u)) {
        unsigned ch = (addr - 0x0e700000) / 0x100;
        if (s->serial_fixture && value) {
            serial_abort(s, ch);
        }
        s->serial_reset[ch] = value;
        return;
    }
    if (s->serial_fixture && size == 4 &&
        addr >= 0x0e700000 && addr < 0x0e700b00 && (addr & 255) == 0x28) {
        unsigned ch = (addr - 0x0e700000) / 0x100;
        s->serial_pio[ch].pending &= ~value;
        serial_pio_update(s, ch);
        return;
    }
    if (s->serial_fixture && size == 4 && value <= 1 &&
        addr >= 0x0e700000 && addr < 0x0e700b00 && (addr & 255) == 0x64) {
        unsigned ch = (addr - 0x0e700000) / 0x100;
        if (!value || s->serial_pio[ch].active) {
            s->serial_pio[ch].start = value;
            return;
        }
    }
    if (s->serial_fixture && size == 4 && value <= UINT16_MAX &&
        addr >= 0x0e700000 && addr < 0x0e700b00 && !(addr & 255)) {
        unsigned ch = (addr - 0x0e700000) / 0x100;
        Z9SerialPIO *p = &s->serial_pio[ch];
        if (p->active && p->tx_queued < ARRAY_SIZE(p->tx)) {
            /* Native 40c150e4 uses halfword RAM containers for 9-bit words.
             * Functional shifting retains only configured low data bits. */
            p->tx[(p->tx_head + p->tx_queued) % ARRAY_SIZE(p->tx)] =
                value & ((1u << p->word_bits) - 1);
            p->tx_queued++;
            p->written++;
            serial_pio_update(s, ch);
            serial_write_peer_schedule(s, ch);
            return;
        }
    }
    uint64_t *window = bus_window(s, addr, size);
    if (s->bootstrap_fixtures && window) {
        *window = value;
        return;
    }
    if (s->bootstrap_fixtures && s->pcie_link_diagnostic_mask &&
        addr == 0x17a00080 && size == 4 && !(value & ~UINT64_C(7))) {
        s->pcie_port_selection = value;
        return;
    }
    uint32_t pcie_wrapper_mask;
    uint32_t *pcie_wrapper = pcie_wrapper_word(s, addr, size, &pcie_wrapper_mask);
    if (pcie_wrapper && !(value & ~(uint64_t)pcie_wrapper_mask)) {
        *pcie_wrapper = value;
        if (s->pcie_intx_model) {
            z9_pcie_intx_update(s);
        }
        return;
    }
    if (s->pcie_intx_model && addr == 0x17b800e8 && size == 4 &&
        !(value & ~UINT64_C(0xf000f000))) {
        s->pcie_intx_pending &= ~value;
        s->pcie_intx_acks++;
        z9_pcie_intx_update(s);
        return;
    }
    if (pcie_wrapper_init_write(s, addr, value, size)) {
        return;
    }
    uint32_t pcie_syscon_mask;
    uint32_t *pcie_syscon = pcie_syscon_word(s, addr, size, &pcie_syscon_mask);
    if (pcie_syscon && !(value & ~(uint64_t)pcie_syscon_mask)) {
        *pcie_syscon = value;
        return;
    }
    uint32_t *pcie_qos = pcie_qos_word(s, addr, size);
    if (pcie_qos && (value == 0x110014 || value == 0x110020)) {
        *pcie_qos = value;
        return;
    }
    if (s->bootstrap_fixtures && bus_retention(addr, size)) {
        s->bus_config[((addr - 0x14000000) >> 14) * 2 + ((addr & 8) >> 3)] = value;
        return;
    }
    if (s->bootstrap_fixtures && size == 4 && syscon_retention(s, addr)) {
        if (addr == 0x0d158000 &&
            (value < 0xaa01 || value > 0xaa03)) {
            unknown_access(s, addr, value, size, true);
            return;
        }
        if (s->ccomp_gpio_model && addr == 0x0d15100c) {
            value = (value & ~UINT64_C(0x1080)) |
                (s->ccomp_gpio_request ? 0x1000 : 0) | (s->ccomp_gpio_level ? 0x80 : 0);
        }
        if (s->capture_gpio_model && addr == 0x0d15100c) {
            /* External input pins remain owned by the input source. Preserve
             * existing MCU peer writes to unrelated bits2/3 of this word. */
            value = (value & ~UINT64_C(0x30)) | (s->capture_gpio_levels << 4);
        }
        s->syscon[(addr - 0x0d150000) / 4] = value;
        if (addr == 0x0d158000) {
            /* 4118a480 polling; 40c2fc20 interrupt-driven transitions.
             * Apply requested gates before completion. No analog PLL timing.
             */
            if (value & 1) {
                s->syscon[0x8018 / 4] |= s->syscon[0x8020 / 4];
                s->syscon[0x800c / 4] |= 0x10;
            }
            if (value & 2) {
                s->syscon[0x8018 / 4] &= ~s->syscon[0x8040 / 4];
                s->syscon[0x800c / 4] |= 0x20;
            }
            fprintf(stderr, "Z9_CLOCK command=%" PRIx64 " gates=%x pending=%x mask=%x\n",
                    value, s->syscon[0x8018 / 4], s->syscon[0x800c / 4],
                    s->syscon[0x8008 / 4]);
        }
        if (addr == 0x0d158010) {
            s->syscon[0x800c / 4] &= ~value;
        }
        if (addr == 0x0d158000 || addr == 0x0d158008 || addr == 0x0d158010) {
            clock_update_irq(s);
        }
        return;
    }
    if (addr >= 0x0f000000 && addr + size <= 0x0f000040) {
        unsigned off = addr - 0x0f000000;
        for (unsigned i = 0; i < size; i++) {
            s->uart[off + i] = value >> (8 * i);
        }
        if ((off & 15) == 4) {
            fputc(value & 255, stdout);
            fflush(stdout);
        }
        return;
    }
    /* UART0 pin/clock setup observed at 40176e70..40176e88. */
    if (size == 4 && (addr == 0x0d151118 || addr == 0x0d151218 ||
                      addr == 0x0d151318 || addr == 0x0d151418)) {
        fprintf(stderr, "Z9_UART_SETUP addr=0x%" HWADDR_PRIx
                " value=0x%" PRIx64 "\n", addr, value);
        return;
    }
    if (size == 4 && addr == 0x0d154244 && !(value & ~0xe)) {
        for (unsigned i = 1; i < 4; i++) {
            if (value & (1u << i)) {
                CPUState *cs = arm_get_cpu_by_id(i);
                uint8_t buf[8];
                address_space_read(&address_space_memory,
                    0x0821ffd8 + (i - 1) * 8, MEMTXATTRS_UNSPECIFIED, buf, 8);
                uint64_t entry = ldq_le_p(buf);
                if (!cs || entry != 0x40160000) {
                    unknown_access(s, addr, value, size, true);
                    return;
                }
                int ret = arm_set_cpu_on_and_reset(i);
                if (ret != QEMU_ARM_POWERCTL_RET_SUCCESS &&
                    ret != QEMU_ARM_POWERCTL_ALREADY_ON) {
                    unknown_access(s, addr, value, size, true);
                    return;
                }
                s->power_status |= 1u << i;
                fprintf(stderr, "Z9_CPU_RELEASE cpu=%u entry=0x%" PRIx64
                        " result=%d\n", i, entry, ret);
            }
        }
        return;
    }
    /* Original 401608d0 and 4016090c: SoC security/timer setup writes.
     * Only these exact writes are accepted; readback semantics unknown.
     */
    if (size == 4 && ((addr == 0x0d100004 && value == UINT32_MAX) ||
                     (addr == 0x0d140000 && value == 1))) {
        fprintf(stderr, "Z9_SETUP write addr=0x%" HWADDR_PRIx
                " value=0x%" PRIx64 "\n", addr, value);
        return;
    }
    if (service_controller_write(s, addr, value, size)) {
        return;
    }
    if (service_cluster_write(s, addr, value, size)) {
        return;
    }
    unknown_access(opaque, addr, value, size, true);
}


/*
 * The sensor's frame timing while capture group 0 is off. ../z9-qemu's
 * frame timing (event_timing_expire: aux0, channel, global0 bit 7, global1
 * bit 7, and with this board statistics and engine 0x150c's bit 2) runs
 * only while groups 0 and 3 of the 0x1508 block are enabled, and restarts
 * its period whenever they are. This image turns group 0 off and on again
 * every frame or two while live view runs, a sensor-mode cycle: each frame
 * sub_41169F08 (from CaptureSequence's sub_40F3F814) stops group 0
 * (0x4116a050 -> sub_4116E6A8(0)) when the cycle at 0xa04ce11a8 calls for
 * it; the channel-0 frame callback sub_4115C5D0 (the 0x1508 channel
 * handler sub_40C2B438 dispatches +0x48 bit 0 to it) counts 0xa04ce11a8 up
 * to 0xa04ce11aa and tells CaptureSequence 0x203000c, whose handler
 * (sub_40F3FA6C, 0x40f4009c) arms the restart (event 0x20 -> sub_40F3AD88
 * -> sub_4116A4BC), which waits for flag 4 of 0xa04ce0da0 -- set by the
 * global0 callback sub_4115C8A4 on status bit 7, the next frame boundary
 * -- and turns group 0 back on (sub_4116E694(0)). With the timing stopped
 * there was no frame to count and no boundary: group 0 stayed off, the
 * per-frame engine 0x150c and statistics inputs stopped with it, live view
 * stalled after about a second, and CaptureSequence's frame watchdog ended
 * it with error 0x40. And with the period restarted at each enable, a
 * group that is on for less than a period never saw a frame at all.
 *
 * z63-sensor-vd (default on): once capture has run, the frame clock keeps
 * its period while group 3 is on and engine 0x150c's primary path (engine
 * bit 1) is live and not being stopped -- the image pipeline still expects
 * the sensor's frames. At a tick with group 0 off it raises only the
 * sensor's own frame events, channel bit 0 and global0 bit 7, through the
 * z9 model's pending words, masks and W1C; the capture events (aux0,
 * statistics, engine 0x150c bit 2, a RAW frame) stay with group 0.
 * DECLARED: the sensor's frame timing carries on while a capture group is
 * disabled; nothing of the stream is produced then.
 */
bool z63_sensor_timing(NikonZ9State *s)
{
    uint32_t live = s->engine150c_active & ~s->engine150c_stop_requested;

    return s->z63_sensor_vd && s->z63_sensor_started &&
           s->event1508_timing_model && s->event_timing_period_ns &&
           (s->event_control_1508[3] & 1) && (live & 2);
}
