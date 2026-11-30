/* mvfg.inc - the game MOTION-VECTOR FRAME GENERATION (G6_MVFG=1; 2026-11-28, AI-assisted; MVFG-DESIGN.md phase 3,
 * HANDOFF item 51). Included by loop_label_inline.inc after mvview.inc (it uses mvview's upscaler hook, its
 * descriptor snapshot mv_snapshot and its two dummy views for the game's motion and depth).
 *
 * /data/ps5-fg-mvfg (live) switches the chain from LSFG to this generator; removing it switches back (LSFG's
 * history restarts). Everything else stays: the inline block, the frame ring, the output images the present thread
 * shows, the pacing. Per block j (recorded at frame j's publish, run at frame j+1's flip - item 50's command-buffer
 * ring keeps its tables and push constants alive until then):
 *   pass 0  snapshot the live motion + depth (frame j+1's, items 48/50) into ring slot (j+1) % 3, tagged j+1;
 *   then, if the previous block snapshotted frame j:
 *   pass 1  dilate frame j's motion (nearest depth in 3x3); clear the scatter keys and level 0
 *   pass 2,3 scatter B's texels to t (2x2, nearest depth wins: atomicMax), then their motion
 *   pass 4,5 pyramid down (farthest valid) and up (holes take the parent), per generated frame
 *   pass 7  (HUD boxes on, PR #27) is the minimap / compass up? once per block, for both resolves
 *   pass 6  resolve each generated frame at 4K into LSFG's output image (mvfg.comp has the details).
 * The GPU checks the tags itself: a frame whose snapshot never ran is shown as itself, not guessed. */

#include "mvfg_spv.h"

#define FG_RW 2560u
#define FG_RH 1440u
#define FG_OW 3840u
#define FG_OH 2160u
#define FG_LEVELS 6 /* 1280x720 .. 40x23 */
#define FG_PASSES 9

struct fg_push
{
    uint32_t seq, ntimes;
    float t0, t1, t;
    uint32_t half_, hud_mask, stale; /* stale: bit 0 = no new motion (a menu), bit 1 = this frame starts a camera cut */
    uint32_t rw, rh; /* the live render size, from the motion texture's descriptor */
    float s;         /* FG_OW / rw */
};
static volatile uint32_t *g_fg_tags_cpu = nullptr;
/* the snapshot at the game's upscaler (PASS 8; 7 is the HUD check of PR #27). The worker builds one inline block per ring slot for the
 * current descriptors (double-buffered: rebuilt into the set not in use when the descriptors change); the apply hook
 * copies the right one into the game's DCB. /data/ps5-fg-nosnapapply = the old snapshot at the flip. */
#define SNAP_MAX_WORDS 16384u
struct fg_snap_blk
{
    uint32_t n;
    uint32_t buf[SNAP_MAX_WORDS];
};
static fg_snap_blk g_snapblk[2][3];
static VkCommandBuffer g_snapcmd[2][3] = {};
static volatile int g_snap_set = -1;
static uint32_t g_snap_key[16] = {};
/* each set's own descriptors (motion, depth: 8 words each), written before the set is published: the apply hook
 * inserts a set's block only while the game's descriptors still match them (a moved target would be copied from the
 * old address until the worker rebuilds) */
static uint32_t g_snap_setkey[2][16] = {};
/* the frame each set was last inserted for: a set is rebuilt only once its last copy has long run on the GPU */
static volatile uint64_t g_snap_set_frame[2] = {};
static volatile uint64_t g_snap_keymiss = 0, g_snap_rebuild_waits = 0;
static volatile bool g_snap_on = true, g_snap_user_off = false;
static volatile uint64_t g_snap_inserted = 0, g_snap_bad = 0, g_snap_rebuilds = 0, g_snap_build_fails = 0, g_snap_samecb = 0;
static volatile uint64_t g_snap_last_seq = 0;
extern "C" uint32_t ps5vk_ps5_build_inline(VkCommandBuffer cmd, uint32_t *dst, uint32_t max_words,
                                            const void *wait_address, uint32_t wait_value, uint32_t *marker,
                                            uint32_t marker_value);
static void fg_dispatch(VkCommandBuffer cmd, int pass, VkDescriptorSet set, const struct fg_push &pc, uint32_t w, uint32_t h);
static void mvfg_snap_rebuild(const uint32_t words[3][8], uint32_t rw, uint32_t rh, float s, uint64_t seq);
static uint32_t g_fg_rw = 0, g_fg_rh = 0;
static uint64_t g_fg_res_changes = 0, g_fg_res_bad = 0;
/* real frames until the ring holds only snapshots at the current render size (one size a block, not a slot: after a
 * change the older slots were written at the old size), and while the size is out of what the buffers hold */
static uint64_t g_fg_res_settle = 0;
static bool g_fg_res_out = false;
/* the fixed HUD rectangles (minimap, compass) shown from the nearer real frame; /data/ps5-fg-nohudmask turns it off */
static volatile bool g_fg_hud_mask = true;
/* a /data/ps5-fg-* switch (a file or folder) */
static bool fg_flag(const char *path)
{
    return sw_on(path); /* loop_label_inline.inc: the cached switches (no file I/O on the worker) */
}
static volatile bool g_fg_hud_rects = true; /* the fixed minimap / compass rectangles too (with the menu's HUD edges) */
static volatile bool g_fg_hdr_packed = true; /* HDR out: packed 2:10:10:10 on every console; /data/ps5-fg-hdr8bit = 8-bit, for diagnosis - mvfg.comp bytes() */
/* HDR output (after Swordpdf/ps5-mvfg PR #8): the game's display buffers are 2:10:10:10 words instead of four bytes,
 * and the shaders unpack them (mvfg.comp px()). Found from the game's own buffer (mvfg_detect_hdr), with the pixel
 * format the game registered as a veto (mvfg_registered_fmt): 8-bit registered means never unpack. Config hdr = on /
 * off (or /data/ps5-fg-hdr, /data/ps5-fg-sdr) forces it. Until it is known the real frames are shown, never a guess.
 * LSFG's passes do not know the layout, so with HDR output only the motion-vector generator gives a correct picture
 * (unless lsfg_hdr is on). */
static volatile bool g_fg_hdr = false;
static bool g_fg_hdr_known = false;          /* the test has answered, the registered format vetoed, or a switch forced it */
static int g_fg_hdr_votes = 0;
static int g_fg_veto_votes = 0;              /* polls in a row the test said 10-bit on an 8-bit registration */
static volatile bool g_fg_veto_clash = false; /* ... 3 of them: the two disagree - paused (mvfg_check_reg_format) */
/* the menu's "HUD boxes" (live): ALWAYS = the HUD boxes always on with the minimap's full rectangle (main's default
 * since e7eeef8; a Pro 13.00 SDR test: #27's check missed the minimap in a moving scene). DETECT uses #27's check
 * instead: the boxes only while the minimap / compass is seen on screen (it worked on a base PS5 at 4.51, where ALWAYS
 * leaves a box in the corner). AUTO (the default): DETECT on a base PS5, ALWAYS on a Pro. "HUD edges" BLEND (/data/ps5-fg-nohudmask) turns the boxes and the alpha rule off. */
static volatile bool g_fg_hud_always = true;
/* LSFG with 10-bit buffers (PR #29, OPT-IN: the menu's "LSFG in HDR" = /data/ps5-fg-lsfg-hdr, live): its frame and output views
 * are read and written as 2_10_10_10 (lsfg_hdr.inc), so HDR no longer selects mvfg by itself - the mvfg setting decides,
 * as in SDR. Off (the default), or when that path cannot work here (lsfg_hdr_unavailable), HDR selects mvfg. */
static volatile bool g_fg_lsfg_hdr = false;
static bool lsfg_hdr_unavailable(void); /* lsfg_hdr.inc: the 10-bit path cannot work here -> HDR selects mvfg */
/* Our 4 display buffers keep the pixel format of the registration they were appended to (the reghook passes the
 * game's attribute of that call). If the game's latest registration has another format while ours were not appended
 * to it again (a different buffer set), ours are not presented: fg_wanted() is false, the loop pauses and the game's
 * own flips reach the screen until the formats match again (5630b64), or while the test and the registered format
 * disagree. */
static int g_fg_reg_fmt = -1;               /* our buffers as registered: 1 = 10-bit, 0 = 8-bit, -1 = not known */
static uint64_t g_fg_reg_expands = ~0ull;   /* the reghook's expand_count g_fg_reg_fmt belongs to */
static uint64_t g_fg_reg_change_tsc = 0;    /* when expand_count last changed after the load (0 = not since) */
static volatile bool g_fg_fmt_block = false; /* the game's format differs from ours: do not present ours */
static uint64_t g_fg_fmt_blocks = 0;        /* times it blocked */
/* The pixel format the game registered its display buffers with: SceVideoOutBufferAttribute2.pixelFormat (+0x20), as
 * the reghook copied it at RegisterBuffers2 (reg_shared attr1: the latest registration ours were appended to, never
 * another set's). 0 = 0x80.. (8 bits per channel, e.g. 0x8000000022000000 in SDR: never unpack), 1 = 0x81.. (on a
 * base PS5 at 4.51 the buffers then hold 2:10:10:10, but a Pro 13.00 showed 0x8100070422000000 over 8-bit content - so
 * 1 only lets the detector decide),
 * 2 = another format (e.g. 0xc0.. 16-bit float: the passes cannot read it), -1 = none recorded, -2 = a registration was
 * being recorded while this read (ask again next poll). *format = the value. The reghook bumps seen_calls on entry
 * and expand_count right after it copies attr1, so both are read before and after the attribute. */
static int mvfg_registered_fmt(uint64_t *format)
{
    const volatile struct reg_shared *reg = (const volatile struct reg_shared *)REG_STRUCT_ADDR;
    *format = 0;
    if (reg->magic != REG_MAGIC_MIRROR || !reg->expand_count)
        return -1;
    const uint64_t seen0 = reg->seen_calls, ex0 = reg->expand_count;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const uint64_t fmt = reg->attr1[4];
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (reg->seen_calls != seen0 || reg->expand_count != ex0)
        return -2;
    *format = fmt;
    switch (fmt >> 56)
    {
    case 0x80u:
        return 0;
    case 0x81u:
        return 1;
    default:
        return fmt ? 2 : -1;
    }
}
/* 1 = 10-bit, 0 = 8-bit, -1 = cannot tell. The top byte of a pixel: 8-bit buffers carry alpha there (0xff, or 0x00,
 * or anything if the game left a value in alpha); a 10-bit pixel has its 2-bit alpha in the top two bits (opaque:
 * the byte is >= 0xc0) over six bits of a colour channel, so it varies with the picture. Opaque 10-bit: nearly every
 * sampled byte >= 0xc0 and not nearly all 0xff. Read-only, 4096 pixels spread over the buffer. */
static int mvfg_detect_hdr(void)
{
    const volatile uint8_t *b = (const volatile uint8_t *)(uintptr_t)game_buf(0);
    if (!b)
        return -1;
    const uint32_t npx = 3840u * 2176u, n = 4096u;
    uint32_t ge_c0 = 0, ff = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t px = (uint32_t)(((uint64_t)i * 2654435761ull + 12345ull) % npx);
        const uint8_t top = b[(size_t)px * 4u + 3u];
        ge_c0 += top >= 0xc0u;
        ff += top == 0xffu;
    }
    /* not every pixel: the buffer is 2176 rows for a 2160-row picture, and the 16 spare rows stay zero (the first
     * version asked for all of them and never saw a 10-bit buffer) */
    if (ge_c0 >= n * 19u / 20u && ff < n * 9u / 10u)
        return 1;
    if (ff >= n * 19u / 20u || ge_c0 < n / 2u)
        return 0;
    return -1;
}
/* MOTION+ (OPT-IN: the menu's Generator MOTION+ = /data/ps5-fg-rules, live): FSR 3 frame interpolation's rules - its
 * depth + colour priority for the scatter, its depth clip, its secondary (trail) vectors, the zero-motion rule after its
 * optical-flow fallback - the nearer real frame where neither frame sees a point, and the HUD from the frame's alpha
 * (SDR). Off = main's rules: the depth key, main's depth test, no trails, the 50/50 blend where neither frame sees a
 * point, the strict zero-motion rule, the HUD boxes only. */
static volatile bool g_fg_rules = false;
/* the per-pass GPU timings (OPT-IN: /data/ps5-fg-gputime, live; below fg_dispatch) */
static volatile bool g_ts_want = false;
static bool g_ts_dead = false, g_ts_in_block = false, g_ts_snap_has[2] = {};
/* /data/ps5-fg-nozerofb = no zero-motion fallback (the strict rule), /data/ps5-fg-notrail = no trail vectors */
static volatile bool g_fg_nozero = false, g_fg_notrail = false, g_fg_debugview = false;
/* menus (HANDOFF item 53): the game does not call its upscaler there, so the motion stays the last world frame's.
 * FG_STALE_RUN blocks in a row without a new apply call -> the snapshot is tagged STALE and the generated frames are the
 * nearer real frame. Two, not one: a single block without a call may be timing (the call landing a block late).
 * /data/ps5-fg-nostale turns it off. */
#define FG_STALE_RUN 2u
static volatile bool g_fg_stale_on = true;
static uint64_t g_fg_calls_seen = 0, g_fg_stale_blocks = 0, g_fg_call_hist[4] = {};
static uint32_t g_fg_zero_run = 0;
/* camera cuts (HANDOFF item 55): a real frame for which the game reset its upscaler's history (mvview's g_mv_cuts) is
 * tagged CUT; the frames generated between it and the frame before are the nearer real frame (the motion across a cut
 * is meaningless). /data/ps5-fg-nocut turns it off. */
static volatile bool g_fg_cut_on = true;
static uint64_t g_fg_cuts_seen = 0, g_fg_cut_blocks = 0;

static bool g_fg_ready = false;
static volatile bool g_fg_on = false;
static uint64_t g_fg_last_seq = ~0ull; /* the last block that recorded a snapshot (seq) */
static uint64_t g_fg_blocks = 0, g_fg_gen_blocks = 0, g_fg_switches = 0;
static VkPipeline g_fg_pipe[FG_PASSES] = {};
static VkPipelineLayout g_fg_playout[FG_PASSES] = {};
static VkDescriptorSetLayout g_fg_dsl[FG_PASSES] = {};
static VkDescriptorPool g_fg_pool = VK_NULL_HANDLE;
static VkDescriptorSet g_fg_set_snap, g_fg_set_prep, g_fg_set_scatter[3], g_fg_set_scatter2[3]; /* scatter: [frame count % 3] */
static VkDescriptorSet g_fg_set_down[2][FG_LEVELS], g_fg_set_up[2][FG_LEVELS];
static VkDescriptorSet g_fg_set_resolve[3][2][2]; /* [frame count % 3][generation][output set] */
static VkImageView g_fg_dil = VK_NULL_HANDLE;
static VkImageView g_fg_lvl[2][FG_LEVELS + 1] = {};
static uint32_t g_fg_lvl_w[FG_LEVELS + 1], g_fg_lvl_h[FG_LEVELS + 1];
static VkBuffer g_fg_snap = VK_NULL_HANDLE, g_fg_keys = VK_NULL_HANDLE, g_fg_tags = VK_NULL_HANDLE;
static VkSampler g_fg_sampler = VK_NULL_HANDLE;

static VkImageView fg_image(VkDevice device, VmaAllocator allocator, uint32_t w, uint32_t h)
{
    VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci = {};
    aci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = VK_NULL_HANDLE;
    if (vmaCreateImage(allocator, &ici, &aci, &image, &alloc, nullptr) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = ici.format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    return vkCreateImageView(device, &vci, nullptr, &view) == VK_SUCCESS ? view : VK_NULL_HANDLE;
}

static VkBuffer fg_buffer(VmaAllocator allocator, VkDeviceSize bytes, bool mapped, void **out_mapped)
{
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VmaAllocationCreateInfo aci = {};
    aci.usage = mapped ? VMA_MEMORY_USAGE_CPU_TO_GPU : VMA_MEMORY_USAGE_GPU_ONLY;
    if (mapped)
        aci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation alloc = VK_NULL_HANDLE;
    VmaAllocationInfo info = {};
    if (vmaCreateBuffer(allocator, &bci, &aci, &buffer, &alloc, &info) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    if (out_mapped)
        *out_mapped = info.pMappedData;
    return buffer;
}

/* a pass: its set layout (the given descriptor types at bindings 0..n-1), the shared push-constant range, the pipeline */
static bool fg_pass(VkDevice device, int pass, const VkDescriptorType *types, uint32_t n)
{
    VkDescriptorSetLayoutBinding b[8] = {};
    for (uint32_t i = 0; i < n; i++)
    {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = n;
    lci.pBindings = b;
    if (vkCreateDescriptorSetLayout(device, &lci, nullptr, &g_fg_dsl[pass]) != VK_SUCCESS)
        return false;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(fg_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &g_fg_dsl[pass];
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(device, &pci, nullptr, &g_fg_playout[pass]) != VK_SUCCESS)
        return false;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_mvfg_spv_words[pass] * 4;
    smi.pCode = g_mvfg_spv[pass];
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &smi, nullptr, &module) != VK_SUCCESS)
        return false;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = module;
    ci.stage.pName = "main";
    ci.layout = g_fg_playout[pass];
    return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &g_fg_pipe[pass]) == VK_SUCCESS;
}

/* descriptor writing: up to 8 bindings of one set */
struct fg_writer
{
    VkWriteDescriptorSet w[8];
    VkDescriptorImageInfo ii[8];
    VkDescriptorBufferInfo bi[8];
    uint32_t n;
    VkDescriptorSet set;
    void begin(VkDescriptorSet s)
    {
        memset(this, 0, sizeof(*this));
        set = s;
    }
    void image(VkDescriptorType type, VkImageView view, VkSampler sampler = VK_NULL_HANDLE)
    {
        ii[n] = {sampler, view, VK_IMAGE_LAYOUT_GENERAL};
        w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[n].dstSet = set;
        w[n].dstBinding = n;
        w[n].descriptorCount = 1;
        w[n].descriptorType = type;
        w[n].pImageInfo = &ii[n];
        n++;
    }
    void buffer(VkBuffer b, VkDeviceSize bytes)
    {
        bi[n] = {b, 0, bytes};
        w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[n].dstSet = set;
        w[n].dstBinding = n;
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[n].pBufferInfo = &bi[n];
        n++;
    }
    void commit(VkDevice device) { vkUpdateDescriptorSets(device, n, w, 0, nullptr); }
};

static void mvfg_init(VkDevice device, VmaAllocator allocator)
{
    const char *const L = "/data/ps5-worker.txt";
    if (!g_mv_ready || !g_backend)
    {
        flog(L, "mvfg: needs mvview's hook (ready %d) and the backend\n", (int)g_mv_ready);
        return;
    }
    const VkDescriptorType SI = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                           ST = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, CS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const VkDescriptorType t0[] = {SI, SI, SB, SB}, t1[] = {SB, ST, SB, ST, ST, SB}, t2[] = {ST, SB, CS, CS}, t3[] = {ST, SB, ST, ST, CS, CS},
                           t4[] = {ST, ST}, t6[] = {CS, CS, ST, SB, SB, SB, ST, ST};
    const uint64_t c0 = tsc();
    const bool ok = fg_pass(device, 0, t0, 4) && fg_pass(device, 1, t1, 6) && fg_pass(device, 2, t2, 4) &&
                    fg_pass(device, 3, t3, 6) && fg_pass(device, 4, t4, 2) && fg_pass(device, 5, t4, 2) &&
                    fg_pass(device, 6, t6, 8) && fg_pass(device, 7, t6, 8) && fg_pass(device, 8, t0, 4);
    flog(L, "mvfg: 9 pipelines -> %s (%llu ms)\n", ok ? "ok" : "FAILED", (unsigned long long)(TSC_NS(c0, tsc()) / 1000000ull));
    if (!ok)
        return;

    /* resources (~230 MB from the pool) */
    const size_t rn = (size_t)FG_RW * FG_RH;
    void *tags_mapped = nullptr;
    g_fg_snap = fg_buffer(allocator, rn * 8u * 3u, false, nullptr);
    g_fg_keys = fg_buffer(allocator, rn * 4u * 2u, false, nullptr);
    g_fg_tags = fg_buffer(allocator, 128, true, &tags_mapped);
    g_fg_dil = fg_image(device, allocator, FG_RW, FG_RH);
    bool res = g_fg_snap && g_fg_keys && g_fg_tags && tags_mapped && g_fg_dil;
    for (int l = 0; l <= FG_LEVELS; l++)
    {
        g_fg_lvl_w[l] = l == 0 ? FG_RW : (g_fg_lvl_w[l - 1] + 1) / 2;
        g_fg_lvl_h[l] = l == 0 ? FG_RH : (g_fg_lvl_h[l - 1] + 1) / 2;
        for (int h = 0; h < 2; h++)
        {
            g_fg_lvl[h][l] = fg_image(device, allocator, g_fg_lvl_w[l], g_fg_lvl_h[l]);
            res = res && g_fg_lvl[h][l];
        }
    }
    if (tags_mapped)
    {
        memset(tags_mapped, 0xff, 128); /* no frame has a snapshot yet */
        ps5vk_flush_cpu_cache(tags_mapped, 128);
        g_fg_tags_cpu = (volatile uint32_t *)tags_mapped;
    }
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    res = res && vkCreateSampler(device, &sci, nullptr, &g_fg_sampler) == VK_SUCCESS;
    flog(L, "mvfg: buffers + images (~%zu MB) + sampler -> %s\n",
         (rn * 8u * 3u + rn * 8u + rn * 8u * 3u + rn * 8u) >> 20, res ? "ok" : "FAILED");
    if (!res)
        return;

    /* descriptor sets */
    {
        VkDescriptorPoolSize ps[4] = {{SI, 4}, {SB, 96}, {ST, 192}, {CS, 64}};
        VkDescriptorPoolCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        ci.maxSets = 64;
        ci.poolSizeCount = 4;
        ci.pPoolSizes = ps;
        if (vkCreateDescriptorPool(device, &ci, nullptr, &g_fg_pool) != VK_SUCCESS)
        {
            flog(L, "mvfg: descriptor pool FAILED\n");
            return;
        }
    }
    auto alloc_set = [&](int pass) {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = g_fg_pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g_fg_dsl[pass];
        VkDescriptorSet s = VK_NULL_HANDLE;
        return vkAllocateDescriptorSets(device, &ai, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
    };
    const VkDeviceSize snap_bytes = rn * 8u * 3u, keys_bytes = rn * 4u * 2u;
    fg_writer w;
    bool sets = true;
    g_fg_set_snap = alloc_set(0);
    w.begin(g_fg_set_snap);
    w.image(SI, g_mv_views[0]); /* the game's motion (raw words installed per block) */
    w.image(SI, g_mv_views[1]); /* the game's depth */
    w.buffer(g_fg_snap, snap_bytes);
    w.buffer(g_fg_tags, 128);
    w.commit(device);
    g_fg_set_prep = alloc_set(1);
    w.begin(g_fg_set_prep);
    w.buffer(g_fg_snap, snap_bytes);
    w.image(ST, g_fg_dil);
    w.buffer(g_fg_keys, keys_bytes);
    w.image(ST, g_fg_lvl[0][0]);
    w.image(ST, g_fg_lvl[1][0]);
    w.buffer(g_fg_tags, 128);
    w.commit(device);
    sets = g_fg_set_snap && g_fg_set_prep;
    for (int r = 0; r < 3; r++)
    {
        /* both real frames too (FSR 3's colour-consistency priority: does the texel's colour in B match A's at the
         * other end of its vector) */
        const VkImageView a = g_backend->FrameView((uint64_t)((r + 2) % 3)); /* frame count - 1 */
        const VkImageView b = g_backend->FrameView((uint64_t)r);             /* frame count */
        if (!a || !b)
        {
            sets = false;
            continue;
        }
        g_fg_set_scatter[r] = alloc_set(2);
        w.begin(g_fg_set_scatter[r]);
        w.image(ST, g_fg_dil);
        w.buffer(g_fg_keys, keys_bytes);
        w.image(CS, a, g_fg_sampler);
        w.image(CS, b, g_fg_sampler);
        w.commit(device);
        g_fg_set_scatter2[r] = alloc_set(3);
        w.begin(g_fg_set_scatter2[r]);
        w.image(ST, g_fg_dil);
        w.buffer(g_fg_keys, keys_bytes);
        w.image(ST, g_fg_lvl[0][0]);
        w.image(ST, g_fg_lvl[1][0]);
        w.image(CS, a, g_fg_sampler);
        w.image(CS, b, g_fg_sampler);
        w.commit(device);
        sets = sets && g_fg_set_scatter[r] && g_fg_set_scatter2[r];
    }
    for (int h = 0; h < 2; h++)
        for (int l = 0; l < FG_LEVELS; l++)
        {
            g_fg_set_down[h][l] = alloc_set(4);
            w.begin(g_fg_set_down[h][l]);
            w.image(ST, g_fg_lvl[h][l]);
            w.image(ST, g_fg_lvl[h][l + 1]);
            w.commit(device);
            g_fg_set_up[h][l] = alloc_set(5);
            w.begin(g_fg_set_up[h][l]);
            w.image(ST, g_fg_lvl[h][l]);
            w.image(ST, g_fg_lvl[h][l + 1]);
            w.commit(device);
            sets = sets && g_fg_set_down[h][l] && g_fg_set_up[h][l];
        }
    for (int r = 0; r < 3; r++)
        for (int g = 0; g < 2; g++)
            for (int target = 0; target < 2; target++)
            {
                const VkImageView a = g_backend->FrameView((uint64_t)((r + 2) % 3)); /* frame count - 1 */
                const VkImageView b = g_backend->FrameView((uint64_t)r);             /* frame count */
                const VkImageView out = g_backend->OutputView((uint32_t)g, (uint32_t)target);
                if (!a || !b || !out)
                {
                    sets = false;
                    continue;
                }
                g_fg_set_resolve[r][g][target] = alloc_set(6);
                w.begin(g_fg_set_resolve[r][g][target]);
                w.image(CS, a, g_fg_sampler);
                w.image(CS, b, g_fg_sampler);
                w.image(ST, g_fg_lvl[g][0]);
                w.buffer(g_fg_keys, keys_bytes);
                w.buffer(g_fg_snap, snap_bytes);
                w.buffer(g_fg_tags, 128);
                w.image(ST, out);
                w.image(ST, g_fg_dil);
                w.commit(device);
                sets = sets && g_fg_set_resolve[r][g][target];
            }
    g_fg_ready = sets;
    flog(L, "mvfg: descriptor sets -> %s; %s (mkdir /data/ps5-fg-mvfg to switch from LSFG)\n", sets ? "ok" : "FAILED",
         sets ? "READY" : "not available");
}

/* with the live switches (the worker thread) */
/* the reghook's view of the registrations, for the worker log at every format event (what the game did, if anything) */
static void mvfg_log_reg(const char *why)
{
    const volatile struct reg_shared *r = (const volatile struct reg_shared *)REG_STRUCT_ADDR;
    if (r->magic != REG_MAGIC)
    {
        flog("/data/ps5-worker.txt", "reg: %s (no reghook struct)\n", why);
        return;
    }
    flog("/data/ps5-worker.txt",
         "reg: %s | game calls %llu, combined %llu (last rc %lld), expanded %llu, total %llu | last handle %#llx set %llu "
         "start %llu count %llu attr %#llx | game buffers (latest registration) %#llx %#llx | attr1 %016llx %016llx "
         "%016llx %016llx %016llx %016llx %016llx %016llx\n",
         why, (unsigned long long)r->seen_calls, (unsigned long long)r->expand_count, (long long)r->expand_rc,
         (unsigned long long)r->expanded, (unsigned long long)r->final_count, (unsigned long long)r->last[0],
         (unsigned long long)r->last[1], (unsigned long long)r->last[2], (unsigned long long)r->last[3],
         (unsigned long long)r->last[4], (unsigned long long)r->game_bufs[0], (unsigned long long)r->game_bufs[1],
         (unsigned long long)r->attr1[0],
         (unsigned long long)r->attr1[1], (unsigned long long)r->attr1[2], (unsigned long long)r->attr1[3],
         (unsigned long long)r->attr1[4], (unsigned long long)r->attr1[5], (unsigned long long)r->attr1[6],
         (unsigned long long)r->attr1[7]);
}

/* after the detector, every poll: the format our buffers were registered with vs the game's now (g_fg_fmt_block) */
static void mvfg_check_reg_format(void)
{
    const volatile struct reg_shared *r = (const volatile struct reg_shared *)REG_STRUCT_ADDR;
    const uint64_t ex = r->magic == REG_MAGIC ? r->expand_count : 0;
    const uint64_t now = tsc();
    if (ex != g_fg_reg_expands)
    {
        if (g_fg_reg_expands != ~0ull)
        {
            g_fg_reg_change_tsc = now | 1u; /* never 0 */
            mvfg_log_reg("our buffers were registered again");
        }
        g_fg_reg_expands = ex;
        g_fg_reg_fmt = -1;
    }
    /* learned only from a settled answer: the detector has voted and has no change pending, and a new registration is
     * at least 2 s old (the game may still present the old format right after it) */
    if (g_fg_reg_fmt < 0 && g_fg_hdr_known && g_fg_hdr_votes == 0 &&
        (g_fg_reg_change_tsc == 0 || TSC_NS(g_fg_reg_change_tsc, now) > 2000000000ull))
    {
        g_fg_reg_fmt = g_fg_hdr ? 1 : 0;
        flog("/data/ps5-worker.txt", "live: our display buffers are registered as %s\n",
             g_fg_reg_fmt ? "10-bit (HDR)" : "8-bit (SDR)");
    }
    /* also when the detector and the registered format disagree (8-bit registered, 10-bit content): the game switched
     * HDR without registering, or the detector misreads the picture - either way the game's own frames are shown */
    const bool block = (g_fg_reg_fmt >= 0 && (g_fg_hdr ? 1 : 0) != g_fg_reg_fmt) || g_fg_veto_clash;
    if (block == g_fg_fmt_block)
        return;
    g_fg_fmt_block = block;
    g_fg_fmt_blocks += block ? 1u : 0u;
    flog("/data/ps5-worker.txt", "live: %s\n",
         block ? (g_fg_veto_clash ? "the game's buffers look 10-bit but are registered 8-bit (HDR switched in-game?): "
                                    "frame generation PAUSED, the game's own frames are shown"
                                  : "the game's display buffers changed format (HDR switched in-game?) but ours are still "
                                    "registered with the old one: frame generation PAUSED, the game's own frames are shown")
               : "the game's display buffers match ours again: frame generation can re-arm");
    mvfg_log_reg(block ? "format changed" : "format matches");
}

static void mvfg_poll(void)
{
    struct stat st;
    /* the menu's "HUD edges" (SHARP / BLEND = /data/ps5-fg-nohudmask): the HUD from the alpha rule and the HUD boxes
     * together, as main's item turned its HUD rectangles on and off. */
    const bool mask = !fg_flag("/data/ps5-fg-nohudmask");
    if (mask != g_fg_hud_mask)
    {
        g_fg_hud_mask = mask;
        flog("/data/ps5-worker.txt", "live: mvfg HUD from the alpha channel %s\n",
             mask ? "shown from the nearer real frame" : "interpolated like the rest");
    }
    {
        /* packed 2:10:10:10 on every console (what every released 120 build did, verified in HDR on a PS5 Pro 13.00 and
         * a base PS5 4.51); /data/ps5-fg-hdr8bit = 8-bit for the driver to convert, for diagnosis only */
        const bool packed = !fg_flag("/data/ps5-fg-hdr8bit");
        if (packed != g_fg_hdr_packed)
        {
            g_fg_hdr_packed = packed;
            flog("/data/ps5-worker.txt", "live: mvfg HDR output %s (%s)\n",
                 packed ? "packed 2:10:10:10" : "8-bit, the driver converts on present",
                 packed ? "default" : "/data/ps5-fg-hdr8bit");
        }
    }
    const bool rects = mask; /* main's default: the boxes on (HUD edges SHARP) */
    if (rects != g_fg_hud_rects)
    {
        g_fg_hud_rects = rects;
        flog("/data/ps5-worker.txt", "live: mvfg fixed minimap / compass rectangles %s\n", rects ? "on" : "off");
    }
    {
        const bool dv = fg_flag("/data/ps5-fg-debugview");
        if (dv != g_fg_debugview)
        {
            g_fg_debugview = dv;
            flog("/data/ps5-worker.txt", "live: mvfg debug view %s\n", dv ? "ON" : "off");
        }
        const bool nz = fg_flag("/data/ps5-fg-nozerofb"), nt = fg_flag("/data/ps5-fg-notrail");
        if (nz != g_fg_nozero || nt != g_fg_notrail)
        {
            g_fg_nozero = nz;
            g_fg_notrail = nt;
            flog("/data/ps5-worker.txt", "live: mvfg zero-motion fallback %s, trail vectors %s\n", nz ? "OFF" : "on", nt ? "OFF" : "on");
        }
    }
    {
        const bool off = fg_flag("/data/ps5-fg-nosnapapply");
        if (off != g_snap_user_off)
        {
            g_snap_user_off = off;
            flog("/data/ps5-worker.txt", "live: mvfg snapshot %s\n", off ? "at the flip (old)" : "at the game's upscaler");
        }
    }
    {
        const bool t = fg_flag("/data/ps5-fg-gputime");
        if (t != g_ts_want)
        {
            g_ts_want = t;
            g_snap_key[0] ^= 1u; /* the snapshot blocks are rebuilt with / without their timestamps */
            flog("/data/ps5-worker.txt", "live: mvfg GPU timings %s\n",
                 t ? (g_ts_dead ? "wanted, but the driver refused them earlier" : "on (in ps5-lsfg-run.txt)") : "off");
        }
    }
    {
        const bool r = fg_flag("/data/ps5-fg-rules");
        static bool rules_logged = false;
        if (r != g_fg_rules || !rules_logged)
        {
            rules_logged = true;
            g_fg_rules = r;
            flog("/data/ps5-worker.txt", "live: mvfg rules %s\n",
                 r ? "MOTION+: FSR 3 frame interpolation's rules (menu Generator MOTION+)"
                   : "main's (menu Generator MOTION; MOTION+ adds FSR 3 frame interpolation's rules)");
        }
    }
    const bool stale_on = !fg_flag("/data/ps5-fg-nostale"); /* the menu's "Menus & pauses" */
    if (stale_on != g_fg_stale_on)
    {
        g_fg_stale_on = stale_on;
        flog("/data/ps5-worker.txt", "live: mvfg without new motion (menus) %s\n",
             stale_on ? "shows the nearer real frame" : "warps with the old motion");
    }
    const bool cut_on = !fg_flag("/data/ps5-fg-nocut"); /* the menu's "Camera cuts" */
    if (cut_on != g_fg_cut_on)
    {
        g_fg_cut_on = cut_on;
        flog("/data/ps5-worker.txt", "live: mvfg camera cuts %s\n",
             cut_on ? "show the nearer real frame" : "are interpolated like the rest");
    }
    {
        bool hdr = g_fg_hdr;
        const char *how = "found from the game's buffer";
        uint64_t fmt = 0;
        const int reg = mvfg_registered_fmt(&fmt);
        static uint64_t logged_fmt = ~0ull;
        if (reg != -2 && fmt != logged_fmt)
        {
            logged_fmt = fmt;
            flog("/data/ps5-worker.txt", "live: the game registered its display buffers as pixel format %#llx: %s\n",
                 (unsigned long long)fmt,
                 reg == 0   ? "8 bits per channel, never unpacked"
                 : reg == 1 ? "10 bits per channel registered, the buffer test decides"
                 : reg == 2 ? "a format the passes cannot read: real frames only (please report the value)"
                            : "none recorded: the buffer test decides");
        }
        /* /data/ps5-fg-hdr or ps5-fg-sdr: forced either way, the veto included */
        const int forced = fg_flag("/data/ps5-fg-hdr") ? 1 : (fg_flag("/data/ps5-fg-sdr") ? 0 : -1);
        bool fmt_unknown = false;
        if (forced == 1 || forced == 0)
        {
            hdr = forced == 1, how = "forced by /data/ps5-fg-hdr | -sdr", g_fg_hdr_known = true;
            g_fg_veto_votes = 0, g_fg_veto_clash = false;
        }
        else if (reg == -2)
        {
            /* a registration is being recorded: decide next poll */
        }
        else if (reg == 0)
        {
            /* 8-bit registered: never unpack (the buffer test alone once took SDR frames for 10-bit on a base PS5 at
             * 4.51 - a flashing yellow wash). If the test keeps saying 10-bit the two disagree: paused, not guessed. */
            hdr = false, how = "registered 8-bit", g_fg_hdr_known = true, g_fg_hdr_votes = 0;
            const int d = mvfg_detect_hdr();
            if (d == 0)
                g_fg_veto_votes = 0;
            else if (d == 1 && g_fg_veto_votes < 3)
                g_fg_veto_votes++;
            const bool clash = g_fg_veto_votes >= 3;
            if (clash != g_fg_veto_clash)
            {
                g_fg_veto_clash = clash;
                flog("/data/ps5-worker.txt", "live: buffer test vs registered format: %s\n",
                     clash ? "10-bit content on an 8-bit registration - they disagree" : "they agree again");
            }
        }
        else if (reg == 2)
        {
            fmt_unknown = true; /* the real frames, never a guess */
            g_fg_veto_votes = 0, g_fg_veto_clash = false;
        }
        else
        {
            g_fg_veto_votes = 0, g_fg_veto_clash = false;
            /* three polls in a row must agree before it changes (a black or a white screen says nothing). Until the
             * detector says something definite, generation stays in copy mode - a guess here writes garbage into our
             * display buffers and the game keeps presenting them. */
            const int d = mvfg_detect_hdr();
            if (d >= 0)
                g_fg_hdr_known = true;
            if (d < 0 || (d == 1) == g_fg_hdr)
                g_fg_hdr_votes = 0;
            else if (++g_fg_hdr_votes >= 3)
                hdr = d == 1, g_fg_hdr_votes = 0;
        }
        if (hdr != g_fg_hdr)
        {
            g_fg_hdr = hdr;
            flog("/data/ps5-worker.txt", "live: mvfg display buffers are %s (%s)\n",
                 hdr ? "10-bit (HDR output): unpacked in the shaders" : "8-bit (SDR output)", how);
        }
        if (fmt_unknown)
            g_fg_hdr_known = false; /* a format the passes cannot read: the real frames */
    }
    mvfg_check_reg_format();
    {
        /* the menu's "HUD boxes": ALWAYS (/data/ps5-fg-hudalways), DETECT (/data/ps5-fg-huddetect), or AUTO (neither):
         * DETECT on a base PS5 (ALWAYS showed a box in the corner where the minimap would be), ALWAYS on a Pro (#27's
         * check missed the minimap there) - console_pro as m2inj found it, failing closed to a Pro */
        const volatile struct reg_shared *rs = (const volatile struct reg_shared *)REG_STRUCT_ADDR;
        const bool pro = rs->magic != REG_MAGIC_MIRROR || rs->console_pro != 0;
        const int mode = fg_flag("/data/ps5-fg-huddetect") ? 2 : fg_flag("/data/ps5-fg-hudalways") ? 1 : 0;
        const bool always = mode == 1 || (mode == 0 && pro);
        static int hud_logged_mode = -1; /* the first poll logs the mode too, the default included */
        if (always != g_fg_hud_always || mode != hud_logged_mode)
        {
            hud_logged_mode = mode;
            g_fg_hud_always = always;
            flog("/data/ps5-worker.txt", "live: mvfg HUD boxes %s (menu HUD boxes %s)\n",
                 always ? "always on, the minimap's full rectangle" : "only while the minimap / compass is seen on screen",
                 mode == 1 ? "ALWAYS" : mode == 2 ? "DETECT" : pro ? "AUTO: a PS5 Pro" : "AUTO: a base PS5");
        }
        const bool lsfg_hdr = fg_flag("/data/ps5-fg-lsfg-hdr"); /* opt-in: the menu's "LSFG in HDR" */
        if (lsfg_hdr != g_fg_lsfg_hdr)
        {
            g_fg_lsfg_hdr = lsfg_hdr;
            flog("/data/ps5-worker.txt", "live: LSFG with 10-bit buffers %s\n",
                 lsfg_hdr ? "on (lsfg_hdr: its views read/written as 2_10_10_10, lsfg_hdr.inc)" : "off (HDR selects mvfg by itself)");
        }
    }
#if G6_NO_LSFG
    const bool want = g_fg_ready; /* this build has no Lossless Scaling: the motion-vector generator always */
#else
    const bool want = g_fg_ready && (fg_flag("/data/ps5-fg-mvfg") || /* the menu's "Generator" */
                                     (g_fg_hdr && (!g_fg_lsfg_hdr || lsfg_hdr_unavailable())));
#endif
    if (want == g_fg_on)
        return;
    g_fg_on = want;
    g_fg_switches++;
    g_fg_last_seq = ~0ull;
    if (!want && g_backend)
        g_backend->Reset(); /* LSFG's history is stale after frames it did not see */
    flog("/data/ps5-worker.txt", "live: %s\n",
         want ? "MOTION-VECTOR frame generation (mvfg)" : "LSFG frame generation (mvfg off; LSFG restarts its history)");
}


/* ---- per-pass GPU timings (OPT-IN: /data/ps5-fg-gputime, live) ----
 * GPU timestamps (vkCmdWriteTimestamp, bottom of pipe) between the pass groups of each block, in a query pool with one
 * range per block of a ring of FG_TS_SETS: a block's range is read (no wait) and reset when the ring comes back to it,
 * long after the GPU ran it. The snapshot-at-upscaler blocks (in the game's own command buffer) carry a pair each. The
 * averages go to ps5-lsfg-run.txt with the other counters. If the driver refuses a block with timestamps in it, the
 * timings switch off for the session (one block is lost).
 * ps5vk (133r57b) emits the timestamp as a plain RELEASE_MEM into the stream, but also adds an entry to the command
 * buffer's memory-reference list (+0x18d8, bytes), which it uses to mark the query available after a submission -
 * and build_inline refuses any buffer with such entries. These buffers are never submitted (their words are copied),
 * so the entry is dropped again and the values are read from the pool's memory directly (pool +0x58: 16 bytes a
 * query, the 64-bit GPU clock first; +0x40 type 2, +0x44 count - checked before use). */
#define FG_TS_SETS 4u
#define FG_TS_N 16u
#define FG_TS_SNAP0 (FG_TS_SETS * FG_TS_N) /* + snap set * 6 + slot * 2: the snapshot blocks' pairs */
#define FG_TS_TOTAL (FG_TS_SNAP0 + 12u)
enum
{
    TS_SNAP,
    TS_PREP,
    TS_SCATTER,
    TS_PYRAMID,
    TS_HUD,
    TS_RESOLVE,
    TS_CATS
};
extern "C" void ps5vk_ResetQueryPool(VkDevice device, VkQueryPool pool, uint32_t first, uint32_t count);
extern "C" void ps5vk_flush_cpu_cache(const void *address, size_t bytes);
#define PS5VK_CMD_REFS 0x18d8u /* the command buffer's memory-reference list length, bytes (ps5vk 133r57b) */
static volatile uint64_t *g_ts_mem = nullptr; /* the pool's memory: query q's clock at [q * 2] */
static VkPhysicalDevice g_fg_phys = VK_NULL_HANDLE; /* lsfg_test.cpp: for the timestamp period */
static VkQueryPool g_ts_pool = VK_NULL_HANDLE;
static double g_ts_ns_per_tick = 0.0;
static uint64_t g_ts_seq[FG_TS_SETS] = {};
static uint32_t g_ts_n[FG_TS_SETS] = {};
static uint8_t g_ts_cat[FG_TS_SETS][FG_TS_N] = {};
static uint32_t g_ts_set = 0;
/* sums since launch per mode (0 MOTION, 1 MOTION+), only blocks that generated frames from new motion (no menu /
 * pause / cut block: those skip most of the work and would pull the average down) */
static uint64_t g_ts_sum[2][TS_CATS] = {}, g_ts_total[2] = {}, g_ts_blocks[2] = {}, g_ts_notready = 0, g_ts_skipped = 0;
static uint8_t g_ts_mode[FG_TS_SETS] = {};
/* per mode (0 MOTION, 1 MOTION+), from the blocks' own counters (log only): per mille of sampled pixels visible in
 * neither real frame, and of motion samples that are invalid - histogram <10, 10-50, 50-100, 100-200, >=200 */
static uint64_t g_fg_nei_hist[2][5] = {}, g_fg_bad_hist[2][5] = {};
static uint32_t g_fg_nei_max[2] = {}, g_fg_bad_max[2] = {};
static int g_fg_prev_mode = -1;
static int pm_bucket(uint32_t pm) { return pm < 10 ? 0 : pm < 50 ? 1 : pm < 100 ? 2 : pm < 200 ? 3 : 4; }
static bool g_ts_clean[FG_TS_SETS] = {};

static bool ts_pool(void)
{
    if (g_ts_pool)
        return true;
    if (g_ts_dead || !g_vkdevice)
        return false;
    VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = FG_TS_TOTAL;
    if (vkCreateQueryPool(g_vkdevice, &qi, nullptr, &g_ts_pool) != VK_SUCCESS)
    {
        g_ts_pool = VK_NULL_HANDLE;
        g_ts_dead = true;
        flog("/data/ps5-worker.txt", "mvfg gpu timings: no timestamp query pool - timings off\n");
        return false;
    }
    const uint8_t *pp8 = (const uint8_t *)(uintptr_t)g_ts_pool;
    if (*(const uint32_t *)(pp8 + 0x40) != (uint32_t)VK_QUERY_TYPE_TIMESTAMP || *(const uint32_t *)(pp8 + 0x44) != FG_TS_TOTAL ||
        !*(const uint64_t *)(pp8 + 0x58))
    {
        g_ts_dead = true;
        flog("/data/ps5-worker.txt", "mvfg gpu timings: the query pool is not laid out as this driver build's - timings off\n");
        return false;
    }
    g_ts_mem = (volatile uint64_t *)(uintptr_t)*(const uint64_t *)(pp8 + 0x58);
    ps5vk_ResetQueryPool(g_vkdevice, g_ts_pool, 0, FG_TS_TOTAL);
    if (g_fg_phys)
    {
        VkPhysicalDeviceProperties pp;
        vkGetPhysicalDeviceProperties(g_fg_phys, &pp);
        g_ts_ns_per_tick = (double)pp.limits.timestampPeriod;
    }
    flog("/data/ps5-worker.txt", "mvfg gpu timings: query pool of %u, %.3f ns per tick\n", (unsigned)FG_TS_TOTAL,
         g_ts_ns_per_tick);
    return true;
}
/* one timestamp into cmd, without the memory-reference entry build_inline would refuse */
static void ts_write(VkCommandBuffer cmd, uint32_t q)
{
    volatile uint32_t *refs = (volatile uint32_t *)((uint8_t *)(uintptr_t)cmd + PS5VK_CMD_REFS);
    const uint32_t before = *refs;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_ts_pool, q);
    if (*refs == before + 0x20u)
        *refs = before;
}
/* query q's clock (0 = not written yet) */
static uint64_t ts_read(uint32_t q)
{
    ps5vk_flush_cpu_cache((const void *)(g_ts_mem + q * 2u), 8);
    return g_ts_mem[q * 2u];
}
/* the ring's range `set`, from the block that used it FG_TS_SETS blocks ago: into the sums, then reset */
static void ts_harvest(uint32_t set)
{
    const uint32_t n = g_ts_n[set];
    if (g_ts_seq[set] != 0 && n >= 2)
    {
        uint64_t v[FG_TS_N];
        bool all = true;
        for (uint32_t i = 0; i < n; i++)
            all = all && (v[i] = ts_read(set * FG_TS_N + i)) != 0;
        if (all)
        {
            bool sane = v[n - 1] > v[0] && v[n - 1] - v[0] < 1000000000ull;
            for (uint32_t i = 1; i < n && sane; i++)
                sane = v[i] >= v[i - 1];
            if (sane && g_ts_clean[set])
            {
                const int md = g_ts_mode[set];
                for (uint32_t i = 1; i < n; i++)
                    g_ts_sum[md][g_ts_cat[set][i]] += v[i] - v[i - 1];
                g_ts_total[md] += v[n - 1] - v[0];
                g_ts_blocks[md]++;
            }
            else if (sane)
                g_ts_skipped++;
            else
                g_ts_notready++;
        }
        else
            g_ts_notready++;
    }
    ps5vk_ResetQueryPool(g_vkdevice, g_ts_pool, set * FG_TS_N, FG_TS_N);
    g_ts_seq[set] = 0;
    g_ts_n[set] = 0;
}
static void ts_begin(VkCommandBuffer cmd, uint64_t seq)
{
    g_ts_in_block = false;
    if (!g_ts_want || g_ts_dead || !ts_pool())
        return;
    const uint32_t set = (uint32_t)(seq % FG_TS_SETS);
    ts_harvest(set);
    g_ts_set = set;
    g_ts_seq[set] = seq;
    g_ts_mode[set] = g_fg_rules ? 1 : 0;
    g_ts_clean[set] = false; /* set at the end when the block generated from new motion */
    g_ts_in_block = true;
    ts_write(cmd, set * FG_TS_N);
    g_ts_n[set] = 1;
}
/* the end of a pass group: the interval since the last mark is `cat`'s */
static void ts_mark(VkCommandBuffer cmd, int cat)
{
    const uint32_t set = g_ts_set, n = g_ts_n[set];
    if (!g_ts_in_block || n >= FG_TS_N)
        return;
    ts_write(cmd, set * FG_TS_N + n);
    g_ts_cat[set][n] = (uint8_t)cat;
    g_ts_n[set] = n + 1;
}
/* the averages since launch, per mode (inline_counters_append) */
static void mvfg_ts_log(void)
{
    if (!g_ts_want && g_ts_blocks[0] + g_ts_blocks[1] == 0 && g_fg_prev_mode < 0)
        return;
    /* the snapshot blocks: the latest run of each slot (their pairs are rewritten every frame, never reset) */
    uint64_t snap_sum = 0, snap_n = 0;
    const int ss = g_snap_set;
    if (g_ts_pool && ss >= 0 && g_ts_snap_has[ss])
        for (uint32_t slot = 0; slot < 3; slot++)
        {
            const uint32_t q = FG_TS_SNAP0 + (uint32_t)ss * 6u + slot * 2u;
            const uint64_t v[2] = {ts_read(q), ts_read(q + 1u)};
            if (v[0] != 0 && v[1] > v[0] && v[1] - v[0] < 100000000ull)
                snap_sum += v[1] - v[0], snap_n++;
        }
    const double k = g_ts_ns_per_tick > 0.0 ? g_ts_ns_per_tick / 1000.0 : 1.0; /* -> us (or ticks if unknown) */
    flog("/data/ps5-lsfg-run.txt", "mvfg gpu timings %s, per real frame in %s, since launch (generating blocks only; %llu menu / "
         "pause / cut blocks and %llu unread left out) | the snapshot at the game's upscaler %.0f (latest)\n",
         g_ts_dead ? "OFF (refused)" : (g_ts_want ? "on" : "off"), g_ts_ns_per_tick > 0.0 ? "us" : "ticks",
         (unsigned long long)g_ts_skipped, (unsigned long long)g_ts_notready, snap_n ? snap_sum * k / (double)snap_n : 0.0);
    for (int md = 0; md < 2; md++)
    {
        const uint64_t *nh = g_fg_nei_hist[md], *bh = g_fg_bad_hist[md];
        if (nh[0] + nh[1] + nh[2] + nh[3] + nh[4] != 0)
            flog("/data/ps5-lsfg-run.txt",
                 "mvfg %s blocks by per mille <10 / 10-50 / 50-100 / 100-200 / 200+: visible in neither frame %llu %llu %llu "
                 "%llu %llu (max %u) | invalid vectors %llu %llu %llu %llu %llu (max %u)\n",
                 md ? "MOTION+" : "MOTION", (unsigned long long)nh[0], (unsigned long long)nh[1], (unsigned long long)nh[2],
                 (unsigned long long)nh[3], (unsigned long long)nh[4], (unsigned)g_fg_nei_max[md], (unsigned long long)bh[0],
                 (unsigned long long)bh[1], (unsigned long long)bh[2], (unsigned long long)bh[3], (unsigned long long)bh[4],
                 (unsigned)g_fg_bad_max[md]);
        if (!g_ts_blocks[md])
            continue;
        const double b = (double)g_ts_blocks[md];
        flog("/data/ps5-lsfg-run.txt",
             "mvfg gpu %s: %llu blocks | snapshot %.0f prep %.0f scatter %.0f pyramid %.0f hud check %.0f resolve %.0f | "
             "total %.0f\n",
             md ? "MOTION+" : "MOTION", (unsigned long long)g_ts_blocks[md], g_ts_sum[md][TS_SNAP] * k / b,
             g_ts_sum[md][TS_PREP] * k / b, g_ts_sum[md][TS_SCATTER] * k / b, g_ts_sum[md][TS_PYRAMID] * k / b,
             g_ts_sum[md][TS_HUD] * k / b, g_ts_sum[md][TS_RESOLVE] * k / b, g_ts_total[md] * k / b);
    }
}

static void fg_dispatch(VkCommandBuffer cmd, int pass, VkDescriptorSet set, const fg_push &pc, uint32_t w, uint32_t h)
{
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_fg_pipe[pass]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_fg_playout[pass], 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, g_fg_playout[pass], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (w + 7u) / 8u, (h + 7u) / 8u, 1);
}

static void mvfg_snap_rebuild(const uint32_t words[3][8], uint32_t rw, uint32_t rh, float s, uint64_t seq)
{
    const int set = g_snap_set < 0 ? 0 : 1 - g_snap_set;
    /* its tables may still be in use by a copy inserted a frame or two ago (a second change right after the first):
     * wait until its last insert is 3 frames old - the hook skips the published set meanwhile, as its key differs */
    if (g_snap_set >= 0 && g_snap_set_frame[set] + 3u > seq)
    {
        g_snap_rebuild_waits++;
        return;
    }
    if (!g_snapcmd[set][0])
    {
        VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = g_pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 3;
        if (!g_pool || vkAllocateCommandBuffers(g_vkdevice, &ai, g_snapcmd[set]) != VK_SUCCESS)
        {
            g_snap_on = false;
            flog("/data/ps5-worker.txt", "mvfg: snapshot-at-upscaler command buffers FAILED - snapshot at the flip\n");
            return;
        }
    }
    for (uint32_t slot = 0; slot < 3; slot++)
    {
        VkCommandBuffer c = g_snapcmd[set][slot];
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        if (vkResetCommandBuffer(c, 0) != VK_SUCCESS || vkBeginCommandBuffer(c, &bi) != VK_SUCCESS)
        {
            g_snap_build_fails++;
            return;
        }
        fg_push pc = {};
        pc.half_ = slot;
        pc.rw = rw;
        pc.rh = rh;
        pc.s = s;
        const bool ts = g_ts_want && !g_ts_dead && ts_pool();
        if (ts)
            ts_write(c, FG_TS_SNAP0 + (uint32_t)set * 6u + slot * 2u);
        fg_dispatch(c, 8, g_fg_set_snap, pc, FG_RW, FG_RH);
        if (ts)
            ts_write(c, FG_TS_SNAP0 + (uint32_t)set * 6u + slot * 2u + 1u);
        g_ts_snap_has[set] = ts;
        if (vkEndCommandBuffer(c) != VK_SUCCESS)
        {
            g_snap_build_fails++;
            return;
        }
        const uint32_t n = ps5vk_ps5_build_inline(c, g_snapblk[set][slot].buf, SNAP_MAX_WORDS, nullptr, 0,
                                                   (uint32_t *)(g_fg_tags_cpu + 15), 1u);
        if (n == 0 && g_ts_snap_has[set])
        {
            /* the driver will not take timestamps in an inline block: timings off, rebuilt without them next block */
            g_snap_build_fails++;
            g_ts_dead = true;
            g_ts_snap_has[set] = false;
            flog("/data/ps5-worker.txt", "mvfg gpu timings: the driver refused a snapshot block with timestamps - timings off\n");
            return;
        }
        if (n == 0)
        {
            g_snap_build_fails++;
            g_snap_on = false;
            flog("/data/ps5-worker.txt", "mvfg: snapshot-at-upscaler block did not build - snapshot at the flip\n");
            return;
        }
        g_snapblk[set][slot].n = n;
    }
    memcpy(g_snap_key, words[0], 32);
    memcpy(g_snap_key + 8, words[1], 32);
    memcpy(g_snap_setkey[set], words[0], 32);
    memcpy(g_snap_setkey[set] + 8, words[1], 32);
    __atomic_store_n(&g_snap_set, set, __ATOMIC_RELEASE);
    g_snap_rebuilds++;
    flog("/data/ps5-worker.txt", "mvfg: snapshot-at-upscaler blocks %s (set %d, %u words, render %ux%u)\n",
         g_snap_rebuilds == 1 ? "built" : "rebuilt", set, g_snapblk[set][0].n, rw, rh);
}

/* the worker, in place of LSFG's Record: true when this block writes `gens` generated frames into output set target */
static bool mvfg_record(VkCommandBuffer cmd, uint64_t seq, uint32_t gens, uint32_t target)
{
    const uint64_t count = g_backend->Advance();
    uint32_t words[3][8];
    uint64_t in[22];
    if (!mv_snapshot(words, in))
    {
        g_fg_last_seq = ~0ull;
        return false;
    }
    ps5vk_ps5_set_raw_view(g_mv_views[0], words[0]);
    ps5vk_ps5_set_raw_view(g_mv_views[1], words[1]);
    if (gens < 1 || gens > 2)
        gens = 1;
    fg_push pc = {};
    pc.seq = (uint32_t)seq;
    pc.ntimes = gens;
    pc.t0 = gens == 2 ? 1.0f / 3.0f : 0.5f;
    pc.t1 = 2.0f / 3.0f;
    const bool R = g_fg_rules;
    pc.hud_mask = (g_fg_hud_mask && R ? 1u : 0u) | (g_fg_nozero || !R ? 4u : 0u) | (g_fg_notrail || !R ? 8u : 0u) |
                  (g_fg_debugview ? 16u : 0u) | (g_fg_hdr ? 512u : 0u) | (g_fg_hud_rects ? 1024u : 0u) |
                  (g_fg_hdr_packed ? 4096u : 0u) | (g_fg_hud_always ? 8192u : 0u) | (R ? 16384u : 0u);
    /* did the game run its upscaler (new motion) since the last block? */
    const uint64_t calls = g_mv_calls;
    const uint64_t new_calls = calls - g_fg_calls_seen;
    g_fg_calls_seen = calls;
    g_fg_call_hist[new_calls < 3 ? new_calls : 3]++;
    g_fg_zero_run = new_calls ? 0u : g_fg_zero_run + 1u;
    const bool stale = g_fg_stale_on && g_fg_zero_run >= FG_STALE_RUN;
    g_fg_stale_blocks += stale;
    const uint64_t cuts = g_mv_cuts;
    const bool cut = g_fg_cut_on && cuts != g_fg_cuts_seen && new_calls != 0;
    g_fg_cuts_seen = cuts;
    g_fg_cut_blocks += cut;
    pc.stale = (stale ? 1u : 0u) | (cut ? 2u : 0u);
    /* the render size from the motion texture's own image descriptor (GFX10: width-1 = dword1[31:30] | dword2[11:0] << 2,
     * height-1 = dword2[27:14]); res_pct 67 -> 2560x1440, 50 -> 1920x1080 */
    {
        const uint32_t w = ((words[0][1] >> 30) | ((words[0][2] & 0xfffu) << 2)) + 1u;
        const uint32_t h = ((words[0][2] >> 14) & 0x3fffu) + 1u;
        if (w >= 640u && w <= FG_RW && h >= 360u && h <= FG_RH)
        {
            if (g_fg_res_out)
                flog("/data/ps5-worker.txt", "mvfg: render size %ux%u is back in range - generating again\n", w, h);
            g_fg_res_out = false;
            if (w != g_fg_rw || h != g_fg_rh)
            {
                if (g_fg_rw)
                    g_fg_res_settle = seq + 3; /* the two older slots were snapshotted at the old size */
                g_fg_res_changes++;
                flog("/data/ps5-worker.txt", "mvfg: render size %ux%u (scale %.3f to 4K)\n", w, h, (double)FG_OW / (double)w);
            }
            g_fg_rw = w;
            g_fg_rh = h;
        }
        else
        {
            g_fg_res_bad++;
            if (!g_fg_res_out)
                flog("/data/ps5-worker.txt",
                     "mvfg: render size %ux%u is outside what the frame generation's buffers hold (640x360 .. %ux%u): "
                     "the real frames until it is back in range\n", w, h, (unsigned)FG_RW, (unsigned)FG_RH);
            g_fg_res_out = true;
            if (!g_fg_rw)
            {
                g_fg_rw = FG_RW;
                g_fg_rh = FG_RH;
            }
        }
        pc.rw = g_fg_rw;
        pc.rh = g_fg_rh;
        pc.s = (float)FG_OW / (float)g_fg_rw;
    }
    /* the snapshot at the upscaler: (re)build its blocks when the descriptors change */
    if (g_snap_on && !g_snap_user_off && g_fg_tags_cpu && !g_fg_res_out)
    {
        if (g_snap_set < 0 || memcmp(g_snap_key, words[0], 32) != 0 || memcmp(g_snap_key + 8, words[1], 32) != 0)
            mvfg_snap_rebuild(words, pc.rw, pc.rh, pc.s, seq);
        /* pass 0 leaves the snapshot to the hook. Not in a menu either (no new motion): the game's motion target holds
         * other data there (2026-11-30, base PS5 4.51: 13 of 13 menu blocks snapshotted at the flip had invalid vectors,
         * mostly finite but over 2048 px), so the ring keeps the last world frame's snapshot and Menus & pauses BLEND
         * cross-fades (stale bit 3, the resolve) instead of warping. The snapshot at the flip only comes back when new
         * motion arrives but the hook has not inserted for 8 frames (the hook no longer working). */
        if (g_snap_set >= 0 && g_snap_inserted > 0 && (new_calls == 0 || seq - g_snap_last_seq < 8))
        {
            pc.stale |= 4u;
            if (g_fg_zero_run >= FG_STALE_RUN && !g_fg_stale_on) /* a menu, not one late call */
                pc.stale |= 8u;
        }
    }
    /* the previous block's counters (it ran on the GPU by now, inline before this one is built): into its mode's histograms */
    if (g_fg_tags_cpu && g_fg_prev_mode >= 0)
    {
        const uint32_t par = (uint32_t)((seq - 1) & 1u);
        ps5vk_flush_cpu_cache((const void *)(g_fg_tags_cpu + 8), 16);
        ps5vk_flush_cpu_cache((const void *)(g_fg_tags_cpu + 16), 16);
        const uint32_t nb = g_fg_tags_cpu[8 + par], nn = g_fg_tags_cpu[10 + par];
        const uint32_t ib = g_fg_tags_cpu[16 + par], in_ = g_fg_tags_cpu[18 + par];
        const int md = g_fg_prev_mode;
        if (nn != 0 && nn != 0xffffffffu && nb <= nn)
        {
            const uint32_t pm = (uint32_t)((uint64_t)nb * 1000u / nn);
            g_fg_nei_hist[md][pm_bucket(pm)]++;
            if (pm > g_fg_nei_max[md])
                g_fg_nei_max[md] = pm;
        }
        if (in_ != 0 && in_ != 0xffffffffu && ib <= in_)
        {
            const uint32_t pm = (uint32_t)((uint64_t)ib * 1000u / in_);
            g_fg_bad_hist[md][pm_bucket(pm)]++;
            if (pm > g_fg_bad_max[md])
                g_fg_bad_max[md] = pm;
        }
    }
    g_fg_prev_mode = g_fg_rules ? 1 : 0;
    ts_begin(cmd, seq);
    fg_dispatch(cmd, 0, g_fg_set_snap, pc, FG_RW, FG_RH); /* frame seq+1's motion + depth into its slot */
    ts_mark(cmd, TS_SNAP);
    /* no readable registered format: the real frames only (generated ones would be read with the wrong pixel layout) */
    const bool can = g_fg_last_seq == seq - 1 && count >= 1 && g_fg_hdr_known && !g_fg_res_out && seq >= g_fg_res_settle;
    g_fg_last_seq = seq;
    g_fg_blocks++;
    if (!can)
        return false;
    fg_dispatch(cmd, 1, g_fg_set_prep, pc, FG_RW, FG_RH);
    ts_mark(cmd, TS_PREP);
    fg_dispatch(cmd, 2, g_fg_set_scatter[count % 3], pc, FG_RW, FG_RH);
    fg_dispatch(cmd, 3, g_fg_set_scatter2[count % 3], pc, FG_RW, FG_RH);
    ts_mark(cmd, TS_SCATTER);
    for (uint32_t h = 0; h < gens; h++)
    {
        for (int l = 0; l < FG_LEVELS; l++)
            fg_dispatch(cmd, 4, g_fg_set_down[h][l], pc, g_fg_lvl_w[l + 1], g_fg_lvl_h[l + 1]);
        for (int l = FG_LEVELS - 1; l >= 0; l--)
            fg_dispatch(cmd, 5, g_fg_set_up[h][l], pc, g_fg_lvl_w[l], g_fg_lvl_h[l]);
    }
    ts_mark(cmd, TS_PYRAMID);
    /* pass 7 (HUD boxes on, not always on): one invocation on the first resolve's set (its frames A and B) ->
     * tags.tag[3] for both resolves */
    if ((pc.hud_mask & (1024u | 8192u)) == 1024u)
    {
        fg_dispatch(cmd, 7, g_fg_set_resolve[count % 3][0][target & 1], pc, 1, 1);
        ts_mark(cmd, TS_HUD);
    }
    for (uint32_t g = 0; g < gens; g++)
    {
        pc.t = g == 0 ? pc.t0 : pc.t1;
        pc.half_ = g;
        fg_dispatch(cmd, 6, g_fg_set_resolve[count % 3][g][target & 1], pc, FG_OW, FG_OH);
    }
    ts_mark(cmd, TS_RESOLVE);
    if (g_ts_in_block)
        g_ts_clean[g_ts_set] = g_fg_zero_run == 0 && (pc.stale & 2u) == 0u; /* new motion this block, not a cut */
    g_fg_gen_blocks++;
    return true;
}
