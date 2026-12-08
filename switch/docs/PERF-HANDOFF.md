# Performance: state, method and findings (Dec 7 2026)

Goal: 60 fps at stock clocks (1020/384/1331), meaning a game-thread frame under 16.7 ms. Handheld only.

Threads: the game thread on core 0, Aurora's GX decode thread on core 1, and the GX worker plus Aurora's frame worker sharing core 2. Frames quantize to the retrace grid: a frame that misses its retrace waits a whole one, so own work plus waits have to fit under 16.7 ms nearly every frame, not on average.

Base state: main @ 2ca6653 (v0.5.3 plus two README commits; tag v0.5.3 = b4baa90). The card's resident build is v0.5.3, spm-nx.nro SHA-256 96e4fcd7 (58,419,397 B), dk_diag baseline SHA-256 82aeb448 (1893 B). Two unmerged branches carry current work: the clock floor on sudo/clockfloor and the evt detector on claude/evtdetect (measurement-only, never merged by design).

## Where things stand (stock clocks, 1.5x render scale)

Accepted baseline, Session A, Dec 7 2026 (floor build with the floor OFF, two accepted boots agreeing within ±0.5 ms/f on every scene; pooled):

| Scene | Period (ms/f) | ~fps |
|---|---|---|
| he1_05 2D | 26.213 | 38 |
| he1_05 3D | 32.560 | 31 |
| he2_03 2D | 27.878 | 36 |
| he2_03 3D | 32.651 | 31 |

| Area | State | Bound by |
|---|---|---|
| Light 2D and 3D | 60 fps | nothing |
| Heavy 2D (he1_05, he2_03) | ~36-38 fps | the game-side chain: GX worker replay plus decode, and the end-of-frame waits |
| Heavy 3D (he1_05, he2_03) | ~31 fps | the frame chain as a whole; heavy 3D is GPU-paced (GPU busy 24.4 of 27.9 ms in he1_05 3D, Nov 13 re-derivation), not game-thread-bound as once framed |

Lowering the render scale helps heavy 2D only until the game chain binds: fill is not the whole story anywhere heavy. Render scale itself was tested as a lever and killed (below).

Era warning: absolute periods do not compare across the sealdefer boundary (v0.5.0). Pre-sealdefer numbers in older notes are a different era; do not pool them with the baseline above. One older figure is unverifiable outright: the v0.5.0 he1_05 3D period of 27.88-27.95 ms/f exists only in board notes, with no VM source behind it. Do not quote it as measured.

## What shipped, and what it measured

The ledger is the authority for what is in main (merged 11 / killed, below-bar or closed 20 core plus 3 mechanism closures / hold or re-price-only 7 / inconclusive or void 2).

- **Door hitch** (v0.2.0): the message-string patcher swept all of MEM1 for every patched line on every area change (~600 ms per door). `pmsmemo` (default on) memoizes the patched addresses; the sweep now runs only for lines whose check fails.
- **Drain avoidance** (v0.2.0): `natnosync`, `dcnosync` and `invtexq` (all default on) removed the GX worker drains that most guest calls used to pay; in the Nov 7 stock A/B they took he2_03 from 27.8 to 36.3 fps and he1_05 from 29.0 to 36.7. What is left is the end-of-frame wait at CopyDisp.
- **`gxsvclate`** (default on, PR #26): a drain waiting on the worker runs the guest timing service only after 4 ms instead of at every 1 ms timeout. Settled on Nov 8; it has no isolated period number, and older fps figures for it predate sealdefer and do not compare to the current baseline.
- **`gxfutex`** (default off, PR #26): the worker sleeps on Horizon's address arbiter instead of a condition variable. Lost wakes go to zero; frame time measures neutral, so it stays an opt-in switch.
- **Save-load hitch** (fixed in v0.3.0): every boot on every build had one frame of ~6.5 s in the load window, a second or two after the player got control. The culprit was the VI stall watchdog, a bring-up diagnostic that dumped the guest thread table unconditionally 30 s after startup; the dump holds the fiber table mutex while it walks every fiber's guest stack, and at load time that walk took ~6.5 s. Two-part fix: the watchdog only dumps when nothing has been presented or the picture is black, and the dump now walks a snapshot taken under the lock instead of holding the lock for the walk. Proof: three boots, load-window longest frame 6,483-7,257 ms before, 234-259 ms after, zero dumps.
- **Frame overlap** (P1+P2+lever A plus carry fix): merged, and perf-neutral (~0). The end-of-frame wait moved into the copy latch; it did not shrink. The old framing of frame overlap as the top unclaimed lever is dead: the wait has three creditors (worker replay, Aurora decode, frame worker), and the frame-worker join itself measured 0.000/0.001 ms/f, which is not a lever.
- **Sealdefer Design A** (v0.5.0, default on): +4.82 ms/f he1_05 3D, +3.68 he2_03 3D (one boot, 9 ON + 8 OFF windows, clocks stock 40/40). Design B (seal on the GX worker) measured slower and stays rejected; re-proposing it is a re-roll.
- **Zfreeze Tier 2 lazy** (v0.5.0, default on): +0.589 ms/f pooled on top of sealdefer (decode -0.812).
- **Applymemo** (default on): adopted on desk headroom (2.4-3.0 worker ms/f); never separately priced.
- **Hitindex** (v0.4.0, default on): no gain claimed, no regression; 471,878 shadow comparisons, 0 mismatches.
- **Sqrt native** (merged 40476c3) and **LinkList natives** (merged 68a4785): both bit-exact and both period ~0. Guest-side savings of ~0.9-1.6 ms/f each did not convert to period. (Older session records say "branch stays unmerged" for both; the merge-bundle record supersedes them. They are in main.)
- **Bbox aggregate cache** (merged, **default OFF**): period ~0; guest walk -1.84 ms/f in he1_05; 303,617 shadow comparisons, 0 mismatches. It ships off. Any text implying it is on by default is wrong.
- **PGO session-1 profile**: the baseline profile in all releases (fit 22646/22646, 0.0% stale). The session-2 merge is parked by maintainer decision (neutral within ±2% noise, 4 boots).
- **zcull** (on in the shipped dk_diag): price INCONCLUSIVE. The stock A/B/B/A was never completed; the owed stock-clock verdict remains open.

## The clock lottery and the clock floor (Plan 1: closed, floor passed)

The old "slow boot" is a GPU clock lottery at launch, not an SPM bug. On a losing launch the GPU starts at 307.2 MHz instead of 384 (one clock step, ~25% of GPU speed) and may step up on its own later, stay down, or stay down until something corrects it. The same lottery hits JSRF, FrightWorks and CTTR.

Census (Dec 3-4 2026, 190 clock-known boots; a boot counts only with a recorded first clock reading):

| Project | Boots | 307 at first read | Rate |
|---|---|---|---|
| JSRF | 66 | 22 | 33% |
| SPM | 33 | 9 | 27% |
| FrightWorks | 56 | 23 | 41% |
| CTTR | 35 | 34 | 97% |
| All | 190 | 88 | 46% |

Do not quote the pooled 46% alone: it is composition-dependent. CTTR's 97% is partly a sampling-time confound (its start lines sample pre-watch, before any enforcement). First launches roll 307 far more often than relaunches (excluding CTTR: first 26/47 = 55%, relaunch 20/91 = 22%). Of 88 boots that read 307 first, 31 later stepped to 384 (8 spontaneously, 23 corrected by a title's own watch); zero boots ever moved 384 down to 307. Sleep-gap effects cannot be computed from the record (sleep/wake times were never logged), and every clock-known boot launched via a forwarder tile, so no forwarder-vs-hbmenu comparison exists.

What sets 307 is not decided. Best fit: the title launches at a Horizon launch default of 307 and a stock-profile enforcement raises it to 384 shortly after. The installed clock module is hoc-clk (tid 00FF0000636C6BFF), not retronx sys-clk; the sys-clk config has no SPM section, and the horizon-oc config already carries stock sections for SPM, FrightWorks and CTTR. The decisive test (the same launches with hoc-clk disabled) is a maintainer call and has not been run. It no longer matters for SPM: the floor below removes the symptom regardless of the cause.

**The floor** (branch sudo/clockfloor, commits 9244c8c + 2dec4ba; NRO 0f35f8b7, 60,065,989 B): a `clockfloor` dk_diag key, default ON as built. Handheld only; it raises any domain reading below stock to exactly stock (1020/384/1331, compared in Hz), never lowers a rate, and does nothing docked. A tug-of-war guard stands the floor down for the boot if it has to apply a fourth time within a rolling 60 s, and logs it. There is no restore leg. The branch also carries the [clocks] boot printer (ported from bc4b050), which main does not have.

Session A flight (Dec 7 2026) verdict, pre-registered bars, relaunch class only (the first-launch class was cancelled in both arms by maintainer decision: a slept console cuts sys-agent and cannot be woken remotely; first launches are recorded as not flown by that decision, never as pass or fail):

- Bar 1a (every ON boot reads GPU 384 by its first [clocks] line): PASS, 15/15 flown boots. The floor applied in 6 counted boots, every apply before that boot's first [clocks] line.
- Bar 1b (zero tug-of-war stand-downs): PASS. Six applies total, never more than one per boot.
- Bar 1c (audio clean in a play pass): PASS, graded on the player's own ears listening live during the play pass; the one "[audio] output queue full" log event was inaudible.
- Bar 2 (floor-on heavy-scene period inside the floor-off stock family): PASS. ON gameplay pooled he1_05 3D 32.517 / he2_03 3D 32.455 vs OFF stock family 32.536 / 32.607. In 3/3 floor-applied gameplay boots, a 307 roll cost nothing.

Session lottery observation: the relaunch 307 rate across both arms was 13/28 (~46%), roughly double the census relaunch rate (~22%), under this session's back-to-back relaunch cadence.

**Release default: ON.** A ruling on Dec 7 2026 sets the floor default-on in release builds; the branch already builds it that way (dk.h initializer and its runtime twin both true, unconditional diag forward, no compile gate stripping it). Merging sudo/clockfloor into main remains a separate maintainer call.

## Method

- **Stock-clock gate.** A run only counts at stock clocks, certified by the run's own [clocks] lines (1020/384/1331). The old segment-rate proxy is retired: builds carrying the printer (the floor and detector branches) certify directly, and a boot whose first [clocks] sample reads GPU 307 is VOID for baseline purposes even if it steps up later (Session A base2 is the kept specimen). Main has no [clocks] printer yet; that is why the Session A baseline flew on the floor build with the floor off.
- **One variable per A/B.** Flips go through dk_diag.txt on one build wherever the change allows it, and builds are identified by SHA-256 everywhere. ON/OFF/ON across separate boots for anything that ships on a measurement.
- **Instrument before theorizing.** The counters that settled questions here: the [vi] pacing windows (longest frame per 600 presents), the [gxworker] wait-by-cause lines, the [frametime]/[cpthread] stage windows, and targeted one-off instrumentation added for a single hunt and removed after. Several confident theories died to a single instrumented run; the ruled-out list below is mostly those.
- **The ear is a metric.** Any change that touches wait or service cadence gets a play pass for audio before it counts as done.
- **No per-frame or per-event stderr prints on the guest thread.** SPM's stderr is line-buffered to the SD file by deliberate design (crash fidelity: the last lines survive), so every stderr line is a synchronous SD write on the writing thread. No hot guest-thread writer exists today, and none may be added: a per-frame or per-event print on the guest thread would silently tax every frame. The perftimer window prints are exempt by construction: they are fprintf(stderr) from the frame worker's encode path, once per 600 encoded frames, and they are inside every flight number ever taken, identical across arms.
- Console work follows the claim protocol (`/agent-claim.txt` on the card, capture-verified foreground before the first input), and the card is restored to the release build and the pre-run dk_diag bytes after every run, with the UserData snapshot restored wholesale and hash-verified.

## fcvtguard: CLOSED (Plan 3)

The guarded bare-fcvt variant is dead, and the old handoff's framing of it as built-and-awaiting-proof must not survive: **its console proof ran on Nov 8 2026 (§62, NRO 0ad276c5) and FAILED.** About 49,600 of 2,589,904 sampled values differed in every FZ and rounding state, concentrated in the NaN payload band. The guard's premise (the masked sequence is the identity above the flush threshold) is false for NaNs: its magnitude test passes NaN bit patterns through to the plain cast, whose NaN differs from the masked sequence's. The bare form also failed fcvtcheck (53,029 / 53,095 differences per FZ state, saturation edges). The shipped masked sequence stays; the fcvt/translator line is fully closed.

The price was also wrong: the old 1.0-1.3 ms/f figure priced the whole rounding helper, not the guard's share. The paper re-price (Dec 3 2026) puts a guarded form at ~0.1-0.7 ms/f, central ~0.3-0.5, below the 0.5 ms/f go-bar at the central estimate. The Nov 8 branch (95567aa + c5e2994) is dead by the zero-differences gate and must not be ported to main as-is; it was not found in any local clone. A revival is a new variant, not a port: a redesigned NaN-aware guard, re-proven to zero differences on an §81-style corpus, freshly re-priced, then a same-boot A/B.

## Ruled out (don't redo)

- **Dirstate** (direct state path, via dlsplit): KILLED at -2.472 ms/f pooled (47 windows). The fifo-parse side fell 1.44-1.47 and the worker side ate more. With dlid's census behind it (state-repeat 0 of 22,144,250 = 0.00%), the whole decode front is CLOSED: dlsplit, dirstate, the DL cache, and O4 merge-DL-walks (worker interpreter ~4.5-5x decode cost per KB) are all dead.
- Small translator tweaks: compare-branch fusion, the CR / call-guard / callcount gates, the EABI exit-flag liveness batch. The game thread's own work barely moves for any of them. (The call-site sqrt intrinsic is the exception that proves the rule: it merged, bit-exact, and still gained ~0.)
- Bare and guarded fcvt single rounding: both DIFFERENT on differential test. See the fcvtguard section; the masked form stays.
- Lost worker wakes as the cause of the CopyDisp wait: real but tiny; gxfutex above is the whole story.
- Retrace starvation theories for the save-load hitch: polling retraces from the scheduler, from fiber switches, and from a wall-clock thread (unsafe: it crashed in the audio deferred path) all left the stall standing, because the executor was blocked on the fiber mutex, not short of polls.
- Depth pre-pass and culling as 2D costs: exonerated by direct measurement. Pass merging: there is one main scene pass; nothing to merge.
- Reverb off / native reverb: no gain (it runs in retrace idle), and a hand native is blocked anyway because the callback is table-called.
- Walkfast dispatch fork (+0.360 pooled, real stage savings that did not convert): KILL, below the 1.0 keep bar. Regpath (+0.489 pooled, missed its 0.5 keep bar by 0.011; a second price was -0.175, secondary-only): below bar, not merged. Qdeep depth 32 (+1.079 pooled but attribution unstable; depth 64 -0.775): not adopted. C2 core2rebalance (+0.036) and C3 gxpri (+0.107): KILL. C4 finpub (+0.036 vs +0.5 keep): below bar; the copy-latch §4 line is closed.
- Concat native (PSMTXConcat): slower (-0.92 he2 3D, -0.29 he1 3D pooled) despite 7,709/7,709 shadow agreement. Front closes.
- Render scale 1.5x to 1.0x: -1.21% / -1.99% (he2/he1 3D), below the 3% kill line both scenes. KILL.
- vcache (decoded DL cache): 0 hits in 1,254,422 lookups and ~-50 ms/f churn when armed. DEAD. gxdedup: counts real, bought no time anywhere. CLOSED.
- O1 state-run baking: -25.429 pooled (S1b), -66.686 (A1b), plus a 641.6 MB/boot leak. KILL twice, line closed. O2 delta publish: closed (correctness failed). O3 generation token: zero cashable share. CLOSED.
- Sealdefer Design B and C5 (seal at Present): B measured slower (structural tie); C5 rejected by deadlock proof at the desk, never built.
- dmutex shape-A fix: the wakeup-latency mechanism was confirmed (Nov 30 clocks re-fly), and the fix was then KILLED on price (pooled -0.034 ms/f; the worker handoff time did not fall at all). Mechanism and fix are opposite signs; do not collapse them. Line closed. (The analyzer scripts print "WAKEUP LATENCY CONFIRMED" mechanically even when their own gates fail; analyzer verdict lines are not verdicts.)
- Dawn bypass: Dawn's share is 0.300 ms/f pooled against a 5 ms/f bar. OFF THE TABLE. GPU barrier front: gap-after-pass plus gap-after-copy 0.044 ms/f vs a 1 ms/f bar. DEAD. Frame-worker join deferral: 0.000/0.001 ms/f. NOT A LEVER.
- ArrFast and helpercore0: within noise / period identical. CLOSED. MultVec narrow admission: 0 of 61 sites admitted. MOOT.
- Lever B (split merge gate): dead in all forms, structurally: 0.0-0.3% byte-identical inter-draw state. Its old 5-15% / 20-50% convertible-share estimates were hypotheses the fixed instrument killed; do not quote them as a live pool.

## Hold / built-unflown / re-price-only

- **C2b floaters01**: built, never priced (pthread shim, ideal cores 0/1).
- **Qdeep depth 32** and **Regpath**: re-price candidates only, in that order (Regpath first), and only if the chain unpins and attribution is answered.
- **PGO session-2 merge**: parked, maintainer's call.
- **Lever B L6**: design only, closed in all forms (above).
- **O5 record-stream diet**: never built; honest ceiling 0.5-1.5 ms/f, realistic ~0.5-1.0, below bar.

## Frame-rate-dependent evt races (Plan 4)

A static census (Dec 4 2026) walked 9,031 evt spawn sites from 7,268 scripts looking for the Francis shape: a spawned child with a frame-counted wait whose hard tail dies when its parent ends first. 7,991 sites analyzed; 1,040 unresolved (11.5%, dominated by a REL/DOL revision mismatch: 612 sites point at one DOL target, 0x804B1320, that is data in this DOL revision). The Francis reveal itself (spawner 0x80446E98, fixed in v0.5.3) lands in the candidate set at ff = 58, which validates the model.

Headline correction: **the census's live Tier 1 candidate count is now zero.** The only other Tier 1 body, the mac_02 story-flag child (4 spawners), existed only in rel.bin, the spare REL build. Three in-tree sources agree the game loads relF.bin, and in relF the same body is never-wins: its two door fades resolve to 500 ms wall-clock waits each (1000 ms of child wall time) against the parent's 100 ms, so it loses at any frame rate, on original hardware too. It was the revision mismatch the census itself flagged. A detector hit at mac_02 is a mechanism confirmation (read by site identity, not by rem margin; rem understates the ~400 ms of fade remaining), with a strong benign-by-design reading; under the promotion rule a one-shot story scene is a maintainer call regardless.

What remains live is Tier 2: 131 loses-at-60 sites / 25 bodies on the end_evt-aware list, including the default NPC script 0x803FA290 (48 no-blocking spawners) and the default enemy-death script 0x803FA6D8 (50 sites, the death-child paradox: its parent's lifetime is runtime-dependent, so nothing there is proven either way). Ops 0x0C-0x17 turned out to be zero-time conditionals, not waits; op 0x0B (evt_halt) is an unbounded condition wait the built detector cannot see (halt never sets the blocked byte it tests), so covering halt needs a detector revision, which is a maintainer build call.

**Detector**: branch claude/evtdetect, NRO c0d842e1 (60,065,989 B), built Dec 6 2026; one hook at evtDelete behind the `evtdetect` dk_diag key (default off); carries the [clocks] printer; measurement-only, never merged by design. Flights are prepped and owed: a Francis control boot on File 2 (the player triggers the fight hands-on; the boot calibrates the never-flown detector against the one known-answer site, it does not re-test the fix), then a town + combat boot (mac_02 entry churn for the NPC body, he1_05/he2_03 kill volume for the death body), then conditionally a story-beat boot and a sweep. Promotion rule: census hard tail AND detector hit at stock AND rem > 0 with margin AND chain=0, reproduced in at least 2 separate map entries, or a single hit in a one-shot story scene (maintainer's call). No site is fixed from census data alone or from a detector hit alone.

Save facts the flights depend on (from the Session A claim-time snapshot): File 1 is Ch 1 mid (story counter 25); File 2 is Ch 3-4 Fort Francis, pre-defeat (counter 124, byte-identical to the Dec 1 backup); File 3 is Ch 1 start (counter 22); File 4 is an empty slot (its Ch 8 strings are residue of an erased file, not a loadable save). No slot sits at a mac_02 story beat (62/174/301/354). The live File 1 save hashes 698c82cf; the often-quoted 2d50f984 is an archived PrepareGraphics copy, not the live save.

## Invisible-default audits (Dec 7 2026)

Borrowed from the NSMBW-NX post-mortem pattern (configuration that silently degrades on Switch), two audits ran against main @ 2ca6653. Neither trap is sprung in SPM: Audit 1 (degenerate platform queries driving threading defaults) CONFIRMED 0 / CLEAR 5 / 1 settled below; Audit 2 (per-line log flush on the guest thread) CONFIRMED 0 / CLEAR 9, with its one open sub-question settled at Session A closeout (the runtime transcript pump never engages on Switch: a full session left a 156 B header-only console.log beside a full stderr.log).

The one real finding: Aurora's pipeline-compilation pool size comes from `std::thread::hardware_concurrency()`, and in this toolchain (devkitA64 r30, libstdc++ 16.1.0) that function compiles to a constant 0 (two instructions: load 0, return; every nprocs config macro is undef). The pool's 1 worker is the `== 0` fallback in pipeline_worker_count() firing, not a sized decision. Whether 1 is the ideal count stays open (it may be right for the 3-core topology; a second prewarm worker is two-sided). The hygiene fix, an explicit `__SWITCH__` override that chooses the count (likely still 1), is proposed and awaiting maintainer approval. No perf claim. Everything else in SPM's worker topology is single hard-coded threads gated by explicit dk_diag/config keys or platform rules.

## Next levers

1. **Session B: price the frame chain's stages (Plan 2 step 2).** The accepted baseline now exists, so the null arms can fly: a diagnostic build (printer, the gpupass spin suite, scissornull/gpupass, replaynull, encnull) prices worker replay, encode, and guest production against gxskip's joint null. A stage converts only if its null arm and its add arm agree; disagreement is UNRESOLVED, not a price. The deep-pipelining fork is declared only if at least 2 stages convert AND their prices are non-additive (sum exceeds the gxskip joint price by at least +0.5 ms/f); only then does the +1-frame-latency question reach the maintainer. The Session B flight is underway in the shared console session (Dec 8 2026).
2. **Detector flights (Plan 4)**, above: prepped, awaiting a console turn and the maintainer's go.
3. **zcull's owed stock verdict**: complete the A/B/B/A at stock clocks.
4. Housekeeping that needs the maintainer's word: merging sudo/clockfloor; the pipeline-worker `__SWITCH__` override; the hoc-clk-disabled decisive test.

## Rules

- Measure at stock clocks only, certified by each run's own [clocks] lines. Use godmode=1 and perftimer=1 for runs. Identify NROs by SHA-256.
- Follow the console claim protocol, and screenshot-check the foreground before launching or sending input.
- No per-frame or per-event stderr prints on the guest thread (see Method).
- Commits carry the maintainer's authorship. No pushes, tags, merges or GitHub writes without the maintainer's say.
- Restore the card to the release build and the dk_diag to its pre-run bytes after every run.
