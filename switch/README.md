# Super Paper Mario NX: the Switch layer

This folder ports NewSuperPaperBros (WiiCompiled's translated Super Paper Mario) to the Nintendo
Switch as a homebrew NRO. The upstream tree (`wiicompiled/`, `tools/`, the launcher) stays as
upstream wrote it apart from a few small hooks listed below, so upstream merges stay cheap.

No game data ships with this project, in the repository or in the releases: a release contains
the recompiled program, and the game's files are read from your own extracted copy of the game,
which you place on the SD card yourself. If you build from source, the translator runs on your
own PC against your own disc image, and only its generated C++ is compiled here.

## At a glance

| | |
|---|---|
| **Runs on** | A modded Nintendo Switch (Atmosphère), handheld or docked, launched by title takeover |
| **You supply** | Your own USA disc of Super Paper Mario (R8PE01, revision 0), extracted to `game/` |
| **Output** | 1280x720 in both modes, for now |
| **Settings** | The game's own Options menu: hold `-` for half a second |
| **Saves, settings, caches** | `sdmc:/switch/spm-nx/UserData/`, created at runtime, yours to keep |
| **First session tip** | Run **Options > Game > Prepare graphics** once to build the shader caches ahead of play (see "Prepare graphics" below) |
| **Known open problem** | Performance in heavy 3D areas (see "Known issues and performance") |

## Status

The game boots and plays on Switch hardware, handheld and docked, and saves work. Output is
1280x720 in both modes for now. Settings live in the game's Options menu (see "Settings" below); the PC version's settings
top bar is not part of the Switch build, and neither is the PC launcher's update flow. It is
a work in progress: performance is the standing problem (see "Known issues and performance").
Guest memory runs on the flat window (phase 2 in `docs/GUEST-MEMORY-PLAN.md`): guest RAM is
mapped as one flat window the way the PC build does it, which replaced the slower
checked-access path this port started on. It is public now so others can
follow along, try it, and offer a second pair of eyes while the performance work
continues.

## Installing from a release

You need a Switch running custom firmware (a current Atmosphère; running homebrew in an emuMMC
is recommended) and your own copy of **Super Paper Mario, USA disc (R8PE01, revision 0)**. The
European disc (R8PP01) does not work with the Switch build yet.

1. Download the Switch release zip and unzip it on your computer.
2. Copy the `switch` folder from the zip to the root of the SD card, merging with the `switch`
   folder already there. You should end up with `sdmc:/switch/spm-nx/` holding `spm-nx.nro`,
   its companion files (`dsp_coef.bin`, `cacert.pem` and `wii_bootstrap/`), a `licenses/`
   folder with the license texts for everything in the package, and
   `UserData/button_icons/` with the Switch button prompt icons (see Licenses).
3. **Add your own game.** No game data ships with this port: the NRO reads the game's files
   from your own dumped disc, extracted, and it will not read a disc image directly. Your
   image can be `.iso`, `.wbfs` or `.ciso`. The easy way to extract it is Dolphin (a free
   emulator, which also opens `.rvz`, `.wia` and `.gcz` images):

   - Open Dolphin. If the game is not in its game list yet, open **Config**, go to the
     **Paths** tab and **Add** the folder your image is in.
   - Right-click **Super Paper Mario** in the game list, choose **Properties**. On the
     **Info** tab, check the game ID is R8PE01 and the revision is 0 (USA first print).
     Anything else will not work with the Switch build. Then open the **Filesystem** tab.
   - Right-click the top entry, **Disc**, choose **Extract Entire Disc...**, and pick an
     empty folder.
   - When it finishes, open the `DATA` folder inside the folder you picked, and copy
     everything in `DATA` (the `files` and `sys` folders) into `sdmc:/switch/spm-nx/game/`.

   Done right, that corner of the SD card looks like this (the release's own files from
   step 2 are already there):

   ```
   sdmc:/switch/spm-nx/
       spm-nx.nro
       dsp_coef.bin, cacert.pem, wii_bootstrap/, licenses/
       UserData/
       game/
           files/
           sys/
   ```

   The project's launcher can extract too: its `--extract` command, shown in the root
   README's "Building from source", takes the same `.iso`, `.wbfs` and `.ciso` images.
4. Put the SD card back in the Switch and launch by title takeover: hold R while starting any
   game, then run `spm-nx.nro` from the homebrew menu. Do not launch it from the album (applet
   mode): the applet does not get enough memory.
5. First launch: a startup screen appears (it says "Hold - = Options"). The card holds for a
   few seconds, then shows its prompt; **one press of A starts the game** (the port keeps
   tapping A through the logo sequence for you, and the card reads "Starting..." while it
   does). The first session builds the shader and pipeline caches as new effects appear, so
   it can hitch in places the second session does not. Nothing is wrong when that happens,
   and you can build those caches ahead of play instead: see "Prepare graphics" below.

Settings, saves and caches live in `sdmc:/switch/spm-nx/UserData/` beside the NRO (the
package seeds it with `button_icons/`; the game creates the rest on the first run). Do not
delete that folder to "clean up": your saves and the caches that make later launches fast
are in it.

**Updating:** replace the .nro file with the new one. Nothing else needs to change unless
the release notes say so.

One catch: the game never rewrites an existing
`UserData/Config.toml`, so an install that started on an older release keeps the settings it
already has (including the old PC-style defaults, if it has them) until you change them in the
settings menu. Fresh installs get the current Switch defaults.

## Playing

Player 1's controller (the handheld Joy-Cons, a paired Joy-Con pair or a Pro Controller) plays;
Super Paper Mario is single-player. The game was designed for a sideways Wii Remote, and the
mapping keeps the same jobs on the Switch buttons:

| Switch | Wii Remote |
|---|---|
| Left stick or D-pad | D-pad (move) |
| A or B | 2 (jump) |
| Y | A |
| X | 1 |
| Right stick | Pointer (Tippi) |
| R or ZR | Shake (hold), or shake the controller itself |
| + | + |
| -, L or ZL | - |
| Left stick click (L3) | Switch character |
| Right stick click (R3) | Switch Pixl |

Three of those deserve a line each:

- **Shake:** hold R or ZR. The game receives repeated shake flicks for as long as you hold the
  button, which is what charging (for example a Thunder Rage) and breaking free use.
- **Tippi's pointer:** push the right stick to raise the pointer and aim with it; press X while
  it is up to use it (the Flip / Use Tippi button, WPAD A, with the default bindings). Centre
  the stick and the pointer goes away again after a couple of seconds.
- **The stick clicks** swap without the game's menu: L3 is the character, R3 the Pixl.
  Options > Game > Stick clicks picks how. Cycle, the default, moves to the next one you
  have. Radial opens a ring of everyone selectable and the game waits while you pick with
  the same stick or the D-pad; A chooses, and B, the same click again, or a few idle
  seconds backs out. Both modes only work in a room, while you are in control: not in the
  pause menu, a cutscene or dialogue, and not while the Options menu is open. There is no
  fast-forward; faster menus and loading is still an Options > Game setting.

## Settings

Holding `-` for about half a second opens the game's Options menu (upstream's, since
v1.0.6); a short press is still the game's `-`, and opens the game's Controls screen.
No Switch button maps to HOME in this port, so held `-` is the route. It
has eight pages: Game, Display, Sound, Controls, Cheats, Mods, and this port's own
Developer and Diagnostics pages. Move with the D-pad or the left stick, switch pages with
L and R, select with B, A or Y, and back out with X (holding `-` also closes it).
Those buttons follow the Controls page bindings: select sits on Jump plus Flip, back
on Use a Pixl, and a button shared between them only backs out. The last confirm,
cancel or pause button cannot be cleared, and the Controls screen row shows all three
of its default buttons (`-`, L and ZL). The stick-click ring is the exception: A
chooses and B backs out there, fixed, whatever the remaps say. While the menu is open the game pauses and does
not receive pad input, so nothing moves behind it. Rows that do not apply on the Switch are not shown: there are no keyboard
bindings, no window size row, no open-folder rows, and no quit-to-desktop row.

- **Game** holds the port's **Prepare graphics** row, covered in its own section below, and a
  **Reset all settings** row under its System heading: behind a confirm prompt it puts every
  setting the menu owns (game, display, sound, the session cheats, controller bindings for
  every style, the Developer page's values and the Diagnostics switches) back to the
  fresh-install defaults, through the same setters the rows themselves use. Saves, mods and
  the shader cache are not settings and are not touched. Aspect and texture replacements
  apply at the next launch, exactly as they do from their own rows.
- **Controls** remaps the gamepad, and holds the vibration setting and the Touch Tippi switch (off by default: in handheld mode, drag on the touchscreen to aim Tippi, and let go to examine what she points at). Player 1's actions
  sit under Movement, Actions and System headings, as a table: one row per action,
  with a column for the first slot and a column for the second. Ten actions are shown
  (the config table has twelve; the Tilt left/right pair is not shown, because the
  main game never reads tilt, and the reset row still covers them). Left and right
  pick the slot; select starts binding it, then press the button or push the stick
  direction to bind. Pressing the button already in a slot clears that slot, and
  clearing the last slot leaves the action unbound until it is bound again or the
  table is reset. While binding, clicking the right stick cancels, and clicking the
  left stick puts that slot's built-in binding back. Changes apply immediately,
  no restart. The PC build's separate Controller rows for players 2 to 4 are not shown
  on Switch: this game is single-player, and player 1 is this list.
- **Display** groups its rows under three headings. Picture holds Resolution, Aspect ratio and
  Texture replacements (the master switch for the replacement button icons and prompt
  pictures; takes effect after a restart). Effects holds Bloom, Spinning coins (Aurora's
  animated tile patches, including spinning coins and ? blocks), and the CRT filter and
  Vignette (post effects on the finished picture, both off by default). On screen holds the
  FPS counter and Menu look. Bloom and Spinning coins were on the Developer page until
  December 2026; they save to the same keys as before, so a setting made there carries over.
- **Menu look** picks how this menu is drawn: Classic, upstream's card and the default, or
  Notebook, the port's own look, which draws the same pages as a notebook page with bookmark
  tabs, a highlighter on the chosen row and the help text on a taped note. It changes at once
  and is saved as `menu_look` (`classic` or `notebook`) under `[video]`; Reset all settings
  puts it back to Classic. Both looks name the pad buttons that select and close the menu as
  they are bound on the Controls page, so the footer stays right after a remap.
- **Sound** holds the Master, Music, Sound effects, Voices and UI
  volumes, and Mute.
- **Developer** and **Diagnostics** are this port's own two pages, added after upstream's
  six (they replaced a separate Developer shell, which has been retired). Developer holds
  Disable copy filter, Skip draws while shaders compile, Frame graph, the Audio
  mix worker toggle, a Texture dumps switch (writes every unmatched
  texture to `Cache/texture_dumps` under the name a replacement would use, for making
  new replacement pictures; takes effect after a restart),
  and a Clear shader cache row (deletes the compiled shader cache on the next launch; the
  recovery step for a cache that has gone wrong). Diagnostics holds the
  renderer's diagnostic switches, grouped under the same headings dk_diag.txt uses
  (each flip also writes all of them back to
  `UserData/dk_diag.txt`, the file the same switches are read from at boot), and Flush logs
  and Mark log rows for test runs. Some of the file's keys have no row on the page. Four of them are boot-time only: zcull, which is read once when the render queue is created (change it by editing the
  `zcull` line in dk_diag.txt), guestcore, which the thread starter reads from the
  file before the diag system exists (edit the `guestcore` line), dkserver, which
  starts the debug server below (edit the `dkserver` line), and rttlog, which logs
  the state the file select waits on when Return to Title hangs, and the state at
  the moment Return to Title is chosen (edit the `rttlog` line). Others are set from the file only: wiisuppress (the tutorial Wii Remote suppression, on by
  default), gxfutex and gxsvclate (the GX worker switches described below), and
  padrec and padreplay (the input recorder and its replay), touchlog (logs each Touch Tippi
  drag next to the game's own pointer, for `switch/scripts/touch-fit.py`), and the hit index and bounds cache switches described below. One more is abtoggle,
  which carries parameters and is covered in its own paragraph below. One of the page's rows is a display option rather than a
  check: 30 fps cap (`fps30`), under Performance, shows gameplay frames one in two
  for a locked 30 fps while the game keeps its own pace; the title screen and the
  Prepare graphics sweep are not capped. Another Performance row is a measurement
  spike rather than a way to play: GX suppression (`gxskip`) throws away every
  second gameplay frame's GX output before any of it is decoded and does not show
  that frame, while the game tick itself runs in full, so a perftimer run prices
  what a tick costs when its GX costs nothing.
  Another Performance row is a measurement probe rather than a way to play:
  Display-list cache probe (`dlprobe`) hashes every display list the game submits
  while on and, with Performance timers on, prints a [dlprobe] line each window
  saying what share of the submitted list bytes were the same list at the same
  address as last time — the share a decoded-display-list cache would serve
  instead of decoding again.
  Another Performance row is the cache that probe was measuring for: Decoded-list
  vertex cache (`vcache`) remembers what a display list decoded into (its staged
  vertices, indices, uniforms and draw commands) under a key of the list's bytes
  plus the graphics state in force, and plays it back when the same list arrives
  under the same state instead of decoding it again. Lists it cannot key safely
  (ones that change graphics state as they decode, ones over 64 KB, indexed lists
  whose vertex arrays cannot be watched for changes, and several diagnostic
  modes) are decoded as usual, and with Performance timers on a [vcache] line
  each window counts the hits, the misses and the rejects.
  Reverb off (`reverboff`, default off) is a measurement: the game's Hi reverb
  callback (about 10% of the game thread at stock) renders nothing while it is
  on, so sound is drier. It reaches the callback through the runtime's
  indirect-call override (`REGISTER_INDIRECT_CALL_OVERRIDE`, abi_bridge.h),
  which routes function-pointer calls to a wrapper without registering a
  native, so no fresh translation is needed.
  God mode (`godmode`, default off), under its own Test helpers heading, is for
  test runs: HP stays full from boot,
  like the Infinite HP cheat, but it lives in dk_diag.txt (`godmode=1`), so it
  is already on after every boot and scripted runs never drive the Cheats page.
  It is separate from the cheat, so turning either off leaves the other on.
  Another Performance row is a reserved switch rather than a way to play: AXFX
  Hi reverb native (`axfxnative`) currently does nothing. The game's
  AXFXReverbHiExp reverb callback is reached through a function table, and the
  runtime refuses to boot with a hand native registered for a table-called
  function (the first lab build crashed on exactly that), so serving it needs
  a different mechanism; the effect's state layout has not been derived yet
  either. The switch stays so the Diagnostics page's key set does not churn
  when the real work lands.
  Another Performance row is an experiment rather than a way to play: GX setter
  dedup (`gxdedup`) skips re-sending vertex state values the graphics state
  already holds (never while a display list is being recorded, where every call
  is list content), and with Performance timers on the log's [gxdedup] lines
  count how many setter calls that spared.
  Another Performance row is the mode the spike priced: double-step (`dstep`)
  runs two game ticks per picture shown — the first sunk through the same
  discard path, the second rendered — so the game advances at up to twice the
  shown rate in heavy areas, with input read again on the second tick; a
  perftimer run's `[dstep]` line reports the tick rate and game speed it
  reached. If `gxskip` is on at the same time, the spike wins and `dstep`
  does nothing, and `fps30`'s divider stands down while `dstep` is on.
  Another Performance row is an experiment rather than a way to play: DCFlush
  drain coalescing (`dflushcoal`) skips the GX worker drain of a `DCFlushRange`
  call when an earlier flush in the same frame has already drained and no GX
  calls have been recorded since — the first flush of a frame always drains,
  and any recorded call re-arms the next flush. The drain it skips is the
  heaviest single wait in heavy 2D scenes (about 15.5 of 18.4 ms of worker wait
  a frame in the November 4 lab run), and with Performance timers on the
  `[gxworker]` block counts the drains skipped, so the same scene with the
  switch off and on prices it.
  A second experiment on the same wait, DCFlush without waiting (`dcnosync`),
  goes further: a data-cache op whose range is not a screen copy marks the
  texture, TLUT and display-list caches over it dirty right away on the game
  thread and does not drain at all. Only a range over a remembered `GXCopyTex`
  destination (doors, the 3D flip, character switches) still drains, because
  that path calls into Aurora, which the worker owns while records are pending.
  On by default since the November 7 stock A/B (he2_03 +16%, he1_05 +11%,
  with 3D flips, doors and map changes checked on hardware); `dcnosync=0` in
  dk_diag.txt turns it off. With Performance timers on the `[gxworker]` block counts the ops
  that skipped the wait and the ones over screen copies that still drained.
  A third, queue texture invalidates (`invtexq`), records `GXInvalidateTexAll`
  for the worker like any other queued setter instead of draining for it: its
  body is a single command in the FIFO, so the replay keeps it in order. On by
  default since the November 7 stock A/B (+3.9% in he2_03, +2.7% in he1_05 on
  top of `dcnosync`); `invtexq=0` turns it off. With
  Performance timers on, the `[gxworker]` block also reports how many ms a
  frame the worker spent replaying records, whatever switches are on.
  A fourth, controller read without waiting (`kpadnosync`, default off), lets
  `KPADRead`, a non-GX native and the last drain left in a frame once the
  others are on, run without waiting for the worker; the wait moves to the
  next real sync point. It covers the per-frame WPAD/WUD status reads too,
  since with `KPADRead` alone the wait moved to `WPADIsDpdEnabled`.
  Since the wait only moved each time, a fifth, non-graphics calls without
  waiting (`natnosync`, on by default), relaxes the whole class: every native
  outside the GX layer (judged by the file that registers it and by its
  address being outside the SDK's GX and VI libraries) runs without waiting,
  so the wait lands on the next GX sync point. With Performance timers on,
  the `[gxworker]` block counts the natives that skipped a wait. It includes
  the `kpadnosync` reads. In the November 7 stock A/B it took he2_03 from
  27.8 to 36.3 fps and he1_05 from 29.0 to 36.7: the worker's replay now
  overlaps the game's own work, and the only wait left is `GXCopyDisp`
  (0.4 to 2 ms). On by default since Brandon's play pass the same day;
  `natnosync=0` turns it off.
  The GX worker short poll (`gxspin`, on by default) has the caught-up worker
  poll for about 1 ms, yielding, before it sleeps, so the publishes that
  arrive while the game draws are not each a kernel wake. The game thread
  wakes a sleeping worker without taking the mutex; the worker's sleep is a
  1 ms bounded wait, so a wake that slips past costs at most that.
  The late service switch (`gxsvclate`, on by default, file only) changes what a
  drain does while it waits for the worker: the guest timing service (VI
  retraces, alarms, audio) runs only once the wait passes 4 ms instead of at
  every 1 ms timeout, so a frame is not pushed a whole retrace later by a
  retrace the service processed in between. On by default since the November 8
  stock-clock A/B: heavy 3D rose from about 30 to about 36 fps in he1_05 and
  he2_03, it was judged smoother in play, and audio stayed clean. `gxsvclate=0`
  in dk_diag.txt turns it off.
  The futex wake (`gxfutex`, off by default, file only) has the worker sleep on
  Horizon's address arbiter instead of a condition variable, so a publish can
  never lose its wake (a lost one costs the frame up to 1 ms). It does remove
  the lost wakes and measures frame-time neutral, so it stays a switch.
  The hit index (`hitindex`, on by default, file only) answers the game's hit-object
  name lookups from a persistent index instead of scanning the whole table on every
  call. The index tracks every write that can change the table, and it was proven
  against the original scan in shadow mode (471,878 comparisons, no wrong answers)
  before it was switched on. `hitindex=0` in dk_diag.txt brings the scan back;
  `hitindexshadow=1` runs the proof mode instead, where the scan always runs and
  the two answers are compared.
  The bounds cache (`bboxcache`, off by default, file only) is an experiment of the
  same shape for collision bounds checks: it remembers a collision object's combined
  bounds instead of re-walking its shapes on every check. It removed real work but
  measured no change in frame rate, so it stays off unless you turn it on;
  `bboxshadow=1` is its proof mode.
  One more switch has no row at all, and is a measuring instrument rather than a way
  to play: automatic A/B (`abtoggle=<switch>` in dk_diag.txt, or
  `abtoggle=<switch>:<windows>`) flips the named switch on and off by itself at the
  end of every Performance timers window (every <windows> windows, if a count is
  given), through the same path a manual flip takes, and closes each window with an
  `[abtoggle]` log line naming the state that window ran under. A dwell at one spot
  then measures both states of an experiment interleaved — the same spot, the same
  minutes — where a manual flip lands mid-window and mixes both states into that
  window's numbers. It is the one key whose value carries parameters, so it has no
  Diagnostics row: the page writes its own switches back as bare on/off lines, which
  would destroy them (the page's writer leaves lines it does not own untouched, so
  the line itself survives menu flips). Edit the `abtoggle` line in the file
  instead; it needs Performance timers on, because with no windows closing there is
  nothing to flip at.
  The Touch Tippi calibration scales are the same shape again: `touchxscale=<n>` and
  `touchyscale=<n>` each carry a per-mille integer (100-1500), the pre-divide the
  touch feed applies to Tippi's pointer position on that axis to cancel the game's
  own pointer conversion gain. They are not switches either, so they have no
  Diagnostics row; edit the lines in the file. The compiled-in defaults are the
  current calibration (575 for X, fitted on hardware; 525 for Y, still provisional),
  so a file with neither line runs it as-is, and a line whose value is not a plain
  integer in range is logged and ignored, keeping the value already held. Their
  companion switch `touchtrace=1` does have a row: it logs a `[touchtrace]` line at
  every touch-down, every 30th drag sample and the release, which is how the scales
  were fitted.
  All of the page's switches start off except the GX decode thread (cpthread, on core 1)
  and the GX worker thread (gxthread), which are on unless turned off there; zcull also
  starts on. The message-string memo (`pmsmemo`) is on by default too: it makes the
  patcher that rewrites the game's instruction lines for the controller check each
  already-patched line at the address it remembers, and only re-search the lines whose
  check fails, instead of sweeping all of MEM1 for every line on every area change. That
  sweep was the ~600 ms frame on every door. The wording patched is identical either way,
  `pmsmemo=0` brings the old patcher back, and the `[pmsmemo]` log line counts the checks,
  the fallbacks and the searches still run.
  Three of them are the
  experimental GX call-record switches, best left as they are for play:

  | Switch | What it does |
  |---|---|
  | `gxworker` | Records the game's GX calls and replays each one straight away. The picture should not change. |
  | `gxdefer` | As gxworker, but the records wait for the next sync point instead of replaying at once. |
  | `gxthread` | As gxdefer, but the records replay on their own thread on core 2. Experimental. |

  Diagnostics can hurt performance or distort the picture; they are for bug reports, not
  for play. If anything draws wrong with one of the GX switches on, turn it off and say
  which one in the bug report.
- **Debug server** (dev builds only): with `dkserver=1` in `UserData/dk_diag.txt` the
  game listens on TCP port 6543, a plain-text line protocol shared with the other ports
  in this family (`help` lists the commands). It streams the log as it is written, reads
  and flips the dk_diag switches (`diag`, `diag set`), flushes and marks the log, warps
  (`warp <map>`), says where the game is (`info`, `place`), moves files under
  `switch/spm-nx` (`get`, `put`, `ls`, `rm`, `mkdir`) and presses buttons as if from the
  controller (`press`, `hold`, `stick`). It is off by default and stays off unless that
  line is in the file; nothing about it runs, not even a socket. There is no password:
  anyone on the local network who can reach the port can do all of the above, so turn it
  on only for your own test runs. `shot`, `peek`, `poke`, `quit` and `reload` answer
  that they are not in this build yet.

Fresh installs start at Resolution 1.5x (a 1280x720 render, the screen's native size in
handheld), Aspect 16:9 and frame interpolation off; the output itself is a fixed 60 Hz,
there is no frame rate setting on Switch. If you upgraded from an older release and the
menu shows 2.25x and cinematic aspect, that is your old config file being kept, as
promised above: set Resolution and Aspect here once and it stays.

## Prepare graphics

> [!NOTE]
> **New, and still being tested.** Prepare graphics shipped recently and its first full
> runs are still being evaluated. It is optional, nothing about normal play depends on
> it, and the caution under "Before you run it" below is worth the minute it takes.

A new install ships with no shader or pipeline cache (see
[`PROVENANCE.md`](../PROVENANCE.md): the old seed was removed on purpose), so every effect
compiles the first time it appears, and that first appearance can stutter. **Prepare
graphics** does that compiling ahead of play, on your own console, from your own copy of
the game:

1. Load a save and open **Options > Game > Prepare graphics** (hold `-`).
   The title screen also points at the row, once, on an install that has never run it.
2. The port copies your save folder to `UserData/PrepareGraphics/save` first. The sweep
   itself never saves, and the copy is put back when it ends.
3. It then visits every room in the game (426 of them), one warp at a time, and waits in
   each room until the shader pipeline queue has drained: 2 seconds for the room to draw,
   then a second of quiet queue. It then flips Mario to 3D with the same press a player
   flips with, and waits for the queue to drain again (up to 5 more seconds), because the
   flipped view draws through pipelines the 2D view never touches. A room that will not
   flip, because Mario does not have control or another character is out, is logged and
   simply goes on in 2D. Mario's HP is kept full while it runs, and the console is kept
   awake.
4. Everything compiled lands in the caches already kept in `UserData/`, so the next
   launches prewarm it and the effects are ready when you meet them in play.

**Time and stopping.** Expect roughly 45 minutes to an hour, once. The card on screen
shows the room, how many are done, and an estimate of the minutes left once the pace is
known. To stop, **hold B for a second or so**: progress is kept in
`UserData/PrepareGraphics/state.txt`, and the row reads "Continue" next time, picking up
from the next room. A room that will not load is skipped; if warps stop being taken, the
sweep stops and carries on from the next room on a later run.

**Before you run it.** Back up your save first: copy the `UserData` folder (or at least
its save data) somewhere off the card. The sweep is built to leave your save exactly as
it found it, but it is new code walking every room in the game, and a backup turns any
surprise into a non-event. Keep the console charged or docked, too: it stays awake for
the whole run.

## Known issues and performance

- **Button icons.** Not every button prompt has a replacement picture yet, so some prompts
  still show the original icons.
- **The tutorial Wii Remote.** The floating Wii Remote the game shows while teaching
  pointing (the Shooting Star tutorial, the arcade how-to) is still the game's own model:
  no route that hides it without also hiding things it should not is in the current
  build, so it stays visible for now. The game's own instruction line already reads
  "Aim with the right stick!".
- **Stale marker files after an update.** If the Shooting Star aiming cursor is missing,
  check for `UserData/button_icons/nintendo/marker7` on the card and delete that folder
  (see the Updating note above); it is left over from an older build, not part of this one.
- **The pointer during flips.** The Wii Remote pointer (Tippi) is blocked out during the
  flip transition between 2D and 3D; it comes back once the flip finishes.
- **Performance.** The port is CPU-bound on the guest side: the translated game code, not the
  renderer, sets the frame rate, and the game steps its physics once per frame, so a
  lower frame rate is a slower game, not just a less smooth one. Set expectations by
  area, not by a single number: light areas run at full speed at stock clocks, heavy
  2D areas run below full speed, and the heavy 3D side is much slower, so keep
  expectations low there for now. Overclocking is the single biggest lever if you
  want more speed. One load-time problem is gone in this release: earlier builds
  froze for several seconds just after a save loaded; that is fixed, and the hunt
  for it is written up in [`docs/PERF-HANDOFF.md`](docs/PERF-HANDOFF.md).
- **First launch after installing** builds the shader and pipeline caches and can hitch (see
  step 5 of the install). Warm launches are fast. The caches live in `UserData/`; deleting
  that folder brings the slow first launch back, along with deleting your saves. To build
  the caches ahead of play instead, run **Prepare graphics** once (see its section above).
- **Docked output** is 1280x720, the same as handheld, for now.

## Building from source

Building takes two stages: translate the game on a Windows PC, then compile the translation for
the Switch in WSL or Linux. Only the USA disc works: **Super Paper Mario (R8PE01, revision 0)**.
The European disc (R8PP01) can be translated for the PC build, but there is no PAL path into
the NRO.

**Stage 1: prepare and translate (Windows).** You need Python 3 and a .NET 8 runtime (a `dotnet`
on your PATH; the translation step stops without one). From the repository root:

```powershell
powershell -ExecutionPolicy Bypass -File tools\build-launcher.ps1
# Extract your disc image to Disc\DATA (the translation reads the game's code from it):
& "launcher\publish\New Super Paper Bros.exe" --extract "C:\path\to\Super Paper Mario.wbfs" Disc\DATA
# The translation inputs, in game\: the disc's main.dol and relF.bin pre-linked at its boot address:
copy Disc\DATA\sys\main.dol game\main.dol
python wiicompiled\projects\spm\tools\prelink_spm_rel.py Disc\DATA\files\rel\relF.bin game\spm_linked.rel game\spm_rel_layout.json
powershell -ExecutionPolicy Bypass -File tools\build-spm.ps1
```

**A note on `main.dol`.** The `main.dol` you copy in must carry two code patches from the
"SPM High Definition Audio" mod (by Toadette Hack Fan and PaperToadette, with game patches by
JohnP55). `wiicompiled/projects/spm/recomp.yml` (project `spm-r8pe01`) pins the SHA-256 of the
patched DOL, and the translator accepts only that file: a clean dump's unpatched `main.dol`
does not match the pin. The mod's canonical listing is the Super Paper Mario page of the
Dolphin Emulator Wiki, under Enhancements ("HD Audio Mod"). Get the mod there and follow the
mod's own instructions to apply its patches before the copy step above.

`build-spm.ps1` translates roughly 28,000 functions. It uses one job per CPU core by default and
is the slow step of the whole build. The PC executables it also produces are not used by the
Switch build; only `wiicompiled\generated\` carries over.

**Stage 2: compile for the Switch (WSL or Linux, with podman or docker).**

```
bash switch/scripts/build-switch.sh --audit    # runtime only, quick, no game needed
bash switch/scripts/build-switch.sh            # the NRO: ~/spm-switch/build/spm-nx.nro
```

The build compiles 6 jobs in parallel by default, and each translated shard needs roughly 1 GB
of RAM while it compiles, so allow about 6 GB free (pass `--jobs N` to lower that on a smaller
machine), plus a few GB of disk for the copied sources and build output under `~/spm-switch`.

**Profile-guided optimization (optional).** Two further variants train the compiler with
counters recorded on a real Switch, then build with them:

```
bash switch/scripts/build-switch.sh --variant pgo       # capture build: counts as it plays
bash switch/scripts/build-switch.sh --variant pgo-use   # normal-speed build using the counts
```

Build the capture variant, play a representative session with it (its frame rates mean
nothing and are never quoted; it writes its counters to `UserData/pgo/` on the card every
five minutes and once more on exit), then copy the last `spm-*.profraw` of the session into
the `pgo/` folder at the repository root, beside the `manifest.txt` the capture build wrote
there. The `pgo-use` build merges the raw profiles, checks the manifest (a profile trained
for another region, another compiler, or without the runtime half is refused), builds with
the profile, and afterwards counts how many of the profile's functions still match the
tree: if too much has drifted since training, the build fails instead of quietly shipping
a half-profiled binary, and the fix is to train again. Profiles are iterative: re-train
whenever the translated game or the hot runtime code changes, and build `pgo-use` from the
same tree you trained on whenever you can.

After a full build the script also stages the SD card layout for you: under WSL it lands in the
Windows profile's `Switch Ports\SPM\spm-nx-sd\switch\spm-nx\` (the NRO plus `dsp_coef.bin`,
`cacert.pem`, `wii_bootstrap/`, a `licenses/` folder and `UserData/button_icons/`). Copy
that staging `switch` folder over the SD card's, **merging**: do not delete the card's
`spm-nx` folder first, because its `UserData/` (saves, settings, caches) and `game/` are
not in the staging folder and a replace wipes them. For a dev build where only the code
changed, copying just `spm-nx.nro` over is enough (plus `UserData/button_icons/` when the
icons changed). (`--out DIR` chooses the staging folder, `--out none` skips
it; without staging, copy those files from `~/spm-switch/build/` to `sdmc:/switch/spm-nx/` by
hand.) Put your extracted disc (`Disc\DATA`, the folder with `files` and `sys`) in
`sdmc:/switch/spm-nx/game/`. Launch it with title takeover (hold R while starting a game), not
from the album: the applet doesn't get enough memory. Logs land in
`sdmc:/switch/spm-nx/UserData/Logs/`.

The package ships no prebuilt shader or pipeline cache. On the first run the port builds both
as new effects appear, so the first session can stutter in places; the caches it builds are
kept in `UserData/` on the SD card and reused, so later runs do not repeat it. The
**Prepare graphics** row (Options > Game) builds them ahead of play instead, on the
player's own console; see its section above.

## Troubleshooting

- **It exits straight back to the homebrew menu, or shows a black screen.** Launch with title
  takeover (hold R while starting a game), not from the album, and check that the extracted disc
  is in `sdmc:/switch/spm-nx/game/` (that folder itself contains `files` and `sys`).
- **Reporting a bug.** Attach `UserData/Logs/stderr.log` from the SD card; it is written fresh
  every run, and the run before it is kept as `UserData/Logs/stderr.prev.log` (capped at 16 MiB,
  head and tail kept), so if you launched the game again after the problem, attach that one too.
  If the game crashed, also attach `UserData/Logs/crash.txt`, which holds the crash handler's
  register dump and backtrace.
- **Graphics glitches after an update.** Delete `UserData/dksh_cache.bin` to force every shader
  to recompile on the next run. Shaders that fail to compile are dumped to
  `UserData/Logs/shaderfail_*`; attach those to a graphics bug report.
- **Starting over.** Saves, settings and caches all live in `UserData/` beside the NRO. Deleting
  that folder resets all of them, saves included, and the next launch is a slow first launch
  again while the caches rebuild. Treat it as a last resort, not a cleanup step.

## Layout

```
cmake/SpmSwitch.cmake        the Switch half of the runtime's CMake (hooks called from runtime/CMakeLists.txt)
cmake/clang-launcher.sh      compiles with clang against devkitA64's newlib/libstdc++ (WiiCompiled needs Clang)
include/                     Horizon stand-ins for POSIX headers newlib lacks (sys/mman.h, sys/un.h, ifaddrs.h),
                             a Crypto++ OS RNG, the mbed TLS config, and spm_switch_compat.h (force-included)
runtime/                     guest memory for Horizon, mmap/mprotect over svcSetMemoryPermission,
                             mbed TLS entropy/clock/recv, getifaddrs stub
source/spm_switch_init.cpp   libnx startup: SD folders, stderr log, sockets, crash dump
sdl3_shim/                   SDL 3 implemented on libnx (sdl3_shim/PATCHES.md)
dawn/                        SwitchWaker's Dawn recipe and Horizon patches
aurora/                      Horizon shims for Aurora: the ImGui SDL backends and the sqlite journal
deko/                        the WebGPU-to-deko3d interposer that draws Aurora's frames (see "Graphics")
deko3d/, uam/                vendored: the GPU API itself, and the GLSL-to-DKSH shader compiler
licenses/                    license texts for the code adapted from SwitchWaker (THIRD_PARTY.md)
scripts/                     build container, build-switch.sh, symbolize.sh (names the code offsets in a
                             crash log) and profile-report.py (names and ranks a guest profiler capture)
tests/                       host-side tests for the Horizon pieces
docs/GUEST-MEMORY-PLAN.md    how guest RAM works on Horizon, phase 1 and phase 2
```

## How the port works

**Compilers.** WiiCompiled only supports Clang, but libnx's link specs belong to devkitA64's GCC. So
GCC stays CMake's compiler and drives the link, and `clang-launcher.sh` swaps clang in for each
compile, pointed at devkitA64's own newlib and libstdc++ headers with `-mcpu=cortex-a57` and
`-femulated-tls`. Both compilers produce AArch64 ELF objects against the same headers, so they link
together. Dawn and the SDL shim compile with GCC, which is how SwitchWaker proved them.

**Missing POSIX.** Horizon has no signals and no `mmap`. The runtime only needs anonymous memory
from `mmap` (an aligned heap block works), `mprotect` maps onto `svcSetMemoryPermission`, and
`sigsetjmp` maps onto `setjmp` because nothing here has signal masks to save. The POSIX fault
handler is compiled out: Horizon reports faults through libnx's exception handler instead, which
`spm_switch_init.cpp` uses to write a register dump.

**Guest memory.** On the PC every guest load is one add and a byte swap into a 4 GiB window, with
page protection catching the odd cases. The Switch build does the same now (phase 2): guest RAM
sits in heap blocks remapped as code memory and mirrored into a flat window with the Horizon
SVCs, so a flat read is one load and a byte swap. It started (phase 1) on the runtime's checked
access path, plain heap blocks with the checks done in software: slower, with no kernel
dependencies, and still the mode to reach for when a memory bug needs chasing. Details:
`docs/GUEST-MEMORY-PLAN.md`.

**Graphics.** Aurora records each frame against Dawn's Null device, exactly as on the other
surfaceless builds; what differs on the Switch is that the frames are drawn. `deko/` is a link-time
interposer: the linker's `--wrap=wgpuXxx` (the list lives in `cmake/SpmSwitch.cmake`, generated
from the `__wrap_` definitions) routes Aurora's WebGPU calls to `deko/wgpu_objects.cpp` and
`deko/wgpu_encode.cpp`. Each wrapper lets Dawn's Null device see the call where it needs to, and
keeps a deko3d "shadow" of the object in step; command encoders are recorded as op lists and
replayed onto the real GPU at `QueueSubmit`. Tint turns Aurora's WGSL shaders into GLSL, uam
compiles the GLSL to DKSH, and deko3d draws; compiled shaders are cached on the SD card
(`UserData/dksh_cache.bin`), and shaders that fail are dumped to `UserData/Logs/shaderfail_*` for
diagnosis. At present time Aurora hands its finished frame to `aurora_switch_dk_present`, which
blits it to the deko3d swapchain (1280x720, also when docked, for now); MSAA is ignored and resolves
become copies, which Aurora's msaa=1 does not notice.

An earlier plan wrote a new encoder against WiiCompiled's own frame recording (`SealedFrame`), the
way SwitchWaker's backend hooks upstream Aurora's `FramePacket` layer, which WiiCompiled's Aurora
doesn't have. The interposer replaced it: it sits below Aurora entirely, so upstream Aurora changes
cannot break it, and nothing of Aurora's 13.6k lines of local changes had to move.

The renderer's own status, conventions and known limitations live in `deko/HANDOFF.md`, including
its diagnostic switches: a `dk_diag.txt` in `UserData` can force pieces of the replay off or read
state back (the presented picture, the most-sampled textures) to files in `UserData/Logs`. With no
such file the build behaves normally.

## Upstream hooks

Each is a few lines, guarded by `__SWITCH__` or `MKW_PLATFORM_SWITCH`:

- `runtime/CMakeLists.txt`: recognise the Switch toolchain and include `cmake/SpmSwitch.cmake`; the
  Clang-only check accepts it (clang runs through the launcher); calls to the `spm_switch_*` hooks.
- `runtime/cmake/PublicProducts.cmake`: `-mcpu=cortex-a57` as the baseline arch flag.
- `runtime/include/guest_flat_memory.h`: the flat base for Horizon.
- `runtime/include/memory_access.h`: `FlatWriteRam*` honor checked access (phase 1 needs it).
- `runtime/include/runtime_config.h`: graphics API `auto`; executable and data directories as on Apple/Android;
  `sdmc:/` paths count as absolute.
- `runtime/src/settings_overlay.cpp`: on Switch the PC top bar is never drawn (its DrawTopBar
  seam is inert there), F10 and Escape toggle the Options menu, hold-Minus opens it too, and
  the guest input block and status window offsets follow the Options menu's visibility. The
  Options menu also gains this port's Developer and Diagnostics pages on Switch. A handful of rows do not apply on the Switch and are not
  shown (keyboard bindings, the window row, open-folder rows, quit-to-desktop); the updater
  is an inert stub (`switch/runtime/updater_horizon.cpp`), so its rows hide themselves.
- `runtime/src/kpad.cpp`: one call routes guest pad input through the overlay's menu gate
  while a menu is open, at the same place upstream put it.
- `runtime/src/mod_runtime.cpp`: the native code-mod loader is compiled out on Switch; data
  mods, Gecko codes and Riivolution patches still load.
- `runtime/src/game_folder.cpp`: the game is the `game` folder beside the NRO (no folder picker).
- `runtime/src/main.cpp`: graphics backend list; no POSIX fault handler.
- `aurora-main/lib/webgpu/gpu.{hpp,cpp}`, `aurora-main/lib/aurora.cpp`: surfaceless on the Null device (`kSurfaceless`):
  no WebGPU surface or SDL renderer. On `__SWITCH__`, `gpu.cpp` starts the deko3d renderer right
  after the device queue exists (and stops it first in `shutdown()`), and `aurora.cpp` hands each
  presented frame to it instead of dropping the image.
- `aurora-main/lib/sqlite_utils.hpp` (`CachePragmas`): the GPU caches use a PERSIST journal with no
  syncs, as SwitchWaker does, since WAL is compiled out.
- `runtime/src/host_context.cpp`: the AArch64 context switch Android uses.
- `runtime/src/platform/host_platform.cpp`: runtime and data folders from the environment, as on Android.

## Licenses

The fork is GPLv3 like upstream. Code taken from SwitchWaker stays MIT and Dawn's patches stay
BSD-3-Clause. The `deko/` interposer is MPL-2.0 (text in `licenses/MPL-2.0.txt`), as is the
Mozilla CA bundle (`cacert.pem`) the runtime's HTTPS uses. `THIRD_PARTY.md` lists each file and
its origin. An earlier Developer shell in `menu/`, its framework (window, scrolling page,
gamepad navigation, widget helpers and style) adapted from SwitchWakerHD's settings overlay
by [centollOS](https://github.com/centollOS/SwitchWakerHD), which builds on the
ZeldaWWHDRecomp overlay, has been retired: its rows moved into the Options menu's Developer
and Diagnostics pages, and the framework code no longer ships in this tree.

The button prompt icons staged into `UserData/button_icons/` are "Input Prompts" by
[Kenney](https://kenney.nl), CC0, generated at build time from the SVGs vendored in
`tools/button-art/`; the CC0 text travels with them as `UserData/button_icons/Kenney-License.txt`.
Only the files drawn from that CC0 art alone ship, plus fully transparent marker files: the
game reports when a marker texture is drawn, which is how the replacement Controls panel knows
the game's own controls screen is up, and the panel then draws the controller and its labels
itself, with the buttons from the mapping table above. The
prompt pictures that can be drawn from scratch do ship: the small button glyphs inside text
boxes and the shake prompt's icon show Switch buttons in the package. The bigger prompt
pictures split in two at runtime: the round button pictures in signs and tutorials and the
3D buttons' faces are composited by the port itself, drawing the Switch glyph over the
game's own texture when it appears, so those show Switch buttons with no texture pack at
all. The Use Tippi picture is the exception: it is only covered by compositing the glyphs
into the HD texture pack's redrawn game textures, and those composited results are never
staged, so without the pack that one picture stays Wii in the package. The full
set (every prompt picture replaced) stays a do-it-yourself drop-in: run
`tools/make-button-icons.py` against your own copy of the HD pack and copy the resulting
`button_icons/` into `UserData/`.

For the project's position on Nintendo's trademarks and copyrighted material, see the Legal notice
in the root [`README.md`](../README.md).
