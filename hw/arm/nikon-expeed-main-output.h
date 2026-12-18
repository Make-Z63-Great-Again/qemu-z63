/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_MAIN_OUTPUT_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_MAIN_OUTPUT_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Explicit functional fourth ISP output and registered YUVCMP source view.
 * Native configuration relates logical C0 aliases to real backing RAM.
 * This optional model stores uncompressed NV12 byte8 or packed10 big-word data;
 * it does not implement Nikon YUVCMP, ISP arithmetic or physical bus timing.
 * The existing Bayer tone path has eight effective component bits. No
 * firmware PC, task flag, version or display address selects this behavior.
 */
#include <zlib.h>

#define WL_MAIN_HEADER 64
#define WL_MAIN_SURFACES 32

typedef struct WlMainSurface {
    bool valid, leased, transported;
    unsigned width, height, storage_height, stride, table, table_row, source_format;
    uint64_t alias[2], physical[2], bytes[2], epoch;
    uint64_t capacity[2], stored[2];
} WlMainSurface;

/* Read-only bounded production evidence, retained when slots are recycled. */
typedef struct WlMainProduction {
    uint64_t time_ns, epoch, physical[2], alias[2];
    unsigned bank, row, selected, table, table_row;
} WlMainProduction;

typedef struct WlMainOutputState {
    WlMainSurface surface[WL_MAIN_SURFACES];
    WlMainProduction history[128];
    uint8_t *cache;
    const NikonRawPixels *cache_source;
    uint8_t *packed_packet[2];
    uLongf packet_bytes[2];
    uint32_t cache_crc;
    unsigned cache_w, cache_h, cache_storage_h, cache_stride, cache_format;
    unsigned source_w, source_h, source_white;
    uint64_t frames, bytes, rejects, blocked, cache_builds, acquisitions, releases;
    uint64_t transport_frames, packet_builds;
    const char *rejection;
} WlMainOutputState;

typedef struct WlMainPlan {
    bool active;
    unsigned slot, bank, row;
    WlMainSurface surface;
} WlMainPlan;

static const uint32_t main_table_bases[] = {0x15649000,0x15649800,0x15661000};
/* Output and reader clients have separate alias namespaces. Original client
 * dispatch selects +9000/+9800 versus +21000 from the common15640000 base.
 * Native566 enables both with the same aliases and different backing rows.
 * These are functional routes; physical compression remains unimplemented. */
static const uint32_t main_output_table_bases[] = {0x15649000,0x15649800};

/* Both four-row groups share the controller's geometry/format registers.
 * The original client writes group0 at +280/+2a0 and group1 at +380/+3a0.
 * Keep group identity in table_row rather than treating +100 as a controller. */
unsigned main_row_offset(unsigned row);

uint32_t main_register(NikonZ9State *s, uint32_t address);

uint64_t main_pointer(NikonZ9State *s, uint32_t address);

bool main_overlap(uint64_t a,uint64_t an,uint64_t b,uint64_t bn);

bool video_main_armed(NikonZ9State *s);

bool video_main_locked(NikonZ9State *s,uint64_t address,uint64_t bytes);

int main_reject(WlMainOutputState *m,const char *reason);

/* A producer row can be rebound while a separate reader still names its old
 * physical frame. Keep bounded metadata for actual RAM, not a row-index cache.
 * At most24 pairs are named by these three eight-row ports; spare slots allow
 * a new production while preserving all named or borrowed frames. */
bool main_surface_named(NikonZ9State *s,const WlMainSurface *f);

int video_main_prepare(NikonZ9State *s,const NikonRawPixels *pixels,uint64_t epoch,
    const uint32_t *ring,unsigned bank,unsigned row,const uint64_t *preview,
    const uint64_t *preview_bytes,WlMainPlan *plan,bool primary);

bool video_main_commit(NikonZ9State *s,const WlMainPlan *plan);

uint64_t video_main_physical_bytes(NikonZ9State *s,unsigned token,unsigned plane);

bool video_main_read(NikonZ9State *s,unsigned token,unsigned plane,uint8_t **decoded);


/* The row DMA client reads one logical plane after codec result retirement.
 * A retired codec token is not erased RAM. Resolve the current reader table
 * to an actually produced backing and read its bytes/packet, without reviving
 * encoder ownership or synthesizing a new frame. */
int video_main_dma_snapshot(NikonZ9State *s,uint64_t source,uint64_t span,
    uint8_t **snapshot,uint64_t *backing,uint64_t *stored);

/* Reader-side aliases may select a different producer row. Never use
 * alias equality across clients as proof of actual frame identity. */
int video_main_reader_route(NikonZ9State *s,unsigned ybus,unsigned uvbus,
    unsigned width,unsigned height,unsigned sy,unsigned sc,unsigned format,uint64_t *physical);

/* Source-only alias resolution. Program/work/bitstream DMA retains its own
 * existing address translator. A registered but unproduced or mixed pair
 * is rejected; it cannot fall back to zero-filled code-address RAM. */
int video_main_resolve(NikonZ9State *s,unsigned ybus,unsigned uvbus,
    unsigned width,unsigned height,unsigned visible_width,unsigned visible_height,
    unsigned sy,unsigned sc,unsigned format,uint64_t *physical,unsigned *token);

void video_main_acquire(NikonZ9State *s,unsigned token);

void video_main_release(NikonZ9State *s,unsigned token);

bool get_video_main_model(Object *obj,Error **errp);

void set_video_main_model(Object *obj,bool value,Error **errp);

char *get_video_main_state(Object *obj,Error **errp);

#endif /* HW_ARM_NIKON_EXPEED_MAIN_OUTPUT_PUBLIC_H */
