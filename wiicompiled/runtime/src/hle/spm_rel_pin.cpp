// Pins relF to its pre-linked address. relmgr.c loads the decompressed REL into HEAP_MAIN with __memAlloc, and the
// translation (projects/spm/tools/prelink_spm_rel.py) is linked for the address that allocation lands on. The heap
// head below it moves with whatever was allocated before, notably the message files, which differ per language on
// the PAL disc, so when the block would land below the pre-linked image a padding block fills the gap first.
#include "hle_stubs.h"

#include "abi_bridge.h"
#include "memory.h"
#include "runtime_log.h"

// The BSS pin below is USA-only: the PAL layout has not been checked against its own prelink, so PAL
// keeps the image pin and the module report only. make_pal_runtime.py sets this to 1 in the PAL copy.
#define SPM_REGION_PAL 0

namespace {

constexpr uint32_t kMemoryWp = 0x8056D188u;             // memory.c wp (spm-headers memory_wp): heapHandle[] at +0
constexpr uint32_t kMemAllocFromExpHeapEx = 0x80292FC0u; // MEMAllocFromExpHeapEx(heap, size, align)
constexpr uint32_t kMemFreeToExpHeap = 0x80293070u;      // MEMFreeToExpHeap(heap, block)
constexpr uint32_t kRelImage = 0x80BF6840u;             // spm_rel_layout.json image (vi.cpp kExpected)
constexpr uint32_t kRelMinSize = 0x300000u;             // only relF is this big (decompressed ~3.2 MB)
#if !SPM_REGION_PAL
constexpr uint32_t kRelBss = 0x80F12660u;               // spm_rel_layout.json bss: what the translated code embeds
constexpr uint32_t kRelBssSize = 0xEBCu;                // spm_rel_layout.json bss_size (REL header +32)
constexpr uint32_t kRelBssMaxGap = 0x100u;              // natural block must sit just below the target (0x20 today)
#endif

uint32_t ExpAlloc(const CpuContext* cpu, uint32_t heap, uint32_t size, int32_t align) {
    CpuContext call = *cpu;
    call.gpr[3] = heap;
    call.gpr[4] = size;
    call.gpr[5] = static_cast<uint32_t>(align);
    InvokeIndirectCpu(kMemAllocFromExpHeapEx, &call);
    return call.gpr[3];
}

void ExpFree(const CpuContext* cpu, uint32_t heap, uint32_t block) {
    CpuContext call = *cpu;
    call.gpr[3] = heap;
    call.gpr[4] = block;
    InvokeIndirectCpu(kMemFreeToExpHeap, &call);
}

#if !SPM_REGION_PAL
// The translated relF code embeds BSS base 0x80F12660, but the guest heap naturally places the BSS
// block 0x20 lower, so data pointers the guest relocates and code immediates disagreed by 0x20
// (stale item-select lists, and code-side BSS tail past the real block). Fill the small gap with a
// permanent padding block, the same technique as the image pin, so guest OSLink and the translated
// code use one base. Any check failing keeps or restores the natural block: never a half-placed BSS.
uint32_t RelfBssPin(const CpuContext* cpu, uint32_t heap, uint32_t natural) {
    if (natural == kRelBss) {
        RT_LOGF(RT_TAG_HLE, "[relbss] BSS already at pre-linked 0x%08X\n", natural);
        return natural;
    }
    const uint32_t gap = natural != 0 && natural < kRelBss ? kRelBss - natural : 0;
    if (gap <= 0x10u || gap > kRelBssMaxGap || (gap & 0x1Fu) != 0 || !Memory::Contains(kRelBss, kRelBssSize)) {
        RT_LOGF(RT_TAG_HLE,
                "[relbss] REFUSED: natural BSS 0x%08X is not just below pre-linked 0x%08X; keeping natural block\n",
                natural, kRelBss);
        return natural;
    }
    ExpFree(cpu, heap, natural);
    const uint32_t pad = gap - 0x10u;  // minus the block header the BSS block needs
    const uint32_t padding = ExpAlloc(cpu, heap, pad, 0x20);
    uint32_t block = 0;
    if (padding == natural && padding + pad + 0x10u == kRelBss) {
        block = ExpAlloc(cpu, heap, kRelBssSize, 0x20);
    }
    if (block == kRelBss) {
        RT_LOGF(RT_TAG_HLE, "[relbss] BSS padded 0x%08X -> 0x%08X (padding 0x%08X size 0x%X, pinned)\n", natural,
                block, padding, pad);
        return block;
    }
    if (block != 0) {
        ExpFree(cpu, heap, block);
    }
    if (padding != 0) {
        ExpFree(cpu, heap, padding);
    }
    const uint32_t restored = ExpAlloc(cpu, heap, kRelBssSize, 0x20);
    RT_LOGF(RT_TAG_HLE,
            "[relbss] FAILED: padding 0x%08X candidate 0x%08X did not place BSS at 0x%08X; rolled back to 0x%08X\n",
            padding, block, kRelBss, restored);
    return restored;
}
#endif

} // namespace

// 0x801A5634 -> __memAlloc(heapId, size): MEMAllocFromExpHeapEx(wp->heapHandle[heapId], size, 0x20) plus the pin.
extern "C" void SPM__memAlloc_Cpu(CpuContext* ctx)
{
    const uint32_t heapId = ctx->gpr[3];
    const uint32_t size = ctx->gpr[4];
    const uint32_t heap = Memory::Read32(Memory::Read32(kMemoryWp) + heapId * 4u);
    uint32_t block = ExpAlloc(ctx, heap, size, 0x20);
    if (heapId == 0 && size >= kRelMinSize && block != 0 && block < kRelImage) {
        ExpFree(ctx, heap, block);
        uint32_t pad = kRelImage - block - 0x10u;  // minus the block header the padding's successor needs
        for (int attempt = 0; attempt < 4; ++attempt) {
            const uint32_t padding = ExpAlloc(ctx, heap, pad, 0x20);
            block = ExpAlloc(ctx, heap, size, 0x20);
            if (block == kRelImage || block == 0) {
                break;
            }
            ExpFree(ctx, heap, block);
            ExpFree(ctx, heap, padding);
            pad += kRelImage - block;
        }
        RT_LOGF(RT_TAG_HLE, "[relpin] relF block padded to 0x%08X (%s)\n", block, block == kRelImage ? "pinned" : "FAILED");
    } else if (heapId == 0 && size >= kRelMinSize && block != kRelImage) {
        RT_LOGF(RT_TAG_HLE, "[relpin] relF block at 0x%08X is above the pre-linked image 0x%08X\n", block, kRelImage);
    }
#if !SPM_REGION_PAL
    // Armed only by the image block landing exactly on the pin; the first heap-0 allocation of the
    // exact BSS size after that is relmgr's BSS block (image alloc, uncompress/copy, fileFree, then
    // __memAlloc(0, *(image+32))) and consumes the arm whatever the outcome.
    static bool s_relfBssArmed = false;
    if (heapId == 0 && size >= kRelMinSize && block == kRelImage) {
        s_relfBssArmed = true;
    } else if (s_relfBssArmed && heapId == 0 && size == kRelBssSize) {
        s_relfBssArmed = false;
        block = RelfBssPin(ctx, heap, block);
    }
#endif
    if (block == 0) {
        RT_LOGF(RT_TAG_HLE, "[relpin] __memAlloc(%u, %u) failed\n", heapId, size);  // the game's own assert follows
    }
    ctx->gpr[3] = block;
}

PPC_NATIVE_OVERRIDE_VOID(801A5634, SPM__memAlloc_Cpu, (CpuContext* ctx), (ctx));
