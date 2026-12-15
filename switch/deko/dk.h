// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of
// the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
// Adapted from SwitchWaker (https://github.com/centollOS/SwitchWaker) at 92307ff: switch/deko/dk.h,
// itself adapted from SwitchWakerHD's runtime/src/gfx/deko/dk.h. Reworked for spm-nx: no frame
// slots (WebGPU has no frames), one submission serial per queue submit instead.
#pragma once
// The deko3d side of the Switch renderer (switch/README.md, "Graphics"). Aurora draws through
// WebGPU on Dawn's Null device, which keeps the object model and draws nothing; wgpu_objects.cpp and
// wgpu_encode.cpp take Dawn's place for the calls that create GPU resources and record commands
// (the linker's --wrap), and replay them here:
//   - one device, one graphics queue and one command buffer, recorded only under queue_mutex();
//   - submission serials: every queue submit ends with a fence; memory a submit used (command memory,
//     upload space, freed images and buffers) is reused once the GPU has passed its serial;
//   - the image heap, buffers as memory blocks of their own, the shader code block and the
//     descriptor sets;
//   - the shader registry: WGSL -> GLSL (Tint, shader_translate.cpp) -> DKSH (uam, on one worker
//     thread), cached on the SD card across runs.
// Device conventions: DkDeviceFlags_OriginUpperLeft | DkDeviceFlags_DepthZeroToOne, which with the
// Dawn patches dawn-switch-tint-position-y-up and -depth-zero-to-one is WebGPU's clip space and
// window origin, so nothing is flipped anywhere (SwitchWaker checked this on the console).
#include <deko3d.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "shader_translate.h"

namespace swdk {

// ---- the device (device.cpp) ---------------------------------------------------------------------
struct Renderer {
    DkDevice device = nullptr;
    DkQueue queue = nullptr;
    DkCmdBuf cmd = nullptr;  // recorded only with queue_mutex() held
    uint32_t width = 1280, height = 720;  // the swapchain images
    uint64_t presents = 0;
};
extern Renderer R;

// The window (device.cpp): an image to draw into, then shown. swapchain_acquire blocks until an image
// is free (up to a vsync) and is called outside queue_mutex(), so submits from other threads carry on;
// swapchain_wait (under queue_mutex()) makes the queue wait for the image's fence. The present's
// commands are flushed between that and swapchain_present (under queue_mutex()).
int swapchain_acquire(DkFence* fence);
void swapchain_wait(DkFence* fence);
const DkImage& swapchain_image(int slot);
void swapchain_present(int slot);

// Everything that records into R.cmd or submits holds this: the replay of a queue submit, queue
// writes, the present. Any thread (Aurora's frame worker, its presenter, its FIFO thread).
std::mutex& queue_mutex();

// ---- submissions (memory.cpp) ----------------------------------------------------------------------
// The serial R.cmd records into now; flush() ends it (fence, submit) and starts the next.
uint64_t recording_serial();
// Under queue_mutex(): the commands recorded so far to the GPU, with a fence for their serial.
void flush();
// Any thread: the newest serial the GPU has finished (polls, never waits).
uint64_t completed_serial();
// Any thread, without queue_mutex(): blocks until the GPU has finished `serial` (flushing first if
// that serial is still being recorded). False if the GPU did not get there in 10 s (logged).
bool wait_serial(uint64_t serial);
// Under queue_mutex(): keeps `obj` alive until the GPU has finished the recording serial.
void keep_until_done(std::shared_ptr<void> obj);
void keep_until_done(std::vector<std::shared_ptr<void>>&& objs);
// wgpu_encode.cpp: the gpu60 exact-state engagement and [g60stage] lines,
// printed and reset at each perftimer window.
void gpu60_window_hook(uint64_t firstFrame, uint64_t lastFrame);
// Fresh GPU batch counters (gpu_fresh.h), printed on the [gf15] window line.
// Creation counts are cumulative witnesses, the rest reset per window.
struct Gf15Counts {
    std::atomic<uint64_t> rtColorCreated{0}, rtDepthCreated{0}, rtColorPx{0}, rtDepthPx{0};
    std::atomic<uint64_t> copyColorSrc{0}, copyColorDst{0}, copyDepthRefused{0}, blitColorSrc{0};
    std::atomic<uint64_t> dynVpOps{0}, dynVpSkipped{0}, dynScOps{0}, dynScSkipped{0};
    std::atomic<uint64_t> dynBlendOps{0}, dynBlendSkipped{0}, dynStencilOps{0}, dynStencilSkipped{0};
};
extern Gf15Counts g_gf15;

// ---- gpupass (memory.cpp core, wgpu_encode.cpp sites): per-list / per-pass GPU stamps and the
// barrier census. Measurement only, dk_diag key "gpupass" (Diag::gpuPass). While on, every list
// R.cmd records gets a record: a ListStart stamp as its first command (flush() records it for the
// next serial), a ListEnd stamp just before its fence, and in between the stamps the encoder plants
// (pass begin/end, copy-run begin/end, the present's image wait and blit). Each stamp is a
// dkCmdBufReportCounter(DkCounter_Timestamp) into a 16-byte report whose GPU timestamp sits at +8
// (the payload word at +0 is never read: the gpusplit readback lesson). Records drain on the queue
// thread in flush() once their serial completes; each perftimer window prints [gpupass] lines
// (memory.cpp gpupass_window_hook). The barrier census (wgpu_encode.cpp) tracks the resources each
// segment between two drains reads and writes and classifies every drain barrier by whether the
// work after it touches what the work before it wrote. Barriers are never changed.
namespace gp {
enum Kind : uint8_t {
    ListStart, ListEnd, PassBegin, PassEnd, CopyBegin, CopyEnd,
    PresentWait0, PresentWait1, PresentBlit0, PresentBlit1,
};
enum Bar : uint8_t {
    BarPassEnd,      // render pass end: Fragments + image invalidate
    BarCopyIn,       // first copy of a run: Full + image invalidate
    BarCopyOut,      // first work after a copy run: Full + image|shader invalidate
    BarPresentTail,  // the same Full, but the open run is the present's blit (+ any uploads after it)
    BarPresent,      // the present's own Full before the blit
    BarPresentClear, // the present's magenta / letterbox clear: Fragments
    BarCompute,      // compute pass end: Full
    BarCount
};
enum Cop : uint8_t { CopWriteBuf, CopWriteTex, CopB2B, CopB2T, CopT2B, CopT2T, CopResolve, CopCount };
constexpr uint32_t kMaxStamps = 128, kMaxPasses = 24;
struct PassInfo {
    uint32_t draws = 0, pipes = 0, binds = 0, w = 0, h = 0, colors = 0, depth = 0;
    uint32_t sampled = 0, edgesAny = 0, edgesAdj = 0;  // distinct sampled textures; pass-written ones
};
struct Rec {
    uint64_t serial = 0, cpuSubmitNs = 0, fenceWaitNs = 0;
    bool scissorNull = false, magenta = false, overflow = false, hasStart = false, present = false;
    uint32_t n = 0;
    uint8_t kind[kMaxStamps] = {}, ord[kMaxStamps] = {};
    uint32_t nPasses = 0;
    PassInfo pass[kMaxPasses];
    uint32_t bars[BarCount] = {}, copies[CopCount] = {}, copyRuns = 0, qwFast = 0, qwUpload = 0;
    // census per barrier kind: needed (read-after-write), needed (write-after-write / write-after-read
    // only), unneeded, back-to-back (no work since the previous drain), list edge (next or previous
    // work outside this list)
    uint32_t cenRaw[BarCount] = {}, cenOther[BarCount] = {}, cenNone[BarCount] = {}, cenB2B[BarCount] = {},
             cenEdge[BarCount] = {};
    uint32_t edgesAny = 0, edgesAdj = 0;  // pass-to-pass sampling edges (any distance / adjacent segment)
};
bool on();  // one relaxed load of g_diag.gpuPass
// Under queue_mutex(): the record of the list being recorded; nullptr while off or when the ring
// is full (counted as a drop).
Rec* rec();
void stamp(Kind k, uint8_t ord = 0);  // under queue_mutex(), no-op while off
}  // namespace gp
// wgpu_encode.cpp: the census state follows the list (flush() calls these while gpupass is on)
void gp_census_list_start();
void gp_census_list_end(gp::Rec* r);

// ---- memory (memory.cpp) -----------------------------------------------------------------------------
constexpr uint32_t kCodeSize = 32u << 20;  // shader code (DKSH), bump allocated, never freed
constexpr uint32_t kImageDescriptors = 4096, kSamplerDescriptors = 512;
// Thread priorities: 0x3B at most (SwitchWakerHD's first deko3d NRO died on a thread at 0x3C).
constexpr int kMaxThreadPriority = 0x3B;

void memory_init();

// Upload space for queue writes, valid for the recording serial (under queue_mutex()).
struct UploadAlloc {
    uint8_t* cpu = nullptr;
    DkGpuAddr gpu = 0;
    explicit operator bool() const { return cpu != nullptr; }
};
UploadAlloc upload_alloc(uint32_t size, uint32_t alignment);

// A suballocation of the image heap. Thread-safe.
struct ImageAlloc {
    DkMemBlock block = nullptr;
    uint32_t offset = 0, size = 0;
    int chunk = -1;
};
ImageAlloc image_alloc(uint32_t size, uint32_t alignment);
void image_free(const ImageAlloc& a);  // the GPU no longer uses it (the caller made sure)
// Before dkImageLayoutInitialize of a block-linear 2D image whose level 0 is `rows` rows tall:
// deko3d 0.5.0's level-0 tile can overlap the next level for 6-8-row images (SwitchWakerHD).
void image_tile_size_fix(DkImageLayoutMaker& m, uint32_t rows);

// A memory block of its own, CPU-uncached and GPU-cached (WebGPU buffers). Thread-safe.
struct Block {
    DkMemBlock block = nullptr;
    uint8_t* cpu = nullptr;
    DkGpuAddr gpu = 0;
    uint32_t size = 0;
    explicit operator bool() const { return block != nullptr; }
};
Block block_create(uint32_t size, const char* what);
void block_destroy(Block& b);  // the GPU no longer uses it (the caller made sure)

// Copies DKSH into the code block and initializes the shader; false (logged) if full or invalid.
// Thread-safe.
bool code_load(DkShader& shader, const void* dksh, uint32_t size, const char* name);
// Under queue_mutex(): whether code was loaded since the last call (then the shader caches are
// invalidated before the next bind)
bool code_take_written();
uint32_t code_used();
DkGpuAddr image_descriptors();
DkGpuAddr sampler_descriptors();

struct MemoryStats {
    uint64_t imageBytes = 0, imageChunks = 0, blockBytes = 0, blocks = 0, uploadChunks = 0, cmdChunks = 0;
    uint64_t submits = 0;
};
MemoryStats memory_stats();

// ---- descriptors (descriptors.cpp), under queue_mutex() ------------------------------------------------
// Image slots below kReservedImages and sampler slots below kReservedSamplers are the renderer's own;
// the rest go to WebGPU texture views and samplers. Writes are commands (dkCmdBufPushData).
constexpr uint32_t kEmptyImage = 1;  // a 1x1 black texture (views without a shadow)
constexpr uint32_t kReservedImages = 16;
enum : uint32_t { kSamplerLinearClamp = 0, kSamplerNearestClamp = 1, kReservedSamplers = 16 };
void descriptors_bind();  // at the start of every command list: binds the sets
void write_image_view_descriptor(uint32_t slot, const DkImageView& view);
uint32_t image_slot_alloc();          // 0 when none is free (logged)
void image_slot_release(uint32_t slot);  // any thread; reused at the next flush
void descriptors_reclaim();           // under queue_mutex(): released slots back to the free list
// A sampler slot for this sampler (key: a hash of it), written now if new; the least recently used
// slot the GPU is done with is reused when all are taken (kSamplerNearestClamp if none can be).
uint32_t sampler_slot(const DkSampler& sampler, uint64_t key);
void empty_image_init();  // kEmptyImage, once

// ---- shaders (shaders.cpp) ---------------------------------------------------------------------------
// A compiled stage: the DKSH loaded into code memory, and what each WGSL binding became.
struct CompiledStage {
    DkShader shader{};
    std::vector<SlotBinding> bindings;
    uint32_t workgroup[3] = {1, 1, 1};
};
// One entry point of a WGSL module as a deko3d shader: from the cache file (SD card) when this
// exact WGSL, entry point and stage were compiled before, else translated by Tint here and compiled
// by the uam worker (this thread waits). Null if it cannot be made (logged, GLSL dumped to the SD).
// Results are kept for the process; any thread.
const CompiledStage* compile_stage(const std::string& wgsl, const std::string& entryPoint, ShaderStage stage);
void shaders_init();
struct ShaderStats {
    uint64_t fromFile = 0, compiled = 0, failed = 0, compileNs = 0, compileMaxNs = 0;
};
ShaderStats shader_stats();

// ---- logging -------------------------------------------------------------------------------------
void dklog(const char* format, ...) __attribute__((format(printf, 1, 2)));
[[noreturn]] void fatal(const char* format, ...) __attribute__((format(printf, 1, 2)));
// deko3d aborts without a word when a creation fails (release library: 2359-xxxx), so creations
// log what they are about to do and flush first.
void log_flush();
// The queue is in an error state after a GPU fault, and deko3d aborts on any call that touches it:
// checked before each submit and present.
void check_queue(const char* before);
bool env_flag(const char* name, bool def);

// ---- diagnostics (device.cpp): switches from UserData/dk_diag.txt, read at renderer init ------
// Runtime diagnostics for the renderer. Each switch disables or exposes one piece of the replay
// so a single boot can clear a whole suspect, or read state back (the picture, the most-sampled
// textures) for inspection. No file = every switch at its default below, which is off for all
// but cpthread, gxthread and zcull (a "cpthread=0", "gxthread=0" or "zcull=0" line turns those off too) = normal build. The fields are atomic:
// diag_set below flips them at runtime (the settings menu and the dk_cmd.txt channel are the
// callers), so a switch takes effect from its next use without a reboot.
struct Diag {
    std::atomic<bool> depthOff = false;  // depth/stencil test and write forced off at every pipeline bind
    std::atomic<bool> cullOff = false;   // rasterizer cull mode forced to None at every pipeline bind
    std::atomic<bool> zcull = true;      // the queue's zcull (early depth rejection). On in this test build: SwitchWakerHD fixed the depth-biased decal loss that turned it off here (bias invalidate in wgpu_encode.cpp) and measured +6 fps GPU-bound at stock; "zcull=0" restores the old queue exactly. Creation-time only: read once at queue creation, no menu row
    std::atomic<bool> magenta = false;   // the swapchain image is cleared magenta before every present blit
    std::atomic<bool> picDump = false;   // the picture is read back at a few presents and its content logged
    std::atomic<bool> efbClear = false;  // colour clears of passes with a depth target (the EFB) are magenta
    std::atomic<bool> bufDump = false;   // at a few presents (GPU idle), every buffer's size, usage and non-zero bytes
    std::atomic<bool> texDump = false;   // the most-sampled textures are read back to files at a few presents
    std::atomic<bool> shaderDump = false;   // every translated shader: its WGSL and GLSL are saved as it compiles
    std::atomic<bool> noMerge = false;   // Aurora draw merging off (sets NSMBW_NO_MERGE=1 before the first draw)
    std::atomic<bool> uvLog = false;   // Aurora logs staged textures whose texcoord scale and size disagree (sets NSMBW_UV_LOG=1 before the first draw)
    std::atomic<bool> mtxLog = false;   // Aurora logs the postex matrices staged per draw (sets NSMBW_MTX_LOG=1 before the first draw)
    std::atomic<bool> perfTimer = false;   // Aurora stage timers: producer, map wait and encode totals every 600 frames (sets NSMBW_STAGE_TIMERS=1 before the first draw)
    std::atomic<bool> arrayUp = false;   // Aurora re-uploads every draw's vertex arrays (sets NSMBW_ARRAY_REUPLOAD=1 before the first draw)
    std::atomic<bool> profile = false;   // the runtime's guest sampling profiler captures the game thread while on; turning it off prints the hot list
    std::atomic<bool> poseLog = false;   // the runtime logs each n_controler anim pose drawn (archive, group, pose, map, sequence), once per distinct combination; log only, no draw is ever skipped
    std::atomic<bool> wiiSuppress = true; // the Wii Remote model suppression: while on, the anim pose hook (spm_map_sweep.cpp) skips every draw of the n_controler model (the tutorial demos, the Shooting Star and shake action commands), except the Controls screen's own draw. Its body textures already ship transparent (marker1), so what it drew was floating button faces. The Controls screen's draw is kept so the replacement panel still opens from marker1 there. Skips are logged with a running count ([wiisuppress], first and every 600th). Default on; a wiisuppress=0 line turns it off. diag_init hands the boot value to the runtime through spm_wii_suppress_set, and diag_set forwards flips the same way it forwards poselog
    std::atomic<bool> fps30 = false;     // the 30 fps cap: while on, gameplay presents are shown one in two (the divider in aurora_switch_dk_present), so each shown frame is held for a second vblank and the picture updates at 30 Hz while the guest keeps its own pace. Gameplay only: the present path asks the runtime (spm_gameplay_present) and never caps the title, the loads or the Prepare sweep
    std::atomic<bool> gxSkip = false;    // the GX-suppression spike: while on, alternate gameplay frames have their GX output discarded before any of it is decoded (the runtime's gxskip state in gx_worker.h, forwarded through spm_gxskip_set; Aurora's FIFO sink drops the rest) and their presents are held here like fps30's. The guest tick still runs in full, so a perftimer window prices a tick whose GX costs nothing — L, the number that decides whether a double-step full-speed mode is worth building. Measurement only, not a player feature. Gameplay only, on the same gate as fps30
    std::atomic<bool> dlProbe = false;   // the display-list cache eligibility probe: while on, the runtime hashes every display list the guest submits (gx_dl.cpp's DlProbe, forwarded through spm_dlprobe_set) and each perftimer window prints a [dlprobe] line saying how many of those bytes were the same list at the same address as last time — the share a decoded-list cache would serve instead of re-decoding. Measurement only: nothing is cached, skipped or reordered, and while off the submit path pays one atomic load
    std::atomic<bool> gxDedup = false;   // the GX setter dedup experiment: while on, the runtime's vertex setters skip re-emitting a value Aurora's vertex state already holds (the gxdedup mirror in gx_vertex.cpp, forwarded through spm_gxdedup_set), never while a display list is being recorded. With perftimer on, the log's [gxdedup] line counts skipped/total setter calls per family — the no-change share that decides whether the early-out earns its keep. Takes effect at once
    std::atomic<bool> hashCheck = false; // the vertex-layout hash self-check (lever B P2): while on, every display-list scan-cache lookup also recomputes the layout hash from scratch and counts disagreements with the incrementally maintained Zobrist value (gx_dl.cpp, forwarded through spm_hashcheck_set); with perftimer on, the [hashcheck] line each window reports the checks and disagreements — a nonzero disagreement count means a layout mutation site was missed. Takes effect at once
    std::atomic<bool> applyMemo = true; // the display-list apply memo (lever B L4), on by default (adopted Nov 11, 2026 after the section 5.3 hardware proof: 0 disagreements across 21,556,724 evaluations, desc/fmt hit rate 85.3%, off-vs-on A/B -2.7 ms/present in he2_03 2D and flat in 3D; applymemo=0 in dk_diag.txt turns it off): while on, a scan-cache hit whose list and the vertex state it needs are unchanged since the last successful bundle hand-off skips re-applying the vertex descriptors, formats and arrays to Aurora, and takes the list's Aurora-command verdict from the cache record instead of re-walking the list head (gx_dl.cpp, forwarded through spm_applymemo_set); with perftimer on, the [applymemo] line each window counts evaluations, half hits, full skips, eligibility exclusions, first mismatches and live-read disagreements (a nonzero disagreement count means the memo skipped a desc apply Aurora did not already hold and kills the design). With it off the submit path is the unmemoised code, paying one atomic load per display-list call. Takes effect at once. No menu row
    std::atomic<bool> dstep = false;     // the double-step mode: while on, gameplay runs two guest ticks per shown frame — the first tick's GX output is discarded through the gxskip sink (the runtime's dstep state in gx_worker.h, forwarded through spm_dstep_set) and its present is held here like gxskip's, the second tick renders and shows — so the game advances at up to twice the shown rate; how close to full speed it gets is the rendered tick's price, and the runtime's [dstep] line reports the rate reached. Input is read again on the second tick, so controls answer at tick rate, not shown rate. Gameplay only, on the same gate as fps30; yields to gxskip when both are on, and fps30's divider stands down while this is on
    std::atomic<bool> dflushCoal = false; // the DCFlushRange drain coalescing experiment: while on, a DCFlushRange whose drain would only re-wait for work an earlier flush in the same frame already waited out (no GX records submitted since that drain completed) returns without draining (the runtime's dflushcoal witness in gx_worker.cpp, forwarded through spm_dflushcoal_set); the first flush of a frame always drains and any record submission re-arms the next one. With perftimer on, the [gxworker] block counts the skipped drains, and the DCFlushRange wait-by-cause line is the A/B against the same window with this off. Takes effect at once
    std::atomic<bool> dcNoSync = true; // DCFlushRange without waiting, on unless dk_diag.txt says dcnosync=0 (default since the Nov 7 stock A/B: he2_03 +16%, he1_05 +11%; flips, doors and map changes verified on hardware): while on, a data-cache op (DCFlushRange, DCStoreRange, DCInvalidateRange) whose range is not a screen copy marks the texture, TLUT and display-list caches dirty on the game thread without waiting for the GX worker; a range over a remembered GXCopyTex destination still drains first, exactly as before (the runtime's DcRangeOp in os_cache.cpp, forwarded through spm_dcnosync_set). With perftimer on, the [gxworker] block counts both kinds, and the DCFlushRange wait-by-cause line is the A/B against the same window with this off. Takes effect at once
    std::atomic<bool> invTexQ = true; // GXInvalidateTexAll queued, on unless dk_diag.txt says invtexq=0 (default since the Nov 7 stock A/B: he2_03 +3.9%, he1_05 +2.7% on top of dcnosync; map change and door verified): while on, GXInvalidateTexAll is recorded for the GX worker like any other queued setter instead of draining the ring (its body is one FIFO write; Kind::QueueIfAsked in gx_call_kinds.inc, forwarded through spm_invtexq_set). With perftimer on, the GXInvalidateTexAll entry in the [gxworker] wait-by-cause lines is the A/B. Takes effect at once
    std::atomic<bool> natNoSync = true; // on by default since Brandon's Nov 7 play pass (natnosync=0 turns it off): while on, every native outside the GX layer (by registering file and by address, gx_worker.h NativeSyncPoint; forwarded through spm_natnosync_set) runs without waiting for the GX worker, so the frame's wait lands on the next GX sync point (GXDrawDone, GXCopyDisp, a GX getter or the frame boundary). With perftimer on, the [gxworker] block counts the natives that skipped a wait and the wait-by-cause lines show where it went. Takes effect at once
    std::atomic<bool> kpadNoSync = false; // the input-read no-wait experiment: while on, the controller reads (KPADRead and the per-frame WPAD/WUD getters, non-GX natives, Kind::NoSyncIfAsked in gx_call_kinds.inc, forwarded through spm_kpadnosync_set) no longer makes the game thread wait for the GX worker to finish the frame's records; the wait moves to the next real sync point (GXCopyDisp at the latest). With perftimer on, the wait-by-cause lines show where it went and the frame time is the A/B. Takes effect at once
    std::atomic<bool> gxSvcLate = true; // a drain waiting on the GX worker runs the guest timing service (VI, alarms, audio) only after 4 ms of waiting instead of after every 1 ms timeout (gx_worker.cpp WaitForWorker, forwarded through spm_gxsvclate_set). The [gxworker] service line times it either way. On by default (Nov 8: heavy 3D ~30 -> ~36 fps at stock, judged smoother, audio fine); gxsvclate=0 in dk_diag.txt turns it off. Takes effect at once
    std::atomic<bool> gxFutex = false; // the GX worker sleeps on Horizon's address arbiter instead of a condition variable, so a publish can never lose its wake (a lost one costs the frame up to 1 ms; the [gxworker] replay line counts late wakes either way). gx_worker.cpp WorkerMain/Publish, forwarded through spm_gxfutex_set. Off unless dk_diag.txt says gxfutex=1. Takes effect at once
    std::atomic<bool> gxSpin = true; // the GX worker polls for about 1 ms, yielding, before it sleeps once it has caught up, so the publishes that arrive while the game thread records are not each a kernel wake (gx_worker.cpp WorkerMain, forwarded through spm_gxspin_set); on unless dk_diag.txt says gxspin=0. Takes effect at once
    std::atomic<bool> vcache = false;    // the decoded display-list vertex cache experiment: while on, Aurora remembers what a display list decoded into (its staged vertices, indices, uniforms and draw commands) under a key of the list's bytes plus a digest of the graphics state the decode reads, and a later call of the same list under the same state replays that output instead of decoding again (Aurora's vcache in command_processor.cpp, forwarded through aurora::gx::fifo::vcache_set_enabled). dlprobe measured 99.4% of submitted list bytes in he2_03 coming back unchanged, so most calls should hit. Any doubt is a miss: lists that write graphics state as they decode, lists over 64 KB, indexed lists whose arrays cannot be write-tracked, and several diagnostic modes are never cached. With perftimer on, a [vcache] line each window counts the hits, the misses and the rejects. Takes effect at once
    std::atomic<bool> abToggle = false;  // the automatic A/B alternator: while on, the diag layer flips one other switch at perftimer window closes, through diag_set, and closes each window with an [abtoggle] log line naming the state it ran under (device.cpp), so one dwell at one spot measures both states of an experiment interleaved instead of a manual flip landing mid-window and mixing both into one window's means. The switch to alternate and the cadence ride this key's dk_diag.txt value — "abtoggle=<switch>" or "abtoggle=<switch>:<windows>" — the one key whose value carries parameters, because the file's switches are booleans. No Diagnostics page row: the page writes its own switches back as bare 0/1 lines, which would destroy the parameters (its writer leaves lines it does not own untouched, so the file line survives menu flips). Needs perftimer on: no windows close, no flips
    std::atomic<bool> cpThread = true;   // Aurora decodes GX commands on a thread of its own on core 1, from the end of the frame it is set in (lib/gx/fifo.cpp); on unless dk_diag.txt says cpthread=0
    std::atomic<bool> gxWorker = false;  // the runtime records guest GX calls and replays each one at once (gx_worker.h, Immediate), from the next frame
    std::atomic<bool> gxDefer = false;   // as gxworker, but the records wait for the next sync point (Deferred); implies gxworker
    std::atomic<bool> gxThread = true;   // as gxdefer, but the records replay on a worker thread on core 2 (Threaded); implies both. On by default: mode 3 soaked clean in Prepare run 2 (0 replay errors, 0 skipped draws); a "gxthread=0" line in dk_diag.txt still wins and drops back to mode 0
    std::atomic<bool> dkCmd = false;     // arms the dk_cmd.txt command channel: while off, the present path never opens the file (test build spec A2). Scripted runs set dkcmd=1
    std::atomic<bool> guestCore = false; // helper threads (pipeline compile, uam, presenter) are kept off the guest's core 0 by the pthread trampoline (test build spec B2). Boot-time only: the trampoline reads dk_diag.txt itself, before diag_init exists; this field mirrors it for the boot log
    std::atomic<bool> dkServer = false;  // the debug server (source/debug_server.h, commands in source/spm_debug_server.cpp): a plain-text TCP line server on port 6543 for dev runs. Boot-time only: diag_init starts it once when this is on, and diag_set storing the field starts and stops nothing (the server's own diag command refuses the key). Dev runs only: the server has NO authentication, so anyone on the LAN can flip the switches above, move files and press buttons while it runs
    std::atomic<bool> rttLog = false;    // the Return to Title hang log (spm_map_sweep.cpp's RttLogStep): while the game sits in SEQ_LOAD, the state the file select's startup waits on is written to the log once a second, reads only, nothing is changed. File-only like dkserver: no menu row; diag_init hands the boot value to the runtime through spm_rtt_log_set, and diag_set forwards flips the same way it forwards poselog
    std::atomic<bool> pmsMemo = true;    // on unless dk_diag.txt says pmsmemo=0 (default since the Nov 7 door test: the full search-every-pass patcher cost one ~600-650 ms frame per door, the memo brought the worst door frame to ~180 ms and the longest pacing stall from 2.1-2.8 s to 67 ms). The message-string patch memo (settings_overlay.cpp's PatchMessageStringsMemoised): while on, the passes that rewrite the game's instruction lines for the controller verify each already-patched line at its remembered address and only re-search lines whose check fails, instead of sweeping all of MEM1 per line on every sequence change. The patches applied are identical; a [pmsmemo] log line counts verifications, in-place re-patches, verify failures and full searches. Off: the original search-every-pass function runs untouched. diag_init hands the boot value (on or off) to the runtime through spm_pmsmemo_set, and diag_set forwards flips the same way it forwards poselog
    std::atomic<bool> reverbOff = false; // a measurement: while on, the game's Hi reverb callback (0x802881C0, about 10% of the game thread at stock) renders nothing, through the indirect-call override in ax_effects.cpp, so the mix sounds dry. Forwarded through spm_reverboff_set. Takes effect at once
    std::atomic<bool> godMode = false;   // Infinite HP from boot for test runs (agents and people alike): HP is refilled every frame, as the Cheats page's Infinite HP does, but set from dk_diag.txt so a scripted run never has to drive the menu. Separate from that cheat, so turning either off leaves the other alone. Forwarded through spm_godmode_set. Takes effect at once
    std::atomic<bool> clockFloor = true; // The clock floor (spm_map_sweep.cpp's ClocksStep): while on, any handheld rate reading below stock (1020/384/1331) is raised back to stock; it never lowers a rate and does nothing while docked. On unless dk_diag.txt says clockfloor=0. diag_init hands the boot value (on or off) to the runtime through spm_clock_floor_set, and diag_set forwards flips the same way it forwards pmsmemo
    std::atomic<bool> axfxNative = false; // the AXFX Hi reverb native experiment (ax_effects.cpp's AXFXReverbHiExpCallback registration): while on, the runtime's native wrapper for the game's AXFXReverbHiExp callback (0x802881C0, about 8.5% of the game thread) is armed and reports once in the log; while off, calls pass straight to the translated body, exactly as without the registration. diag_init hands the boot value to the runtime through spm_axfx_native_set, and diag_set forwards flips the same way
    std::atomic<bool> padRecord = false;  // the Grade 1 KPAD input recorder (runtime/src/input_recorder.cpp): while on, every chan-0 sample kpad::ReadSample hands the guest is recorded into an 8 MB RAM ring and flushed once to UserData/Logs/pad-record.bin at stop/exit -- never written mid-run except a safety flush when the ring fills. diag_init hands the boot value to the runtime through spm_input_record_set, and diag_set forwards flips the same way it forwards poselog. A session tool, not a player setting: no menu row
    std::atomic<bool> padReplay = false;  // the recorder's replay half: while on, ReadSample short-circuits chan 0 to the recorded stream and live sampling is skipped. The file rides this key's dk_diag.txt value the way abtoggle's parameters ride its value -- "padreplay=<filename>" resolved under UserData/Logs/, a bare value means pad-record.bin -- because the file's switches are booleans. diag forwards through spm_input_replay_set(const char*). A missing or corrupt file logs one line and leaves live input for the whole run. No menu row: parameter keys and the page's write-back do not mix
    std::atomic<bool> bboxCache = false;  // the hitGetMapEntryBbox aggregate-result cache (bbox design v2): while on, the runtime's helper (bbox_cache.cpp, forwarded through spm_bboxcache_set) may answer the game's map-entry bbox reductions (guest 0x80070298, patched into its translated body at build time by patch-bboxcache.py) from a memoised six-float result keyed by a global writer-bumped generation instead of running the walk; every uncertainty declines to the original walk. With perftimer on, a [bboxcache] line each window counts calls, hits, recomputes, declines, writer bumps and shadow results. Takes effect at once. No menu row
    std::atomic<bool> hitIndex = true;   // the hitNameToPtr persistent index (spm-hit-index design (b)), on by default since v0.4.0 (adopted after the Nov 10 proof: 471,878 shadow comparisons with no wrong answers and an enforcing A/B with no regression; hitindex=0 in dk_diag.txt turns it off): while on, the runtime's helper (hit_index.cpp, forwarded through spm_hitindex_set) may answer the game's name lookups (guest 0x8006F808, patched into its translated body at build time by patch-hitindex.py) from a content-keyed index stamped with a global writer-bumped generation instead of running the scan; a miss is answered 0 with no fallback scan, and every uncertainty declines to the original scan. With perftimer on, a [hitindex] line each window counts calls, hits, misses, declines, rebuilds, writer bumps and shadow results. Takes effect at once. No menu row
    std::atomic<bool> hitIndexShadow = false; // the hit index's shadow proof mode: while on, the helper computes each lookup's would-be answer, the scan always runs, and the body's return block compares the two exactly, counting comparisons and mismatches on the [hitindex] line. Answers nothing. Wins over hitindex when both are on. Forwarded through spm_hitindexshadow_set. Takes effect at once. No menu row
    // gpu60 clean candidate (2026-12-12 audit; flown 2026-12-13, instruments
    // and the decode-side item left behind): the six exact deko state items
    // plus the two copy-pool toggles, all default off, no menu rows. Effective
    // state item = the gpu60state group OR its individual key (gpu60_state.h);
    // bisect is group=0 plus one individual. Deko items are snapshotted per
    // render pass. No default changes without an anchor flight of this binary.
    std::atomic<bool> gpu60State = false;   // group: all six items below (mask 0x5f)
    std::atomic<bool> dkBindDedup = false;  // 24 per-slot UBO/SSBO/texture bind dedup
    std::atomic<bool> dkIbKeep = false;     // 26 keep the index buffer on a pipeline change
    std::atomic<bool> dkEmptyVb = false;    // 27 skip proven-empty vertex state / restart-off
    std::atomic<bool> gxBlendOff = false;   // 28 Add One/Zero blend actually off (unorm only)
    std::atomic<bool> gxDepthOff = false;   // 29 Always + no-write + no-stencil depth test off
    std::atomic<bool> dkPipeDedup = false;  // 25 pipeline component dedup
    std::atomic<bool> dkDirectStage = false;  // dkdirectstage: the four staging-to-shared buffer copies (0.180-0.862 GPU ms/f measured) become a deko-side address remap in Replay::copy (wgpu_encode.cpp); barriers kept, the staging slot is serial-stamped on every submit that binds it (bind groups do not stamp buffer serials), anything but the exact end_batch copy shape falls back to the real copy, and it stands down entirely while frame interpolation is active. [g60stage] window line
    std::atomic<bool> noSnapCopy = false;  // nosnapcopy: a full-target, single-sampled, onscreen clearing resolve samples the EFB directly instead of copying it to the snapshot texture first (~0.70 GPU ms/f; the direct path is the existing no-clear path), forwarded to Aurora through aurora_nosnapcopy_set. Cropped/MSAA/offscreen/same-texture resolves keep the snapshot. [g60stage] window line
    // Fresh GPU batch (gpu_fresh.h), all default off, boot-time dk_diag keys
    // except dkdynstate (snapshotted per render pass). No menu rows.
    std::atomic<bool> dkRtComp = false;     // EFB colour hardware compression
    std::atomic<bool> dkDepthComp = false;  // EFB depth hardware compression, copy engine refused
    std::atomic<bool> dkDynState = false;   // residual viewport/scissor/blend-const/stencil dedup
    std::atomic<bool> copyConvSpec = false; // no-filter copy-conversion blit variant
    std::atomic<bool> gpuPass = false;   // the per-pass GPU stamp instrument and barrier census (gpupass, dk.h namespace gp): while on, every command list gets GPU timestamps at its start and end, at each render pass begin and end, around each copy run and at the present's image wait and blit, plus a CPU timestamp of its submit; the encoder classifies every drain barrier by whether the work after it touches what the work before it wrote, and counts pass-to-pass sampling edges. Each perftimer window prints [gpupass] lines (memory.cpp). Measurement only: barriers and submits are unchanged; while off, each pass, copy and flush pays one relaxed load. Takes effect at once. No menu row
    std::atomic<bool> scissorNull = false; // the fragment-work null arm (pairs with gpupass): while on, every render pass the encoder replays for Aurora (not the present's blit or CRT pass) runs with a 1x1 scissor, clears included, so rasterized pixels drop to almost none while draws, state, vertex work and barriers stay identical. The picture is garbage while it is on. Measurement only, never a setting: abtoggle=scissornull alternates it per perftimer window. Takes effect at the next pass. No menu row
    std::atomic<bool> bboxShadow = false; // the bbox cache's shadow proof mode: while on, the helper stashes each servable call's would-be served bits, the walk always runs, and the body's return block compares the two bit-exact, counting comparisons and mismatches on the [bboxcache] line. Answers nothing. Wins over bboxcache when both are on. Forwarded through spm_bboxshadow_set. Takes effect at once. No menu row
    std::atomic<bool> sealDefer = true; // the deferred present seal (adopted for v0.5.0 after the Nov 14-15, 2026 hardware windows: priced +4.82/+3.68 ms per frame of period in he1_05/he2_03 3D on the instrument build, reproduced +5.16/+3.94 in the sealtrace window, hands-on feel and audio passed): while on, an eligible XFB present stores its seal (the copy-latch wait, AuroraGxSync and the draw-dump counters, the present schedule, aurora_end_frame, the next frame's pre-warm) as pending instead of waiting at the present, and the game thread runs it later at a fire point, ready-in-idle once replay has passed the frame's copy or on need before the next frame's GX work (gx_worker.h, vi.cpp); sealdefer=0 in dk_diag.txt seals at the present, exactly as before. Forwarded through spm_sealdefer_set. Takes effect at the next present. No menu row
    std::atomic<bool> zfreezeLazy = true; // the zfreeze lazy materialization (adopted for v0.5.0 after the Nov 15, 2026 windows: the counter build read the coplanar reference plane zero times in the priced 3D scenes, a 100% dead share against the 70% build bar; the host differential and the hardware witness passed with 0 mismatches across 13,675,440 checks, and with sealdefer on the decode saving cashed as frame period): while on, update_zfreeze_reference records each zfreeze-off draw's resolved plane inputs on a pending ring instead of transforming them, and the plane is computed only where it is read (the frozen-draw pipeline config and uniform bake, the vcache digest and end capture); zfreezelazy=0 in dk_diag.txt restores the eager per-draw transform. Forwarded through aurora_zfl_set_lazy. Takes effect at once. No menu row
};
extern Diag g_diag;
void diag_init();
// Sets one switch by its dk_diag.txt name ("depth_off", "nomerge", ...), at runtime: the
// interposer switches flip here, the six Aurora switches are forwarded to Aurora's own flags
// (dk_aurora.h), the profile switch to the runtime's guest profiler, and the GX record switches
// to the record ring. False for an unknown name. Any thread.
bool diag_set(const char* key, bool on);
// The read side of diag_set: the current state of one switch by name, for the Switch
// settings menu's Diagnostics rows. Unknown names read as off.
bool diag_get(const char* key);
// Every switch, in dk_diag.txt order, for the listings that are not the settings menu
// (the debug server's "diag" command, which has to answer for keys it does not know by
// name in advance). The callback gets the file spelling and the current value.
void diag_enumerate(void (*visit)(const char* name, bool on, void* user), void* user);
// Every switch back to its Diag default (the field initialisers above), through diag_set,
// so each switch's runtime forwarding runs the same way a hand flip's does. For the
// settings menu's Reset all settings; the caller writes dk_diag.txt back afterwards.
void diag_reset_defaults();
// R.presents, for "[diag]" log markers written outside device.cpp.
uint64_t diag_present_count();
// Pushes every buffered diagnostic line to UserData/Logs/stderr.log now: Aurora's mtxlog
// buffer, a partial perftimer window while perftimer is on, the stderr stream itself, and a
// "[diag] logs flushed (<reason>)" marker last, so the pulled file's tail proves where the
// flush point was. Any thread.
void diag_flush_all(const char* reason);
// The dk_cmd.txt command channel: the present path calls this every 30th present; when
// UserData/dk_cmd.txt holds a command it is executed and the file truncated. The commands
// are listed at diag_cmd_poll in device.cpp.
void diag_cmd_poll();

inline uint64_t now_ns() {
    uint64_t ticks;
    asm volatile("mrs %0, cntpct_el0" : "=r"(ticks));
    return ticks * 625 / 12;  // 19.2 MHz
}

constexpr uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

}  // namespace swdk
