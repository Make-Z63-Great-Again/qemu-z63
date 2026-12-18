// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_movie_be16(uint8_t *p, unsigned v)
{
    p[0] = v >> 8;
    p[1] = v;
}

void z63_movie_be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

size_t z63_movie_box(GByteArray *b, const char *type)
{
    size_t at = b->len;

    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    g_byte_array_append(b, (const uint8_t *)type, 4);
    return at;
}

void z63_movie_box_end(GByteArray *b, size_t at)
{
    z63_movie_be32(b->data + at, b->len - at);
}

void z63_movie_matrix(GByteArray *b)
{
    static const uint8_t matrix[36] = {
        0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };

    g_byte_array_append(b, matrix, sizeof(matrix));
}

void z63_movie_moov(Z63Movie *m, GByteArray *b)
{
    uint32_t frames = m->frames;
    uint32_t duration = frames * 1000 / Z63_MOVIE_FPS;
    size_t moov, mvhd, trak, tkhd, mdia, mdhd, hdlr, minf, dinf, dref;
    size_t url, stbl, stsd, avc1, avcc, box;
    uint8_t w[16];

    moov = z63_movie_box(b, "moov");
    mvhd = z63_movie_box(b, "mvhd");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0", 8);
    memset(w, 0, sizeof(w));
    z63_movie_be32(w, 1000);
    z63_movie_be32(w + 4, duration);
    g_byte_array_append(b, w, 8);
    z63_movie_be32(w, 0x00010000);
    z63_movie_be16(w + 4, 0x0100);
    g_byte_array_append(b, w, 6);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0\0\0", 10);
    z63_movie_matrix(b);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0"
                            "\0\0\0\0\0\0\0\0"
                            "\0\0\0\0\0\0\0\0", 24);
    z63_movie_be32(w, 2);
    g_byte_array_append(b, w, 4);
    z63_movie_box_end(b, mvhd);

    trak = z63_movie_box(b, "trak");
    tkhd = z63_movie_box(b, "tkhd");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\3", 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0", 8);
    z63_movie_be32(w, 1);
    g_byte_array_append(b, w, 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    z63_movie_be32(w, duration);
    g_byte_array_append(b, w, 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0", 8);
    z63_movie_be16(w, 0);
    z63_movie_be16(w + 2, 0);
    z63_movie_be16(w + 4, 0);
    z63_movie_be16(w + 6, 0);
    g_byte_array_append(b, w, 8);
    z63_movie_matrix(b);
    z63_movie_be32(w, 320 << 16);
    z63_movie_be32(w + 4, 240 << 16);
    g_byte_array_append(b, w, 8);
    z63_movie_box_end(b, tkhd);

    mdia = z63_movie_box(b, "mdia");
    mdhd = z63_movie_box(b, "mdhd");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0", 8);
    z63_movie_be32(w, 30000);
    z63_movie_be32(w + 4, frames * 1000);
    g_byte_array_append(b, w, 8);
    z63_movie_be16(w, 0x55c4);
    g_byte_array_append(b, w, 2);
    g_byte_array_append(b, (const uint8_t *)"\0\0", 2);
    z63_movie_box_end(b, mdhd);

    hdlr = z63_movie_box(b, "hdlr");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    g_byte_array_append(b, (const uint8_t *)"vide", 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0\0\0\0\0", 12);
    g_byte_array_append(b, (const uint8_t *)"VideoHandler", 13);
    z63_movie_box_end(b, hdlr);

    minf = z63_movie_box(b, "minf");
    box = z63_movie_box(b, "vmhd");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\1", 4);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\0", 8);
    z63_movie_box_end(b, box);
    dinf = z63_movie_box(b, "dinf");
    dref = z63_movie_box(b, "dref");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\1", 8);
    url = z63_movie_box(b, "url ");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\1", 4);
    z63_movie_box_end(b, url);
    z63_movie_box_end(b, dref);
    z63_movie_box_end(b, dinf);

    stbl = z63_movie_box(b, "stbl");
    stsd = z63_movie_box(b, "stsd");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0\0\1", 8);
    avc1 = z63_movie_box(b, "avc1");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0\0\0", 6);
    z63_movie_be16(w, 1);
    g_byte_array_append(b, w, 2);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0"
                            "\0\0\0\0\0\0\0\0\0\0\0\0", 16);
    z63_movie_be16(w, 320);
    z63_movie_be16(w + 2, 240);
    z63_movie_be32(w + 4, 0x00480000);
    z63_movie_be32(w + 8, 0x00480000);
    g_byte_array_append(b, w, 12);
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    z63_movie_be16(w, 1);
    g_byte_array_append(b, w, 2);
    g_byte_array_append(b, (const uint8_t *)""
                            "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
                            "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 32);
    z63_movie_be16(w, 0x0018);
    z63_movie_be16(w + 2, 0xffff);
    g_byte_array_append(b, w, 4);

    avcc = z63_movie_box(b, "avcC");
    g_byte_array_append(b, (const uint8_t *)"\1", 1);
    g_byte_array_append(b, z63_movie_sps + 1, 3);
    g_byte_array_append(b, (const uint8_t *)"\xff\xe1", 2);
    z63_movie_be16(w, sizeof(z63_movie_sps));
    g_byte_array_append(b, w, 2);
    g_byte_array_append(b, z63_movie_sps, sizeof(z63_movie_sps));
    g_byte_array_append(b, (const uint8_t *)"\1", 1);
    z63_movie_be16(w, sizeof(z63_movie_pps));
    g_byte_array_append(b, w, 2);
    g_byte_array_append(b, z63_movie_pps, sizeof(z63_movie_pps));
    z63_movie_box_end(b, avcc);
    z63_movie_box_end(b, avc1);
    z63_movie_box_end(b, stsd);

    box = z63_movie_box(b, "stts");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    z63_movie_be32(w, 1);
    g_byte_array_append(b, w, 4);
    z63_movie_be32(w, frames);
    z63_movie_be32(w + 4, 1000);
    g_byte_array_append(b, w, 8);
    z63_movie_box_end(b, box);

    box = z63_movie_box(b, "stsc");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    z63_movie_be32(w, 1);
    g_byte_array_append(b, w, 4);
    z63_movie_be32(w, 1);
    z63_movie_be32(w + 4, 1);
    z63_movie_be32(w + 8, 1);
    g_byte_array_append(b, w, 12);
    z63_movie_box_end(b, box);

    box = z63_movie_box(b, "stsz");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    memset(w, 0, 4);
    g_byte_array_append(b, w, 4);
    z63_movie_be32(w, frames);
    g_byte_array_append(b, w, 4);
    for (uint32_t i = 0; i < frames; i++) {
        z63_movie_be32(w, g_array_index(m->sizes, uint32_t, i));
        g_byte_array_append(b, w, 4);
    }
    z63_movie_box_end(b, box);

    box = z63_movie_box(b, "stco");
    g_byte_array_append(b, (const uint8_t *)"\0\0\0\0", 4);
    z63_movie_be32(w, frames);
    g_byte_array_append(b, w, 4);
    for (uint32_t i = 0; i < frames; i++) {
        z63_movie_be32(w, g_array_index(m->offsets, uint32_t, i));
        g_byte_array_append(b, w, 4);
    }
    z63_movie_box_end(b, box);

    z63_movie_box_end(b, stbl);
    z63_movie_box_end(b, minf);
    z63_movie_box_end(b, mdia);
    z63_movie_box_end(b, trak);
    z63_movie_box_end(b, moov);
}

void z63_movie_sample(Z63Movie *m)
{
    uint8_t head[4], filler[4] = { 0x0c, 0xfc, 0xff, 0xff };
    uint32_t filler_len = 3500, sample;
    long at = ftell(m->fp);

    if (at < 0 || (uint64_t)at > UINT32_MAX) {
        if (!m->overrun_logged) {
            error_report("Z63_MOVIE: file passed 4 GiB; samples stop, the "
                         "container is still finalized");
            m->overrun_logged = true;
        }
        return;
    }
    sample = 4 + sizeof(z63_movie_idr) + 4 + filler_len;
    z63_movie_be32(head, sizeof(z63_movie_idr));
    fwrite(head, 1, 4, m->fp);
    fwrite(z63_movie_idr, 1, sizeof(z63_movie_idr), m->fp);
    z63_movie_be32(head, filler_len);
    fwrite(head, 1, 4, m->fp);
    fwrite(filler, 1, 4, m->fp);       /* type 12 filler NAL */
    for (uint32_t i = 4; i < filler_len; i++) {
        fputc(0xff, m->fp);
    }
    g_array_append_val(m->sizes, sample);
    g_array_append_val(m->offsets, at);
    m->frames++;
    m->bytes += sample;
}

void z63_movie_tick(void *opaque)
{
    Z63Movie *m = opaque;

    if (!m->recording) {
        return;
    }
    z63_movie_sample(m);
    timer_mod(m->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              Z63_MOVIE_TICK_NS);
}

void z63_movie_start(Z63Movie *m)
{
    static const uint8_t ftyp[] = {
        0x00, 0x00, 0x00, 0x18, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm',
        0x00, 0x00, 0x02, 0x00, 'i', 's', 'o', 'm', 'a', 'v', 'c', '1',
    };
    uint8_t mdat[8] = { 0, 0, 0, 0, 'm', 'd', 'a', 't' };

    if (m->recording || !m->path) {
        return;
    }
    m->fp = fopen(m->path, "wb");
    if (!m->fp) {
        error_report("Z63_MOVIE: cannot open %s: %s", m->path,
                     strerror(errno));
        return;
    }
    fwrite(ftyp, 1, sizeof(ftyp), m->fp);
    m->mdat_at = ftell(m->fp);
    fwrite(mdat, 1, sizeof(mdat), m->fp);
    g_array_set_size(m->sizes, 0);
    g_array_set_size(m->offsets, 0);
    m->frames = 0;
    m->bytes = 0;
    m->overrun_logged = false;
    m->recording = true;
    error_report("Z63_MOVIE: REC start -> %s (model-side sink; the RTOS "
                 "file service is not reached)", m->path);
    timer_mod(m->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              Z63_MOVIE_TICK_NS);
}

void z63_movie_stop(Z63Movie *m)
{
    GByteArray *moov;
    uint8_t len[4];
    long end;

    if (!m->recording) {
        return;
    }
    timer_del(m->timer);
    m->recording = false;
    end = ftell(m->fp);
    if (end < 0) {
        end = 0;
    }
    z63_movie_be32(len, end - m->mdat_at);
    if (fseek(m->fp, m->mdat_at, SEEK_SET) == 0) {
        fwrite(len, 1, 4, m->fp);
        fseek(m->fp, 0, SEEK_END);
    }
    moov = g_byte_array_new();
    z63_movie_moov(m, moov);
    fwrite(moov->data, 1, moov->len, m->fp);
    g_byte_array_free(moov, true);
    fflush(m->fp);
    fclose(m->fp);
    m->fp = NULL;
    error_report("Z63_MOVIE: REC stop, %" PRIu64 " frames, %" PRIu64
                 " sample bytes, moov written", m->frames, m->bytes);
}

void z63_movie_keys(Z63Movie *m, const char *list)
{
    g_auto(GStrv) tokens = g_strsplit_set(list ? list : "", ":,", -1);
    bool has_keys = !list || !*list;
    bool movie = false;

    for (char **t = tokens; *t; t++) {
        if (!**t) {
            continue;
        }
        if (!strncmp(*t, "lever=", 6)) {
            if (!strcmp(*t + 6, "video")) {
                m->video_mode = true;
            } else if (!strcmp(*t + 6, "photo")) {
                m->video_mode = false;
            }
        } else if (!strchr(*t, '=')) {
            has_keys = true;
            if (!strcmp(*t, "movie")) {
                movie = true;
            }
        }
    }
    if (has_keys) {
        m->movie_held = movie;
    }
    if (m->movie_held && m->video_mode) {
        z63_movie_start(m);
    } else if (m->recording) {
        z63_movie_stop(m);
    }
}

void z63_movie_init(Z63Movie *m, const char *path)
{
    m->path = g_strdup(path);
    m->sizes = g_array_new(false, false, sizeof(uint32_t));
    m->offsets = g_array_new(false, false, sizeof(uint32_t));
    m->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_movie_tick, m);
}
