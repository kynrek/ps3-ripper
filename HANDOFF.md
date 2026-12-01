# Handoff: PS3 Ripper

You're picking up a PS3 homebrew app (PSL1GHT, C). It rips discs on a CFW PS3
(4.93 CEX, Cobra 8.5, webMAN MOD 1.47.50) and always saves a local copy,
optionally streaming to a server (r720, 192.168.1.9:9999). All work happens in
WSL Ubuntu on the Windows host "Gaming3080", in the one directory below. There
is nothing to move or merge: this is the whole project.

## Locations

- **Project:** `/home/kynrek/projects/ps3-ripper/` (this directory).
- **SDK** (use this one): `/home/kynrek/ps3dev/psl1ght`. The `./psl1ght/` folder
  inside the project is only a source checkout with no libs; don't build against it.
- **Backups:** `~/projects/ps3-ripper-backup-*.tar.gz` / `.zip`. The newest,
  `ps3-ripper-backup-20261201-handoff.tar.gz`, is the state at this handoff.
- **Review copy and full findings:** `~/projects/ps3-ripper-review/REVIEW.md`.
- **Stray AES/SPU experiments, not part of the build:** `~/src/`, `~/tests/`.
  They are placeholders and **do not implement AES** (see `REVIEW.md`).

## Read first, in this order

1. This file.
2. `updates.md`, top to bottom. It is the running log: every "Round" and every
   "Hardware run" says what changed, why, how it was checked, and what is open.
3. `DESIGN.md`: the original intent (the network layer is raw TCP now, not NFS/SMB).

---

## Hard-won root causes — do NOT re-break these

Two problems ate most of the hardware time. Both are fixed. Both look fine in
the RPCS3 emulator, so the emulator will **not** catch a regression. If you
touch `src/screen.c`, the Makefile's signing/packaging, or the launch method,
re-read this section first.

### 1. Why the app was "crashing" (runs 1-4: it never reached `main()`)

- **Symptom:** launched over the network with PS3LOAD, the console sat on a
  black screen, the PS button did nothing, and a hard power-off was needed.
  `/dev_hdd0/tmp/ps3ripper_boot.txt` (written as the very first line of `main()`)
  never appeared, so the process never got to `main()` at all.
- **Root cause:** it was **not our code**. PS3LOAD launches a `make_self`-signed
  `.self` with `sysProcessExitSpawn2`, and that fails on this firmware. The proof:
  an unmodified SDK sample (`msgdialog.self`), built and launched the same way,
  failed identically (run 4).
- **Fix:** package the app as a **`.pkg`** (NPDRM `EBOOT.BIN`, signed the same
  way as the working `ps3load.pkg`) and install/launch it from the XMB, or
  replace an installed app's `EBOOT.BIN` over FTP. From run 5 on, `main()` runs
  every time. `make probe-pkg` and the test loop (below) already do this.
- **Lesson:** don't go back to `PS3LOAD=tcp:... ps3load ...self` for launching on
  this console. Use a pkg. `.self` over PS3LOAD is a dead end here.

### 2. Why the screen was black (runs 5-8), and the related hang

Two separate bugs, both in `src/screen.c`, both invisible in RPCS3:

- **The hang (run 5):** after drawing the result, the next `screen_update()`
  waited for the previous flip to finish (`gcmGetFlipStatus() == 0`). On this
  480i RGB-SCART console that flip never completes, so the program hung forever
  **and** the screen stayed black. Fixed by a **500 ms flip-wait timeout**: the
  program stops waiting, keeps going, and exits cleanly (run 6 ran start to
  finish with no reboot).
- **The black screen itself (run 8, the real fix):** `screen.c` called
  **`rsxSetSurface()` on every flip** (copied from the ps3load sample's
  `rsxutil.c`). On real hardware that **stalls the RSX**, so the second flip
  never completes — black screen. RPCS3 doesn't model the stall, which is why
  every build looked fine in the emulator and why the stock `videoTest` sample
  (which never sets a surface) worked on the TV. **The per-flip `rsxSetSurface`
  is removed.** We only ever draw with the CPU, so no render target is needed.
  After this, the user's photo of the Trinitron showed the blue screen with all
  the text. Confirmed working.
- **Overscan:** the CRT hides the edges, so margins are 12.5% left/right and 7%
  top/bottom (`u32 mx = width / 8, my = height * 7 / 100;`). ~67 columns at 720x480.
- **Lesson:** never reintroduce a per-flip `rsxSetSurface`/`set_render_target`.
  Keep the flip-wait timeout. Test display changes **on the console**, not only
  in RPCS3 — the emulator completes flips that real hardware does not.

---

## Build and test (on the PC)

```
cd /home/kynrek/projects/ps3-ripper
make            # ps3_ripper.elf: must stay at ZERO warnings (-Wall -Wextra)
make self       # ps3_ripper.self + .fake.self
make probe-pkg  # ps3_probe.pkg: the probe app, installed/launched as a pkg
make test       # host unit test of ring buffer + local store (gcc, -DOSAL_POSIX)
```

ThreadSanitizer stress test after any change to `pipeline.c` or `osal.h`:

```
gcc -g -O1 -fsanitize=thread -DOSAL_POSIX -Iinclude src/pipeline.c src/local_store.c tests/pipeline_host_test.c -lpthread -o /tmp/pl_tsan
for i in $(seq 30); do /tmp/pl_tsan >/tmp/t.log 2>&1 || echo FAIL; grep -q "WARNING: ThreadSanitizer" /tmp/t.log && echo RACE; done
```

## Autonomous hardware test loop

`scripts/ps3_test_loop.sh [timeout]` runs one full hardware test with nobody at
the console: it builds the probe with a unique tag, replaces our installed app's
`EBOOT.BIN` over FTP (`/dev_hdd0/game/PS3RPROBE/USRDIR`), launches it via
webMAN's `/play.ps3?PS3RPROBE`, waits for it to finish, prints this run's boot
checkpoints and `ripper.log`, and returns the console to the XMB. ~75 s a cycle.

Safety built in: it launches **only** when `/cpursx.ps3` shows `(XMB)` (never
over a running game), exits to the XMB if a run hangs, and **never reboots**.
The status page contains console IDs (PSID/IDPS) — it is only grepped, never saved.

Run it with: `wsl -- bash /home/kynrek/projects/ps3-ripper/scripts/ps3_test_loop.sh 240`

## Disc access: current state

`disc_reader.c` implements the raw backend (`include/disc_reader.h`:
`disc_open`/`disc_read_sectors`/`disc_close`; `bd:` = raw lv2 storage, PS3 only).
On hardware (runs 9-13) these **work**: `sys_storage_get_device_info` (609),
`sys_storage_open` (600), and ATAPI status commands via `sys_storage_execute_
device_command` (616) — TEST UNIT READY, INQUIRY, READ CAPACITY, REQUEST SENSE,
GET_DEVICE_TYPE (604, read-only). The drive reports itself as
`SONY PS-SYSTEM 306R`.

**What is not done:** actual sector reads are untested on readable media. Every
test so far used a **Blu-ray movie disc** (device type `0x40`), and the console
refuses all data reads on those (`sys_storage_read` returns ENXIO `0x8001002f`;
ATAPI READ(10)/READ(12) return -1 before reaching the drive). That is specific
to movie discs and is **left out for now** per the project owner. The reader is
ready for the next test on a **PS3 game disc** and a **DVD / burned data disc**:
just put one in and rerun the test loop. If 602 or the ATAPI read works there,
`bd_read` already uses whichever succeeds (`use_602`).

### Storage syscall safety (unchanged, important)

Only ever call **read/info** storage syscalls: open (600), close (601), read
(602), get_device_info (609), execute_device_command (616) for the **read-only
ATAPI opcode allowlist** in `atapi_send()`, and send_device_command (604) **only**
through `lv2_storage_get_device_type()` (the fixed read-only GET_DEVICE_TYPE
query). See the header comment in `include/lv2_storage.h`. **Never** call write
(603), async write (607), or region/ACL calls. **Never** use any device id other
than `BDVD_DRIVE` (`0x101000000000006`). A wrong device id plus a write can brick
the console.

One **syscall 864 (disc auth)** call is present on purpose, as
`lv2_disc_auth_bd()` in `lv2_storage.h`, called once in `bd_open()`. It runs the
exact `(0x5004, 0x29)` auth the XMB does on disc insert. The console **refused
it** for our process on hardware (run 13, rc `0x80010505`), so it is **not a
working path** — it is kept, in context, so you can see exactly what was tried
on movie discs. Don't widen its arguments or build a bypass on top of it; that
territory (defeating a movie disc's protection) is deliberately out of scope.

## Open work, in priority order

1. **Test reads on a PS3 game disc and a DVD/data disc** (above). This is the
   next step and needs only a disc swap; the loop does the rest.
2. **Disc-change callback.** `sysDiscRegisterDiscChangeCallback` wraps the
   game-disc API and may not report movie DVDs/BDs. Verify on hardware; fall back
   to polling for `/dev_bdvd` if needed.
3. **Bad-sector handling.** Add N retries, then zero-fill and log the ranges.
4. **Server side.** The r720 needs a listener. Add a small header (name, size)
   and a trailing SHA-256 so the server can detect truncation.
5. **Re-upload of pending local rips** (`.iso` not yet confirmed on the server).
6. **Decryption is a stub** (do last, only when asked). DVD CSS is a 40-bit LFSR
   cipher, not AES; AACS is AES-128-CBC per 6144-byte unit. Any SPU AES must be
   verified against FIPS-197 vectors and the full S-box before use.

## Best practices for this project

- **Before editing,** back up (`tar czf ~/projects/ps3-ripper-backup-YYYYMMDD-HHMMSS.tar.gz ...`,
  excluding `psl1ght/` and build dirs). Then add a new "Round N" / "Hardware run N"
  section at the **top of the relevant part of `updates.md`**: what changed, why,
  how it was verified, what is open. The project has **no git**; consider
  `git init` as a first move.
- **Test display and launch changes on the console, not only RPCS3** (see the
  root-cause section — the emulator misses both bugs above).
- **System callbacks (sysutil):** never do long work inside one; set a flag and
  return. Call `sysUtilCheckCallback()` at least every ~200 ms, including during
  rips, or XMB Quit hangs the console.
- **PPU threads:** create them via `osal.h` only, so code stays host-testable.
  End threads with `os_thread_exit()`. Share flags with `__atomic_*`, never
  plain `volatile`.
- **Buffers:** 128-byte aligned; chunk sizes a multiple of 6144 (AACS unit) and
  2048 (sector).
- **Errors:** every function returns a code and callers check it. Never report
  "complete" unless every byte was written. Final files are `.part`, then
  `fsync`, then renamed to `.iso`.
- **Host tests:** keep `pipeline.c` and `local_store.c` free of PS3-only calls
  except behind `#ifndef OSAL_POSIX`. Add a host test for every off-console logic.
- **Makefile:** don't rename `SELF_FILE`; `ppu_rules` uses that name. Keep
  `PSL1GHT` pointing at `$(PS3DEV)/psl1ght`.

## Testing on the actual PS3

- **Deploy:** install a `.pkg` from the XMB, or use the test loop above. Do **not**
  launch `.self` via PS3LOAD on this console (root-cause section).
- **See output:** `printf` is invisible on retail CFW. The app writes to the
  on-screen console, to `/dev_hdd0/PS3RIPPER/ripper.log`, to UDP (listen with
  `nc -u -l 5555`), and crash-proof breadcrumbs to
  `/dev_hdd0/tmp/ps3ripper_boot.txt` (read this first after any hang).
- **Ground truth:** for each test disc, make a reference ISO on a PC drive and
  record its SHA-256. The local `.iso`, the server file and the reference must
  all match.
- **Never mark anything "done" until it passes on hardware;** host tests only
  prove the logic.
