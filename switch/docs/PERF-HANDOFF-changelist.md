# PERF-HANDOFF rewrite — changelist (Dec 7, 2026)

Current handoff: `switch/docs/PERF-HANDOFF.md` on the LOQ clone (main tree),
dated Nov 8 2026, 7,631 B, SHA-256 49cd4cda. Draft: `PERF-HANDOFF-draft.md`
in this folder, ~23.6 KB. The draft preserves the old document's structure
(goal → where things stand → what shipped → method → ruled out → next
levers → rules) and every still-true paragraph; everything below is the
delta and why.

## Section by section

- **Header / base state (new preamble).** Date moved to Dec 7 2026. Added
  the base-state block the old doc lacked: main @ 2ca6653, resident v0.5.3
  NRO 96e4fcd7, dk_diag baseline 82aeb448, and the two unmerged branches
  (sudo/clockfloor; claude/evtdetect, never merged by design).
- **Where things stand.** The Nov 8 fps table is replaced by the accepted
  Session A baseline (pooled base1+base4): he1_05 2D 26.213 | he1_05 3D
  32.560 | he2_03 2D 27.878 | he2_03 3D 32.651 ms/f, with the two-boot
  ±0.5 agreement stated. Heavy 3D's bound-by line corrected: the old
  "game thread: ~18.5 ms of its own work" framing was refuted Nov 13
  (heavy 3D is GPU-paced). Added the era warning (absolute periods do not
  compare across the v0.5.0 sealdefer boundary) and the explicit flag
  that the v0.5.0 he1_05 3D 27.88-27.95 ms/f figure is board-only and
  unverifiable.
- **What shipped.** Kept verbatim where still true (door hitch, drain
  avoidance, gxfutex, save-load hitch). Added everything merged since
  Nov 8 from the Plan 2 ledger: frame overlap (merged, perf-neutral —
  see contradictions), sealdefer Design A (+4.82/+3.68), zfreeze Tier 2
  (+0.589 pooled), applymemo, hitindex, sqrt native, LinkList natives,
  bboxcache (**default OFF**, stated in bold), PGO session-1, zcull
  (price inconclusive, verdict still owed). gxsvclate's entry rewritten:
  settled Nov 8, no isolated period number; its old fps figures are
  pre-sealdefer and do not compare.
- **Clock lottery + floor (new section, replaces "The slow boot").** The
  open-question section becomes a closed one: census table (190 boots,
  per-project rates, pooled 46% flagged composition-dependent, CTTR's 97%
  flagged as partly a sampling-time confound), first-vs-relaunch rates,
  step/stay behaviour, hoc-clk facts (installed module is hoc-clk, not
  sys-clk; sys-clk config has no SPM section), the undecided cause, the
  floor's design in brief, and the full Session A verdict (bars 1a/1b/1c/2
  all PASS, relaunch scope, first launches not flown by maintainer
  decision) plus the release ruling: floor defaults ON (maintainer
  ruling, Dec 7), already the branch's compiled default.
- **Method.** Stock-clock gate rewritten: certification is now by the
  run's own [clocks] lines, with the first-sample-307 void rule (base2
  kept as specimen); the segment-rate proxy is retired and the draft
  notes main still lacks the printer. Added the standing caution as its
  own bullet: no per-frame/per-event stderr prints on the guest thread
  (stderr is line-buffered to SD by design; the perftimer window prints
  come from the frame worker once per 600 frames and are inside every
  flight number). Closeout now states the wholesale snapshot restore.
- **fcvtguard (new section, replaces two stale mentions).** CLOSED. The
  proof ran Nov 8 (§62) and failed (~49,600 of 2,589,904 values
  DIFFERENT in every FZ/rounding state, NaN payload band); the bare form
  failed fcvtcheck too; the re-price is ~0.1-0.7 ms/f (central 0.3-0.5),
  below the 0.5 go-bar; the Nov 8 branch must not be ported as-is and
  was not found in any local clone; revival requirements listed.
- **Ruled out.** Kept the still-true Nov 8 entries. Added the ledger's
  kill list, condensed: dirstate (-2.472 pooled) and the whole closed
  decode front (dlsplit, dlid DL cache at 0.00% state-repeat, O4),
  walkfast, regpath, Qdeep, C2/C3/C4, concat native, render scale,
  vcache, gxdedup, O1/O2/O3, sealdefer B/C5, the dmutex shape-A fix
  (mechanism confirmed, fix killed on price — kept as opposite signs),
  Dawn bypass, GPU barrier front, frame-worker join, ArrFast,
  helpercore0, MultVec, Lever B. Added the warning that analyzer
  "WAKEUP LATENCY CONFIRMED" lines are mechanical outputs, not verdicts.
- **Hold / re-price-only (new section).** C2b floaters01 (built,
  unpriced), Qdeep-32 and Regpath (re-price only, Regpath first),
  PGO session-2 (parked, the maintainer's call), Lever B L6, O5.
- **Plan 4 (new section).** Census in brief (9,031 sites, 1,040
  unresolved), the relF correction killing the mac_02 Tier 1 candidate
  (live Tier 1 count now zero), Tier 2 as the live population
  (131 sites / 25 bodies, end_evt-aware), the evt_halt detector gap,
  detector build status (claude/evtdetect, c0d842e1, flights owed), the
  promotion rule, and the save facts the flights depend on (File 2 is
  the pre-defeat Francis file; File 4 is empty; live File 1 hashes
  698c82cf, not the archived 2d50f984).
- **Invisible-default audits (new section).** Both audits CLEAR of
  sprung traps; the A1-1 fact stated plainly (hardware_concurrency()
  compiles to a constant 0 in this toolchain; the pipeline pool's 1
  worker is the ==0 fallback; hygiene override proposed, awaiting
  the maintainer's approval; no perf claim); the transcript sub-question
  recorded as settled at Session A closeout (pump never engages).
- **Next levers.** Rewritten. Old #1 (frame overlap) and #2 (fcvtguard)
  are gone — both closed. New list: Session B null arms (with the
  conversion rule and the deep-pipelining fork condition), detector
  flights, zcull's owed verdict, and the housekeeping items awaiting
  the maintainer's word.
- **Rules.** Kept, plus: [clocks] certification wording, the
  no-guest-thread-prints rule, and the standing no-pushes/merges line.

## Contradictions found in the current handoff (flagged, not silently absorbed)

1. **fcvtguard "built and waits on its own console proof"** (Ruled out)
   and **"worth an estimated 1.0-1.3 ms in 3D if its proof passes"**
   (Next levers #2). Both wrong: the proof ran Nov 8 (§62) and FAILED,
   and the 1.0-1.3 figure priced the whole helper, not the guard.
   [Mandated correction 1.]
2. **Frame overlap as Next lever #1, "prize 2.8-4.7 ms".** It merged
   Nov 9 and measured perf-neutral (~0; the wait moved to the copy
   latch); the frame-worker join itself measured 0.000/0.001 ms/f.
3. **Stock-clock gate by segment rates** ("no clock readback... a flat
   ~60 presents/s means boosted"). Superseded by the [clocks] printer
   on the floor/detector branches and the first-sample void rule. Main
   still has no printer — the draft says so rather than implying the
   gate changed everywhere.
4. **Heavy 3D "~35-36 fps with gxsvclate on (30 off)" and "bound by
   the game thread's ~18.5 ms of own work".** gxsvclate has no isolated
   period number in the ledger, those fps figures are pre-sealdefer,
   and the game-thread-bound framing was refuted Nov 13 (GPU-paced).
   The accepted baseline is 32.560/32.651 ms/f (~31 fps).
5. **Sqrt intrinsic listed under ruled-out small tweaks.** It merged
   (40476c3), as did LinkList natives (68a4785); the §80/§82 "branch
   stays unmerged" records are superseded by the merge-bundle record.
   The draft lists both as merged with ~0 gain.
6. **"The slow boot (open, roughly 1 boot in 4)".** Now measured:
   SPM 9/33 = 27% at first read, and the phenomenon is cross-project
   with per-project rates; the section's proposed census build exists
   (it is the [clocks] printer) and the floor closes the issue for SPM.
7. **Omissions by date, not error:** the Nov 8 doc predates v0.5.0, so
   sealdefer/zfreeze, dirstate, bboxcache, Plan 4 and the audits are
   absent. bboxcache in particular appears nowhere in the old doc, so
   nothing there implies it is on — the draft still states default OFF
   explicitly because other documents (design, Nov 20 handoff,
   release-notes draft) got it wrong. [Mandated corrections 2, 3, 4
   are carried in the draft: bboxcache OFF, dirstate KILLED, the
   v0.5.0 figure flagged unverifiable.]
8. **Personal name in repo content:** the current handoff's rules
   section carries a personal-name attribution in its heading, and the
   first draft kept the name in a few places (the floor ruling, parked
   items) following the source records. The standing rule (Nov 27 2026)
   is no personal names in repo content. RESOLVED Dec 7 2026: the
   maintainer ruled "scrub to role wording"; the draft is now name-free
   throughout ("the maintainer's call", "the player's own ears", rules
   headed simply "Rules"). This changelist received the same scrub
   before landing (Dec 8 2026).
   Also refreshed while scrubbing: the Session B lever no longer says
   "not yet authorized" — the build was authorized Dec 7, and the
   flight is underway in the shared console session (Dec 8).
