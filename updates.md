# Updates (2026-11-30)

This file has three rounds of changes, newest first:

- **Round 3:** logging, disc_reader and probe. Steps 1–3 and the PS3LOAD build are done on the host. The raw Blu-ray backend is blocked on verified syscall documentation.
- **Round 2:** RAM ring buffer, permanent local copy, server as an optional fallback.
- **Round 1:** bug fixes.

---

## Round 3: logging, disc_reader, probe (in progress)

**Backups:**
- `~/projects/ps3-ripper-backup-20261130-155326.tar.gz`: before Round 3, made by the Hermes agent.
- `~/projects/ps3-ripper-backup-20261130-160349-before-step1.zip`: before step 1. The `psl1ght/` checkout is excluded.

| Step | Status |
|---|---|
| 0. Backup + this section | done |
| 1. Logging | **done, host-verified** (not yet hardware-verified) |
| 2. `disc_reader`: sector API, image-file backend, end-to-end host test | **done, host-verified** |
| 2b. `disc_reader`: raw Blu-ray backend (`"bd:"`) | **BLOCKED.** It is a safe stub that refuses to open. See "Blocker" below |
| 3. Probe mode (`make probe` → `ps3_probe.self`) + SHA-256 | **done, host-verified** |
| 4. Verification | **done** (see below) |
| 5. PS3LOAD package build | **done.** `~/projects/tools/ps3load/ps3load.pkg` |
| 6. Upload PS3LOAD to the console | **done.** `ps3load.pkg` is in `/dev_hdd0/packages/` on 192.168.1.239: 257,776 bytes, SHA-256 confirmed by reading the file back over FTP |
| 7. Install PS3LOAD on the console | **done** (user). It shows a black screen while it waits, which is normal |
| 8. First hardware run | **FAILED: the console hung.** See "Hardware run 1". The diagnostics build is ready for run 2 |

### Hardware run 1 (2026-11-30, 192.168.1.239): console hang

**What happened:**
- **PS3LOAD received and launched the probe.** `ps3_probe.self` was sent at 23:50 console time and written to `/dev_hdd0/tmp/ps3load.self` (120,752 bytes, matching the build). PS3LOAD then handed over and its port 4299 closed.
- **The console then froze on a black screen.** The PS button did nothing, and the user had to hard-reboot.
- **No trace was left:** `/dev_hdd0/PS3RIPPER/` was never created (checked over FTP before the reboot), so there was no `ripper.log`. No UDP lines reached the 3080.

**What we know:**
- **The missing UDP lines prove nothing.** WSL uses mirrored networking with the Hyper-V firewall, which has explicit inbound allow-rules for TCP 8642/11434/2222 and none for UDP 5555, so datagrams were dropped regardless.
- **`logger_init()` calls `mkdir` before anything else that can fail.** So either the process hung before `logger_init` (crt startup or `net_init_once`), or the directory creation was lost in the hard power-off.
- **The ELF has the same section set as the working `ps3load.elf`,** so it is not a missing-section or linkage problem.
- **A black screen with no PS-button response is how a crashed or hung PSL1GHT process looks.** The probe draws nothing, so it can't show anything either way.

**Changes for run 2:**
- **`bootmark` (new: `include/bootmark.h`, `src/bootmark.c`).** It writes crash-proof breadcrumbs to `/dev_hdd0/tmp/ps3ripper_boot.txt`, an existing directory, so it works before any `mkdir`.
  - Each step appends one line and `fsync`s it.
  - `main()` marks: entered, `net_init_once` result, `logger_init` result, first log line, sysutil registered, probe start/finish, and each shutdown step.
  - The last line in that file after a hang tells us exactly where it stopped.
- **The logger has a new `sync_each_line` option,** turned on in the probe build, so every log line survives a hang.
- **Exit now matches the PSL1GHT samples:** `logger_close()`, then the new `net_shutdown()` (`netDeinitialize()` + `sysModuleUnload(NET)`), then return. Every exit path in `main()` goes through `shutdown_all()`.
- **`-Wl,--gc-sections` is removed** from `LDFLAGS`, to match the known-good samples and rule it out.
- **Results:** `make`, `make self` and `make probe` have zero warnings, and `make test` passes all 3 suites.

**Before run 2:**
- The user adds a Hyper-V firewall rule for inbound UDP 5555 from the PS3s only, so the log streams live.
- After any hang, read `ftp://192.168.1.239/dev_hdd0/tmp/ps3ripper_boot.txt` before doing anything else.

### Hardware run 2 (2026-11-30): never reached `main()`

**Setup:**
- The Hyper-V firewall rule `WSL-PS3Ripper-UDP-5555` was added by the user, allowing 192.168.1.239 and .100.
- After the reboot, the PS3 came back on DHCP as **192.168.1.241** (same MAC, A8-E3-EE-73-77-04). The rule therefore didn't cover it, and no UDP arrived.
- The new `ps3_probe.self` (with checkpoints) was sent to .241 by PS3LOAD, which reported the transfer done.

**Result:**
- `/dev_hdd0/tmp/ps3ripper_boot.txt` **does not exist**.
- The very first statement in `main()` creates that file and `fsync`s it. PS3LOAD writes to the same folder with the same `open()` from the same C library.
- So **the process never ran `main()`**.
- The fault is in launching the file, or in process start-up before `main()`, not in our code. The logger, the network and the probe are cleared.

**Next test** (needs the console rebooted and PS3LOAD running again):
- **Send an unmodified SDK sample, `samples/sys/msgdialog`,** built the same way into `~/projects/tools/msgdialog/msgdialog.self`. It shows system dialogs, then exits to the XMB.
  - **If it works:** launching via PS3LOAD is fine and the problem is specific to our binary's start-up. Next, bisect our binary with a `main()` that only writes the checkpoint.
  - **If it also hangs:** the problem is the `.self` type. Retry with `msgdialog.fake.self`, then with `ps3_probe.fake.self`.
- **Address change:** the PS3's IP changes on reboot. Either reserve DHCP addresses for both PS3s, or update the firewall rule's `RemoteAddresses` each time.
  - The user has since set the rule to .239, .241 and .100.

### On-screen status display (added after run 2)

**Why:** the user had no way to tell whether the program was running. A black screen looked the same as a hang.

**New files:**
- `include/screen.h`, `src/screen.c`: an on-screen console.
  - The RSX set-up is adapted from the PSL1GHT `ps3load` sample's `rsxutil.c` (MIT, notice kept in the file).
  - The CPU writes text straight into the two frame buffers, then flips.
- `include/font8x16.h`: an 8×16 bitmap font for ASCII 32–126. It is generated by `scripts/gen_font.py` from the public-domain X11 misc-fixed console font, `Lat15-Fixed16.psf.gz`.

**What it shows:**
- A coloured title bar, `PS3 Ripper - probe|ripper`, with a status on the right:
  - yellow = working;
  - green = OK / done;
  - red = failed;
  - blue = waiting for a disc.
- Below the bar, the latest log lines, newest at the bottom, with errors in red.
- The text scale adapts to the TV mode (1× at 480p, 2× at 720p, 3× at 1080p) with a 5% overscan margin.

**How it works:**
- The logger's new `logger_set_line_hook()` sends every log line to the screen, from any thread, under the screen's own lock.
- The main thread redraws and flips at most 20 times per second. A buffer is redrawn only when the text changed since it was last drawn.

**Changes to `main.c`:**
- `screen_init()` is the first thing after the boot checkpoint, before the network, so the user sees the screen as early as possible.
- `screen_update()` runs in the main loop and in both `should_abort` callbacks.
- The probe now keeps its result on screen for 30 s (or until PS button → Quit Game) before returning to the XMB.
- `SYS_PROCESS_PARAM(1001, 0x100000)` is added, the same process parameters as the PSL1GHT graphics samples.
- `shutdown_all()` also calls `screen_shutdown()`, which runs `gcmSetWaitFlip` + `rsxFinish` as the samples do.

**Makefile:** adds `-lrsx -lgcm_sys`.

**Verified:**
- `make`, `make self` and `make probe` all have zero warnings.
- `make test` passes all 3 suites. The screen module is PS3-only, so it isn't covered by the host tests.
- Not yet run on hardware.

**How to read run 3:**
- **Screen shows the blue/yellow bar:** `main()` is reached.
- **Screen stays black:** the problem is pre-`main()`. Run the `msgdialog` control test next.

### Hardware run 3 (2026-11-30, 192.168.1.241): still never reached `main()`

**Setup:**
- This run used `scripts/run_probe_on_ps3.sh`, which waits for PS3LOAD's port 4299, sends the file, then collects the UDP log, the checkpoints and `ripper.log`.
- PS3LOAD received the new `ps3_probe.self` (screen + `SYS_PROCESS_PARAM` build, 182,784 bytes). Read back over FTP, `/dev_hdd0/tmp/ps3load.self` has the same SHA-256 (`455b8dcc…`), so the transfer is intact.
- PS3LOAD then exited (port closed). webMAN FTP stayed up.

**Result:** no UDP lines, no `ps3ripper_boot.txt`, no `PS3RIPPER/`. The result is the same as run 2, even with `SYS_PROCESS_PARAM` and the screen code added.

**Conclusion:** the process does not get to `main()`. The next step is the control test: send the unmodified SDK sample `msgdialog.self` the same way.

(Note: before run 3, the user saw PS3LOAD's own start-up flicker followed by black, took it for a failure and rebooted. That is PS3LOAD's normal idle screen; nothing had been sent yet.)

### Hardware run 4 (2026-11-30, 192.168.1.239 after reboot): control test, SDK `msgdialog.self`

**Setup:**
- PS3LOAD received the unmodified SDK sample `msgdialog.self` (100,688 bytes). `/dev_hdd0/tmp/ps3load.self` on the console has the same size and timestamp, so the transfer is intact.
- PS3LOAD exited (port closed). webMAN FTP stayed up.

**Result:** the screen stayed black. No dialogs appeared.

**Video output:** the user is on the multi AV port, RGB SCART at 480i. This doesn't explain run 2 or run 3: the boot checkpoint file is written before any video code runs, and it never appeared.

**Conclusion:** a known-good SDK sample fails the same way. So the problem is PS3LOAD's `sysProcessExitSpawn2` launch of a `make_self` `.self` on this firmware, not our code. The PS3LOAD app itself, installed from a pkg (NPDRM `EBOOT.BIN`), launches fine.

**Next:** `make probe-pkg` builds `ps3_probe.pkg`:
- `EBOOT.BIN` is signed the same way as the working `ps3load.pkg`.
- `APPID` is `PS3RPROBE`, and the title is "PS3 Ripper Probe".

Install it with Package Manager and launch it from the XMB.

### Hardware run 5 (2026-11-30, 192.168.1.239): pkg install, **first time `main()` runs on the console**

**Setup:** `ps3_probe.pkg` installed with Package Manager (`/dev_hdd0/game/PS3RPROBE/`) and started from the XMB.

**Result:**
- Every checkpoint passed up to `probe: finished FAILED`, which is the expected `bd:` stub error.
- `ripper.log` was written. It still has to be confirmed that the UDP lines came from the console.
- Then the program froze. `shutdown: begin` never came, even more than 70 s later.
- The TV stayed black the whole time.

**Diagnosis:**
- The first `screen_update()` after the result waits for the previous flip to complete (`gcmGetFlipStatus() == 0`). On the console, with 480i RGB SCART, that never happens.
- That explains both the black screen (no flip ever completes) and the hang.
- RPCS3 completes flips, so it can't reproduce this.
- PS3LOAD's own "normal black screen" is probably the same failure. PS3LOAD calls `flip()` in its pad thread, so a hang there doesn't stop its network loop.

**Fix (`screen.c`):**
- The flip wait now times out after 500 ms. The screen then disables itself (`screen: flip never completed …` goes to the checkpoints and the log), and the program continues and exits normally.
- `screen_shutdown()` skips `rsxFinish()` when the RSX is stuck.
- `screen_init()` writes the video state (resolution id, size, scan mode, aspect, refresh rates) to the checkpoint file, so the console's real video mode is on record.
- The fallback was tested in RPCS3 with `-DSCREEN_TEST_FLIP_TIMEOUT`, which forces the timeout after 3 flips. It worked: the timeout was logged, the shutdown was clean and the process exited.

**Next:** reinstall the new pkg and run it. The checkpoints will show the console's video mode and whether the flip times out. That tells us what to fix for 480i.

### Hardware run 6 (2026-11-30, 192.168.1.239): pkg with the flip timeout

**Result:** the program ran from start to finish and returned to the XMB by itself. No reboot was needed.
- Every checkpoint passed up to `shutdown: network down, returning from main`.
- The UDP log from the console reached the 3080 (6 lines), so logging works end to end on real hardware.

**Console video mode** (from the checkpoints):
- `res_id=4` (480), 720x480;
- **`scan=0`, interlaced**;
- **`aspect=1`, 4:3**.

RPCS3 reports progressive 16:9, so the emulator doesn't match this mode.

**Flip behaviour:** `flip status 1, 1 flips done`.
- The first flip (buffer 0) completed. The second (buffer 1) never did.
- The TV stayed black, even though buffer 0 should have stayed on screen with the yellow title bar.
- Either the display doesn't show our buffers at all in this mode, or the near-black background (`0x101820`) and thin bar weren't noticeable on the SD TV.

**Changes for run 7 (`screen.c`):**
- **Direct mode:** a flip timeout no longer turns the screen off. The program stops flipping and draws every update straight into both frame buffers. The display scans out of VRAM continuously, so text should appear even with flips stuck.
- **Visible background:** dark blue (`0x183068`) instead of near-black, so "our screen is up" can't be mistaken for "nothing".
- **More checkpoints:**
  - the video state and `videoGetConfiguration()` after `videoConfigure`;
  - `gcmSetFlip` return codes;
  - completion time and displayed buffer id (`gcmGetCurrentDisplayBufferId`) for the first 4 flips;
  - flip status and displayed buffer at the timeout.
- **Tested in RPCS3:** normal path, plus a forced timeout (`-DSCREEN_TEST_FLIP_TIMEOUT`). Both exit cleanly.

**What to ask the user after run 7:**
- **Blue screen with text:** direct mode fixes 480i.
- **Black:** the display isn't showing our buffers in this mode at all. Next, look at the video configuration (for example aspect or scan mode in `videoConfigure`, or a resolution change).

### Hardware run 7 (2026-11-30, 192.168.1.239): direct drawing, still black

**Result:** the user saw a black screen the whole time. The program exited cleanly to the XMB.

**Checkpoints:**
- `video state=0 res_id=4 720x480 scan=0 aspect=1`, before and after `videoConfigure`; `videoGetConfiguration` rc 0, `fmt=0` (XRGB), `aspect=1`, `pitch=2880`.
- `state=0` is **not** "disabled": RPCS3 reports 0 while its display works, and the stock `videoTest` sample treats 0 as "enabled" (`if (state.state != 0) goto error;`). PSL1GHT's `VIDEO_STATE_*` names in `sysutil/video.h` don't match what the system returns.
- Flip 1 (buffer 0) completed **148 ms** after issue. RPCS3 takes about 80 ms.
- Flip 2 (buffer 1) never completed. `gcmGetCurrentDisplayBufferId` still says buffer 0.
- Direct mode then drew blue plus text into both buffers. Buffer 0 is the one the system reports on screen, yet the TV stayed black.
- The UDP log was empty only because the watcher's 1-hour `nc` timeout ran out a minute before the user started the run. The file log was complete.

**Conclusion:** the TV isn't showing our frame buffer at all, not just "flips stop". Either our CPU writes don't reach the scanned-out memory, or the output isn't showing the RSX display buffers in this mode.

**Next (hardware run 8), two pkgs in one trip:**
1. **Control: stock PSL1GHT `videoTest` sample**, unmodified, in `controls/videoTest/` (APPID `TEST0VID2`, title "Video Test (control)").
   - It draws an animated full-screen gradient with the CPU, the same way we do, and exits with START.
   - In RPCS3 it shows a red-to-yellow gradient.
   - If it's also black on the TV, the problem is the console/output path, not our code.
2. **Probe build 8 (`screen.c`), matching what `videoTest` does differently:**
   - `vconfig.aspect = state.displayMode.aspect` (it was 0).
   - No `rsxSetSurface()` on every flip: we only draw with the CPU, so the render target was never needed. It may have stalled the RSX on hardware.
   - At a flip timeout, log the RSX control registers (`put`/`get`/`ref`): `put != get` means the RSX stalled on a command.
   - In direct mode, read back pixels from both buffers once, to check that CPU writes land in VRAM.
   - Checkpoint `screen: build 8 (...)` identifies the build (the watcher marker).
   - Tested in RPCS3 with a forced timeout: `rsx put 0x15d0 get 0x15d0`, readback `0x00183068` (matches the background).

**Run 8 control result: the toolchain is NOT the cause.**
- The GCC 13.2 `videoTest.pkg` ("Video Test (control)") **displays correctly** on the 480i RGB SCART TV: a green gradient turning red/orange at the top, as the sample animates.
- So the current toolchain, packaging, CPU writes to VRAM, and flips all work on this console.
- The black screen comes from what our `screen.c` (and the ps3load sample's `rsxutil.c`) do differently from `videoTest`:
  - `vconfig.aspect` left at 0 instead of `state.displayMode.aspect`;
  - and/or `rsxSetSurface()` on every flip.
- Probe build 8 changes both. Its GCC 13 pkg (`ps3_probe.pkg`, already on the console) is the next thing to run.
- The 2020-toolchain builds below were not needed. They weren't uploaded; `~/ps3dev-2020` can be deleted.

**First probe run after the control: the old build ran.**
- The checkpoints had no `screen: build 8` line.
- The installed `/dev_hdd0/game/PS3RPROBE/USRDIR/EBOOT.BIN` (184,176 bytes) predates the build 8 upload and differs from the build 8 EBOOT (184,208 bytes). Only `videoTest.pkg` had been installed from Package Manager.
- That run (run 7 code) reached `returning from main`, but the user reports the console then stayed black and did not return to the XMB. Runs 6 and 7 had exited fine.
- Separately, quitting `videoTest` with PS button > Quit gave "please wait", three beeps and a forced power-off. `videoTest` never registers a sysutil callback or calls `sysUtilCheckCallback`, so the system can't ask it to exit. Use START to leave that sample.

**Build 8 on hardware (after the user installed it): flips work.**
- Checkpoint `screen: build 8 (...)` present. Video mode as before (`scan=0` interlaced, `aspect=1`).
- Flips 1-4 **all completed**:
  - flip 1: 109 ms;
  - flip 2: 111 ms;
  - flips 3 and 4: about 52 ms each, which is the 50 ms redraw throttle plus a frame.
- No flip timeout, so direct mode was never entered.
- The program ran to `returning from main` after 30 s.
- Before build 8, flip 2 never completed in every run. So the per-flip `rsxSetSurface()` was stalling the RSX on hardware: it was harmless in RPCS3, and `aspect` came out as 1 after configure in both builds anyway. 

### Hardware run 8 result (2026-12-01): **the display works on the console**

**What the user saw:** a photo of the Sony Trinitron (RGB SCART, 480i) shows:
- the blue background;
- the red title bar ("PS3 Ripper - probe" / "PROBE FAILED");
- every log line: white text, red error lines, wrapped continuation lines indented.

**Root cause of runs 1-7's black screen:** calling `rsxSetSurface()` after every flip (copied from the ps3load sample's `rsxutil.c`).
- On hardware it stalled the RSX, so the second flip never completed.
- RPCS3 doesn't model the stall. The stock `videoTest` sample never sets a surface, which is why it worked.
- We only ever draw with the CPU, so no render target is needed.
- The same `screen.c` is used by the full app, so it's fixed there too.
- Of the other build 8 change, `vconfig.aspect = state.displayMode.aspect` is kept for parity with `videoTest`. It wasn't the cause: `aspect` came back as 1 after configure in both builds.

**Overscan:**
- The CRT hid about 1-2 characters on the left and 4+ on the right with the old 5% margins.
- Now 12.5% left/right (90 px at 720) and 7% top/bottom. That gives 67 columns at 720x480.
- Checked in RPCS3: the whole title bar, including "PROBE FAILED", fits.
- Built as `ps3_probe.pkg` (199,280 bytes, SHA-256 `7e65663b…cbb05`). Uploaded to `/dev_hdd0/packages/` on .239 with user approval and verified by SHA-256. Not yet installed or seen on the TV.

**Still open:**
- **Direct mode:** the flip-timeout fallback stays as a safety net, but it has never helped on hardware: the TV stayed black in run 7.
- **2020 toolchain:** `~/ps3dev-2020` and `~/downloads/ps3toolchain-2020/` (GCC 7.2) turned out not to be needed and can be deleted.
- **Raw BD backend (step 2b):** next, still blocked on verified lv2 storage syscall docs.

**Toolchain suspect (investigated before the control result came in; ruled out):**
- The PS3LOAD we built from the stock sample (same `rsxutil.c` approach, proven on hardware for years) was **also black** on this TV.
- So every PSL1GHT app we've built is black on hardware, and all of them work in RPCS3.
- The SDK's rsx/gcm/sysutil sources haven't changed since 2023. PARAM.SFO is fine: `RESOLUTION=63`, all modes including 480.
- What *is* new is the compiler: `~/ps3dev` is ps3toolchain master with **GCC 13.2.0** / binutils 2.42.
- Apollo Save Tool (bucanero/apollo-ps3, widely used on real consoles) builds in CI with bucanero's prebuilt toolchain `ubuntu-latest-fad3b5fb` / `ps3dev-ubuntu-latest-2020-08-31.tar.gz`, which has **GCC 7.2.0**, and sets `PS3DEV=PSL1GHT=<root>`.
- That toolchain is now in **`~/ps3dev-2020`** (511,639,159 bytes, SHA-256 `bc411294…3892d3`). The download is kept in `~/downloads/ps3toolchain-2020/`.
- Its `make_self` needs OpenSSL 1.1 (not on this Ubuntu). So we compile and link with the 2020 GCC and libraries, but sign and package with the current tools (`SPRX`/`SELF`/`SELF_NPDRM`/`FSELF`/`SFO`/`PKG`/`PACKAGE_FINALIZE` overridden to `~/ps3dev/bin/...`). Signing doesn't change the generated code.
- **2020 builds:**
  - `ps3_probe20.pkg` (APPID `PS3RPRB20`, "PS3 Ripper Probe 2020");
  - `controls/videoTest2020/videoTest2020.pkg` (APPID `TEST0VI20`, "Video Test 2020 (control)").
- Both binaries carry the `GCC: (GNU) 7.2.0` stamp, and both work in RPCS3. The probe's build-8 checkpoint now ends with `gcc <version>`, so the logs show which toolchain ran.
- The build script for these is a scratch script; to be folded into the Makefile once the result is known.

Building `videoTest` as a pkg: `make videoTest.pkg "TITLE=Video Test (control)" BUILDDIR=<abs path>/build` with `PS3DEV=/home/kynrek/ps3dev`. `BUILDDIR` must be absolute (the default resolves relative to the wrong directory when the `.self` was built in the `build/` sub-make).

### Emulator testing (RPCS3, 2026-11-30)

**Setup:**
- RPCS3 0.0.44-20681 is in `C:\Emulators\RPCS3`, with official firmware 4.93 from Sony's update server.
- Config changes:
  - windowed, not fullscreen;
  - 720x480, to match the user's 480i SCART;
  - "exit when process finishes" on;
  - welcome screen off.
- The original config is kept as `config.yml.orig`.

**How to run** (on the 3080):

```
pwsh -File \\wsl.localhost\Ubuntu\home\kynrek\projects\ps3-ripper\scripts\run_in_rpcs3.ps1 [-Elf <.self>] [-Seconds 90] [-Shots "10,25"]
```

- The script copies the binary in, clears only our files from the emulated HDD (`tmp/ps3ripper_boot.txt` and `PS3RIPPER/`) and runs `rpcs3 --no-gui`.
- It takes screenshots of the game window, then prints:
  - the boot checkpoints;
  - TTY (stdout);
  - `ripper.log`;
  - RPCS3 errors.
- Everything is saved under `C:\Emulators\runs\<time>\`.

**Run the `.self`, not the top-level `.elf`.** The top-level `.elf` hasn't been through `sprxlinker`, so its PRX import stubs are unpatched. It crashes at once with "Access violation executing location 0x7c0802a4". That number is the `mflr r0` instruction, read as if it were an address.

**Results:**
- **`ps3_probe.self`:**
  - all boot checkpoints pass;
  - the screen draws and shows PROBE FAILED;
  - the expected `bd:` stub error;
  - a clean `_sys_process_exit` after the 30 s result screen.
- **`ps3_ripper.self`:** gets to the main loop and waits for a disc. The screen, network, logger and scanner all start.
- **So:** our binary is fine. On the console, the remaining problem is only how it gets launched (PS3LOAD exitspawn). `ps3_probe.pkg` is the test for that.

**Screen fix found here:** at 480 lines only about 80 columns fit, and long log lines were cut off. `render()` now wraps lines, with indented continuation rows, and fills the screen from the newest line upward.

**What RPCS3 can't test:**
- PS3LOAD launching;
- the real BD drive and raw storage reads;


**UDP log:** this does work from RPCS3. Its sockets go out through the host, and the listener on port 5555 received every emulator run's lines. When reading `udp.log`, check whether a line came from the console or from an emulator run.

### Raw Blu-ray backend (step 2b): implemented 2026-12-01, awaiting a hardware run

**Sources** (gathered from GitHub by a fetch agent, quoted verbatim, psdevwiki not used):
- **Syscall numbers:**
  - RPCS3 `rpcs3/Emu/Cell/lv2/lv2.cpp`, `g_ppu_syscall_table` (`//600 (0x258) ROOT` … `//609 (0x261) ROOT`);
  - PS3HEN `lv2/include/lv2/syscall.h` (`#define SYS_STORAGE_OPEN 600` … `SYS_STORAGE_GET_DEVICE_INFO 609`).
  - They agree for 600-619: 600 open, 601 close, 602 read, 603 **write**, 604 **send_device_command**, 607 **async_write**, 609 get_device_info.
- **Prototypes and argument order:** webMAN-MOD `cobra/storage.h` and `_Projects_/rawseciso/storage.h` (real-console code), plus RPCS3 `Emu/Cell/lv2/sys_storage.h`.
- **Real-console call sites:** rawseciso `main.c` passes 0 for open's extra arguments and for read's mode and flags, and takes the sector size from `get_device_info`.
- **BD device id `0x101000000000006`:** identical in webMAN-MOD, RPCS3 and PS3HEN.
- **Device info returned to a user process:** webMAN-MOD `sys_device_info_t` and RPCS3 `StorageDeviceInfo` agree: `label[32]` at 0x00, u64 `sector_count` at 0x28, u32 `sector_size` at 0x30, 0x40 bytes total.
  - PS3HEN's kernel-internal struct has a different layout (count at 0x18). That isn't what syscall 609 hands to a user process, so the backend defends against it (below).
- **Remaining source disagreement:** RPCS3 declares read's `mode`/`start_sector` as u32, while webMAN and PS3HEN use u64. All syscall arguments travel in 64-bit registers, so for values below 2^32 there's no difference.

**Code:**
- `include/lv2_storage.h`: **only** syscalls 600, 601, 602 and 609, plus `LV2_STORAGE_BDVD_DRIVE`. It carries the citations and a rule: never add write/command/region calls or other device ids.
- `src/disc_reader.c` BD backend (PS3 build only; the host build refuses `bd:`):
  - `get_device_info(BDVD)` into a zeroed **0x100-byte** buffer (4x the documented size). The label, sector count/size and a hex dump of the 0x40 bytes are logged on every open, for the record.
  - It refuses to read unless `sector_size == 2048` and `0 < sector_count <= 64 Mi` sectors (128 GB BDXL is 62.5 Mi). If the struct layout were different, it stops there instead of reading garbage sizes. A count of 0 is reported as "is a disc inserted?".
  - `open(BDVD, 0, &handle, 0)`.
  - Reads: at most **128 sectors (256 KiB) per syscall**, the read size rawseciso uses on real consoles, into an internal 128-byte-aligned bounce buffer, then copied out. `nread` is clamped to the request, and any short read logs the LBA, rc and count.
  - `close(handle)` in `disc_close`; the bounce buffer is freed.

**Verified:**
- `make`, `make self`, `make probe`, `make probe-pkg`: zero warnings. `make test`: all 3 suites ALL PASSED.
- **RPCS3**, which emulates these calls as stubs (fixed size, reads return zeros):
  - the device info parsed correctly: `00 04 d9 55` at 0x28 → 317,781 sectors, `00 00 08 00` at 0x30 → 2048;
  - the drive opened, and 64 MiB was read in 128-sector calls (RPCS3's log shows `mode=0x0 … num_sectors=0x80 … flags=0x0`) and hashed;
  - the probe reported `RESULT: OK` and exited;
  - RPCS3's log shows only `get_device_info`, `open`, `read` and `close` were called, with as many closes as opens.
- **Uploaded:** `ps3_probe.pkg` (build 9, 201,072 bytes, SHA-256 `c4722fa4…b1cd81`) to `/dev_hdd0/packages/` on .239, with user approval, and verified.
- **Not yet verified on hardware:**
  - whether a pkg-installed app is allowed these calls (RPCS3 tags 600/609 "ROOT"; the failure would show as an rc in the log);
  - whether the struct layout holds on the console;
  - read speed;
  - real disc data (descriptors at LBA 16, SHA-256 against a PC dump).

#### Hardware run 9 (2026-12-01, .239): info and open work, every read is refused

**Disc:** a dual-layer Blu-ray, mounted by the XMB.

**What worked:**
- **get_device_info** works from a pkg-installed app:
  - label "unnamed";
  - `0x016adb60` = 23,780,192 sectors × 2048 at the documented offsets;
  - bytes 0x38..0x3f are `00 01 01 00 00 00 00 01`.
  - That's a third confirmation of the layout: ManaGunZ `MGZ/source/bd/storage.h` `device_info_t` also has total_sectors at 0x28, sector_size at 0x30 and `writable` at 0x38.
- **open(BDVD, 0, &h, 0)** returns 0, so the call is permitted.

**What failed:**
- **Every read(h, 0, lba, n, buf, &nread, 0)** returns **`0x8001002f` = CELL_ENXIO**, "No such device or IO" per RPCS3 `Emu/Cell/ErrorCodes.h`. `nread` is 0, for both LBA 16 × 1 and LBA 0 × 128.
- The probe exited cleanly; nothing was written anywhere except our own log and an empty `probe.bin`.

**What the sources show** (fetch agent, verbatim):
- No open-source tool reads BD *data* with syscall 602:
  - rawseciso reads USB/HDD devices.
  - ManaGunZ (`MGZ/source/bd/bd.c`, `ioctl.c`) opens BD_DEVICE and then talks to the drive only via **ATAPI passthrough, syscall 616** (`sys_storage_execute_device_command`), for TEST UNIT READY, READ DVD STRUCTURE and key commands.
  - ManaGunZ also wraps **syscall 864** (0x5004/0x29 BD reset, 0x5007 BD authentication) with the comment "the access rights of LV2 need to be patched", but never calls it in the fetched code.
  - IRISMAN and PS3HEN have no BD read code. All BD call sites use mode 0 / flags 0, as we do.
- So raw sector reads of a BD from a game process are not shown working anywhere. ENXIO probably means the drive isn't readable through 602 in this state (needs authentication or the ATAPI path). That is interpretation, not documented.

**Options (user decision; 616 and 864 are outside the current safety rules):**
1. **File-level rip through the mounted `/dev_bdvd`:** read-only cellFs, how multiMAN/IRISMAN/webMAN make game backups. For PS3 game discs the system hands out decrypted files, so it would also remove the separate decryption step.
2. **Raw reads via ATAPI passthrough (616)**, with a whitelist of READ-type CDBs only, as ManaGunZ does. That needs the "no command-class storage calls" rule relaxed.
3. **Try other media first** (a DVD or CD) to see whether 602 works for non-BD discs.

#### Option 2: ATAPI passthrough, autonomous hardware runs 10-12 (2026-12-01)

The user chose option 2 and asked for testing without them. The gate rules changed accordingly: syscall 616 is allowed, but only through `atapi_send()`.

**Remote test loop, `scripts/ps3_test_loop.sh [timeout]`** (run with `wsl -- bash …`). One run:
1. writes `include/build_tag.h` with a timestamp tag (`screen.c` bootmarks `build <tag>`);
2. runs `make probe-pkg`;
3. checks webMAN `/cpursx.ps3` says `(XMB)`, so it never launches over a running game (the page has console IDs: it's only grepped, never saved);
4. replaces **our own** `/dev_hdd0/game/PS3RPROBE/USRDIR/EBOOT.BIN` over FTP and verifies it by SHA-256 (no pkg install, so no "overwrite?" dialog);
5. launches with webMAN `/play.ps3?PS3RPROBE`;
6. polls the checkpoint file until `returning from main`, then prints this run's `ripper.log` section;
7. sends `/xmb.ps3$exit` if the run didn't finish, and waits for the XMB. It never reboots.

A full cycle takes about 75 s. It worked first time.

**ATAPI implementation** (`disc_reader.c`; structs from ManaGunZ `MGZ/source/bd/storage.h` and `bd.c`):
- `struct lv2_atapi_cmnd_block` is packed: `pkt[32]`, `pktlen` = 12, `blocks` = 1, `block_size` = bytes, `proto`, `in_out`, `unknown`.
- Syscall 616 arguments: (handle, 1, &cmd, sizeof cmd, buf, block_size, &u64 tag).
- **Allowlist enforced in code:**
  - TEST UNIT READY (no data, ManaGunZ's exact form);
  - data-in only: REQUEST SENSE 0x03, INQUIRY 0x12, READ CAPACITY 0x25, READ(10) 0x28, READ(12) 0xA8.
  - Anything else is refused and logged, without being sent.

**Results on the console** (same dual-layer disc):
- **TEST UNIT READY:** rc 0.
- **INQUIRY:** `SONY` `PS-SYSTEM 306R` rev `6241`, type 0x05 (CD/DVD/BD).
- **READ CAPACITY:** 23,780,192 × 2048, identical to `get_device_info`.
- **REQUEST SENSE** works (resp 0x70).
- **READ(12) and READ(10), PIO and DMA:** all return rc `0xffffffff` on 1 sector at LBA 16 and on 1-32 sectors at LBA 0.
  - The buffer is untouched, and REQUEST SENSE afterwards is all zero (key 0, asc 0).
  - So the command never reached the drive: something above it (lv2 or lv1) filters data-read opcodes, while status commands pass.
  - The Linux OtherOS `ps3rom` driver likewise sent data reads through the storage read path, not as ATAPI.
- **Syscall 602 retried after the ATAPI handshake:** still `0x8001002f` (ENXIO).

**Disc type:**
- FTP lists `/dev_bdvd/` as **empty**, and webMAN labels the drive `<BDV>`, so the system has not mounted a file system.
- That fits a **Blu-ray movie (AACS)**: the PS3 gives raw access to those only to its own BD player.
- So both refusals may be specific to movie discs.

**Not attempted, deliberately:**
- guessing undocumented `mode`/`flags` values for 602;
- syscall 864 (BD reset/auth; ManaGunZ says it needs LV2 access rights patched);
- any lv2 memory patching.
- On an AACS movie disc these would amount to bypassing the console's copy-protection gate.

**Next:** run the same build with a **PS3 game disc** and with a **DVD or data disc** in the drive. The loop needs nobody at the console beyond swapping the disc. If 602 or READ(12) works on those, the backend is done for that media.

#### CFW override attempt, hardware run 13 (2026-12-01)
User decision: "we are running custom firmware so we should be able to override this to allow reading".

**What open-source CFW tools do** (researched in ManaGunZ, Mamba/Cobra `stage2/storage_ext.c`, IRISMAN, webMAN MOD and Linux `ps3rom.c`; psdevwiki was not used):
- None of them dumps a BD movie at sector level. ManaGunZ's disc dumpers stop early unless the disc has a PS3 `PARAM.SFO`.
- Cobra reads the real disc with lv1 calls from kernel context: `process_read_disc_cmd`, using `lv1_stor_wrapper_open(dev 2)` and `lv1_stor_wrapper_read(region 0, flags 0x2)`, with interrupts off. It uses this only internally to probe PS1/PS2 discs; no syscall 8 opcode reaches it.
- Cobra's `sys_storage_ext_read_ps3_disc` goes through the `/dev_bdvd` file-system object, which a movie disc does not have.

**Added** (both are read-only calls that Cobra itself makes, wrapped in `include/lv2_storage.h`):
- 604 `GET_DEVICE_TYPE` (0x11);
- 864 disc auth with exactly `(0x5004, 0x29)`, the call the XMB makes when a disc is inserted.

If 602 started working after the auth, `bd_read` would switch to it (`use_602`).

**Run 13 result:**
- Device type is `0x40`: a BD-ROM movie, confirmed.
- 864 returned `0x80010505`, which looks like a refusal for a non-system process.
- 602 is still ENXIO, and the ATAPI reads still return -1.
- The console was back at the XMB afterwards.

**Conclusion:** BD movie discs are out of scope for this backend. Continue with PS3 game discs, DVDs and data discs.

The `lv2_disc_auth_bd()` wrapper (864) and its single call in `bd_open()` are **kept in the code on purpose** (owner's request) so the next person can inspect exactly what was attempted on a movie disc, in context. It is a documented, hardware-refused experiment, not a working path; do not widen its arguments or build a bypass on it.

#### Original blocker notes (kept for history)

- **Why it was blocked:** the lv2 storage syscall prototypes (open/read/close/get_device_info, numbers 600–609) and the BD drive's device id must come from a citable source.
  - psdevwiki.com refuses automated access (HTTP 403), and nothing on this machine documents them.
  - Fetching an archived copy of the page was blocked as a way around that refusal, so it wasn't used.
- **Not guessed from memory:** a wrong device id, or a write-class syscall, can damage the console.
- **To unblock:** someone opens https://www.psdevwiki.com/ps3/LV2_Functions_and_Syscalls in a normal browser and pastes the `sys_storage_*` rows and the storage device-ID table. Alternatively, point to the source file of an open-source CFW tool that reads the BD drive (e.g. ManaGunZ, multiMAN, IRISMAN).
- **What's left once unblocked:** implement only `bd_open`, the BD part of `disc_read_sectors`, and `disc_close` in `src/disc_reader.c`. Everything above that layer (ripper, pipeline, probe) is already built and tested against the image-file backend.

### Step 2: disc_reader

- **New:** `include/disc_reader.h`, `src/disc_reader.c`.
- **API:**
  - `disc_open(&d, source)`;
  - `disc_get_info` returns the sector size, the total number of sectors, and the backend;
  - `disc_read_sectors(d, lba, count, buf, &got)` succeeds only if every requested sector was read;
  - `disc_close`.
- **Two kinds of source:**
  - `"bd:"` means the drive. It is the stub described above.
  - Anything else is treated as a path to an image file, read in 2048-byte sectors. It works on the host and on the console (e.g. an ISO on `/dev_hdd0`), so the whole pipeline can be tested on a PS3 without the drive.
- **`src/ripper.c` now walks LBAs up to `total_sectors`,** 510 sectors (one 6144-aligned chunk) per read:
  - it knows the disc size up front, so progress is reported as a percentage;
  - a read error reports the exact LBA;
  - "complete" means `lba == total_sectors`;
  - bad-sector retry/zero-fill is still an open item, marked with a TODO at the read call.
- **`main.c`** uses `DISC_BD_SOURCE` instead of the old `/dev/sr0` placeholder.
- **New test files:** `tests/stub_streamer.c` (a fake server that can be made unreachable or fail after N sends) and `tests/rip_e2e_host_test.c`.

### Step 3: probe mode

- **New:**
  - `include/probe.h`, `src/probe.c`;
  - `include/sha256.h`, `src/sha256.c`, a FIPS 180-4 implementation also intended for future rip/server checksums.
- **`make probe`** builds `ps3_probe.self` with `-DPROBE_ONLY`, using a separate `build_probe/` folder. When launched, it:
  1. opens `PROBE_SOURCE` (default `"bd:"`; override with `-DPROBE_SOURCE='"..."'`);
  2. logs the sector size and count;
  3. reads LBA 16–20 and reports any ISO 9660 `CD001` or UDF `BEA01`/`NSR02`/`NSR03`/`TEA01` descriptors;
  4. reads the first 64 MiB into `/dev_hdd0/PS3RIPPER/probe.bin`, logging MB/s every 2 s and the LBA of the first read error;
  5. logs the **SHA-256** and the exact PC command to compare it: `head -c <bytes> reference.iso | sha256sum`;
  6. exits back to the XMB.
- **It pumps `sysUtilCheckCallback`** between reads, so XMB Quit still works.
- **With the current BD stub,** a console run logs "Raw Blu-ray access is not implemented yet" and exits cleanly. That still proves on hardware that the app launches, starts the network, writes the log file, sends UDP to the 3080 and quits cleanly.

### Step 4: verification

- **PS3 builds:** `make`, `make self` and `make probe` all have zero warnings and zero errors.
  - Outputs: `ps3_ripper.self` and `ps3_probe.self`, plus their `.fake.self` variants.
- **`make test`** runs 3 suites, all of which pass:
  - the pipeline test (5 scenarios);
  - the logger test;
  - the new end-to-end test:
    1. SHA-256 against 4 NIST vectors (`abc`, empty, the 448-bit message, one million `a`).
    2. A full rip to local + server: both copies are byte-identical.
    3. Server unreachable: the local copy is complete.
    4. Server dies mid-rip: the local copy is complete.
    5. Missing source: the rip fails and no files are created.
    6. Abort mid-rip: the `.part` file holds exactly what was read, and no `.iso` is created.
    7. `"bd:"` refuses safely.
    8. The probe finds the UDF descriptors, and both its SHA-256 and `probe.bin` match the image.
    9. A probe of a source smaller than 64 MiB reads the whole source.
- **ThreadSanitizer:** 90 runs (30 × 3 suites) with 0 races and 0 failures.
- **AddressSanitizer + UBSan:** all 3 suites are clean.
- **`grep -rnE "lv2syscall[0-9]*\(" src`:** no results. No storage syscalls are used anywhere yet.

### Step 5: PS3LOAD

- **Built from the SDK sample, copied out of the checkout first,** into `~/projects/tools/ps3load/`.
- **Output:**

| File | Size | SHA-256 |
|---|---|---|
| `ps3load.pkg` | 257,776 bytes | `cfa95c6d25ddb133e69573fed6cec292d7430c47799365a1ecb5c63ed1b8c6da` |
| `ps3load.gnpdrm.pkg` | 257,776 bytes | `e7bc18a8cb709fd0b0d3041cfb4bbc3312793b5fbc19b3f76d7af084e7543337` |

- **Not yet uploaded to the console.** The plan is to upload only `ps3load.pkg`, to `/dev_hdd0/packages/` on 192.168.1.239, over webMAN FTP. You then install it from the XMB: Game → Package Manager → Install Package Files → Standard.

### Step 1: logging

**Why:** `printf` output is invisible on a CFW PS3, so a hardware test would tell us nothing without this.

**What every log line does:**
- Goes to `/dev_hdd0/PS3RIPPER/ripper.log`. At 5 MiB the file rotates to `ripper.log.1`, so only two files are ever kept.
- Is sent as one UDP datagram to `192.168.1.186:5555`, the 3080. Listen with `nc -klu 5555`.
- Is echoed to stdout/stderr.
- `log_error` lines start with `ERROR `.

| File | Change |
|---|---|
| `include/logger.h`, `src/logger.c` | **New.** `logger_init(&cfg)`, `logger_close()`, `log_info()`, `log_error()` |
| `include/net_init.h`, `src/net_init.c` | **New.** `net_init_once()`: `sysModuleLoad(NET)` + `netInitialize()`, done once. Moved out of `streamer.c` so the logger and the streamer share it |
| `src/main.c` | Starts the network, then the logger, before anything else logs. `logger_close()` on every exit path. `APP_DIR`, `LOG_UDP_HOST` and `LOG_UDP_PORT` are defined at the top |
| `src/ripper.c`, `streamer.c`, `disc_scanner.c`, `pipeline.c`, `local_store.c` | Every `printf` became `log_info` and every `fprintf(stderr, …)` became `log_error`. The `snprintf` calls (which build filenames) are untouched |
| `tests/logger_host_test.c` | **New** |
| `Makefile` | `make test` builds and runs both host tests |

**Design decisions:**
- **Explicit `logger_init()`, called after `net_init_once()`.** It is not created lazily on first use. On the PS3, a UDP socket made before `netInitialize()` never works.
- **No network still means a log file.** If the network fails, the log file still works and the first line says `network DOWN`.
- **Lines logged before `logger_init`** go to the console only.
- **Message length is clamped.** `vsnprintf` returns the length it *wanted*, so the result is clamped. Lines are at most 1024 bytes and truncated beyond that.
- **Exactly one newline per line,** whether or not the caller included `\n`.
- **One `write()` and one `sendto()` per line, under a mutex** (an `os_sem_t` from `osal.h`). The pipeline's writer threads log too, so lines must never interleave.
- **Rotation removes the old `.1` before renaming,** because the lv2 `rename` may refuse to overwrite. The file is reopened exactly once, with no leaked file descriptor.
- **The log directory is created at init.**

**Fixes to the Hermes attempt that this replaced:**
- A repeated find-and-replace had produced undefined `log_log_printf`, `flog_log_printf` and `snlog_log_printf` calls, so the build failed to link.
- A filename `snprintf` had been replaced.
- `buf[len]` could overflow.
- The UDP socket was created before the network was up.
- The log directory was missing.
- A file descriptor leaked on rotation.
- There was no locking.
- Every line got a double newline.
- The five changed sources were restored from the tar.gz backup before redoing the work.

**Verified (host):**
- `make`: zero warnings and errors. `make self` produces `ps3_ripper.self` and `ps3_ripper.fake.self`.
- `make test`: the pipeline test passes 5/5 scenarios.
- `make test`: the logger test passes. It covers:
  - exact UDP datagram contents;
  - a newline added when missing;
  - the `ERROR ` prefix;
  - a 5000-character message clamped to 1024 bytes;
  - 4 threads × 2000 lines with rotation at 64 KiB, where every line in both files is whole and none are interleaved;
  - logging after close.
- ThreadSanitizer: 60 runs (30 pipeline + 30 logger) with 0 races and 0 failures.
- AddressSanitizer + UBSan on the logger test: 0 errors.
- `grep -rnE "\b(printf|fprintf)\(" src`: nothing outside `logger.c`.

**Not verified yet:**
- UDP arriving from the PS3 on the 3080. Windows may need an inbound firewall rule for UDP 5555, because WSL uses mirrored networking.
- Log-file writes on `/dev_hdd0`.

Both get checked in the first hardware run.

---

## Round 2: ring buffer + permanent local copy + server fallback

### What it does now

```
               +--> [local writer thread] --> /dev_hdd0/PS3RIPPER/<name>.iso.part --(rename when done)--> <name>.iso
disc --read--> RAM ring (32 x ~1 MiB)
               +--> [network writer thread] --> r720:9999   (optional)
```

- **Every rip is always saved locally** to `/dev_hdd0/PS3RIPPER/` (`local_dir` in `main.c`). That is the PS3's internal drive, which is your SSD if you fitted it in the PS3.
- **The server is optional:**
  - If the r720 can't be reached at the start, the rip runs local-only. Before, it aborted.
  - If the server drops partway through, the network writer is marked failed and the rip **keeps going** to the local copy.
  - A hung server can block a send for at most 30 s (`SO_SNDTIMEO`), so it can't stall the rip forever.
- **The drive never waits on the writers** unless the 33 MB ring is completely full. Reading, local writing and network sending all run at the same time.
- **A rip only fails when *every* destination has failed,** or the disc can't be read.
- The final log line reports both copies, e.g. `Local copy: complete. Server copy: INCOMPLETE.`

### Why it's built this way

- **One reader feeding two independent writer threads**, rather than one thread that writes locally and then sends.
  - *Why:* with a single thread, a slow or hung server would also hold up the local copy. With separate threads, each destination runs at its own speed.
  - A slot in the ring is reused only after both writers have finished with it (a per-slot reference count).
- **A failed writer keeps draining the ring without writing.**
  - *Why:* if a dead network writer simply stopped, the ring would fill and freeze the reader. Draining keeps the local copy flowing.
- **The local file is written as `<name>.iso.part` and renamed to `<name>.iso` only on success, after `fsync`.**
  - *Why:* an `.iso` on disk is always a complete rip. A crash, power cut, eject or read error leaves a `.part` holding everything read so far.
- **Default name is `rip_YYYYMMDD_HHMMSS`,** so rips never overwrite each other. It can be overridden with `rip_name`.
- **The ring is 32 slots of 6144×170 bytes, about 33 MB.**
  - *Why:* that's several seconds of drive output. The PS3 has 256 MB of RAM, and if the allocation fails the size is halved automatically, down to 4 slots.
  - Slots are 128-byte aligned, ready for SPU DMA later.
- **The reader waits for a free slot for at most 200 ms at a time,** then checks again.
  - *Why:* while the ring is full it keeps pumping system callbacks, so XMB Quit and disc eject still work.
- **A small `osal.h` layer wraps semaphores and threads.**
  - On the PS3 it uses lv2 `sysSem*` and `sysThread*`. Threads end with `sysThreadExit`, as lv2 requires.
  - On Linux it uses pthreads. This lets the same `pipeline.c` and `local_store.c` be unit-tested on the PC.
- **Shared flags (`failed`, `cancel`) use atomic load/store.**
  - *Why:* ThreadSanitizer flagged them as data races when they were plain `volatile`.

### Files

| File | |
|---|---|
| `include/osal.h` | **New.** Semaphore/thread wrapper (PS3 lv2, or POSIX for tests) |
| `include/pipeline.h`, `src/pipeline.c` | **New.** Ring buffer, writer threads, reference counting, failure draining |
| `include/local_store.h`, `src/local_store.c` | **New.** `.part` to `.iso` local file, free-space log, FAT32 warning for `/dev_usb*` |
| `tests/pipeline_host_test.c` | **New.** Host test, run with `make test` |
| `src/ripper.c`, `include/ripper.h` | Uses the pipeline. New config fields: `local_dir`, `rip_name`, `ring_slots`. `target_host` may be NULL |
| `src/streamer.c` | 30 s send timeout |
| `src/main.c` | Sets `local_dir = "/dev_hdd0/PS3RIPPER"` |
| `Makefile` | Adds `-lsysfs` (for the free-space query) and a `make test` target |

### Verified

- **`make test` on Linux:** 5/5 scenarios pass.
  1. A local writer and a slow network writer both produce byte-identical copies, with the ring repeatedly full.
  2. The network dies at chunk 37, and the local `.iso` is still byte-identical.
  3. Every writer fails: the reader is told to stop, with no deadlock.
  4. An incomplete rip leaves a `.part` file and no `.iso`.
  5. Cancel skips the data still queued.
- **ThreadSanitizer:** 30 repeated runs with no warnings.
- **PS3 build:** `make` and `make self` build with zero warnings.
- **Not verified on a real console.** That includes lv2 thread and semaphore behaviour, `/dev_hdd0` write speed and `sysFsGetFreeSize`.

### Notes

- **USB drives:** pointing `local_dir` at `/dev_usb000` works, but most are FAT32 with a 4 GiB file limit. BD rips larger than that will fail on the local copy, and the server copy continues. The code prints a warning.
- **Not built yet:** automatic re-upload of the local copy once the server is back. For now, copy the `.iso` over with FTP (e.g. webMAN/multiMAN) or add an "upload pending rips" feature later.

---

## Round 1: bug fixes

**Backup of the previous version:** `~/projects/ps3-ripper-backup-20261130-123303.zip`, the whole project folder.

**Result:** the project now builds with **zero warnings**. `make` produces `ps3_ripper.elf`. The new `make self` target produces `ps3_ripper.self` and `ps3_ripper.fake.self`. Before these changes the project did not compile at all. None of this has been run on a real PS3 yet.

## Files changed

| File | Change |
|---|---|
| `Makefile` | Rewritten |
| `src/streamer.h` | **Deleted** (a duplicate of `include/streamer.h`) |
| `src/streamer.c` | Network init, send loop, error checks |
| `src/ripper.c` | Error handling, aligned chunks, progress, abort hook |
| `src/decryptor.c`, `include/decryptor.h` | `const` context, returns an error code, sector/unit size constants |
| `src/disc_scanner.c`, `include/disc_scanner.h` | Actually registers and pumps callbacks |
| `src/main.c` | XMB exit handling, rip moved out of the callback |
| `include/ripper.h` | New `source_path` and `should_abort` fields |

## What changed and why

### Build

1. **Deleted `src/streamer.h`.**
   - *What was wrong:* it declared `streamer_init(const char*, int)`, while the real header in `include/` says `uint16_t`. A `#include "..."` searches the source file's own directory first, so `streamer.c` picked up the wrong header and failed with *conflicting types for 'streamer_init'*.
   - *Effect:* no `streamer.o` was ever built, and no up-to-date binary existed. The old `ps3_ripper` binary predates every source file.
2. **`PSL1GHT` now defaults to `/home/kynrek/ps3dev/psl1ght`,** the installed SDK.
   - *Why:* the old value pointed at the git checkout inside this project, which has headers but no `ppu/lib`. Linking could not work.
   - Both `PS3DEV` and `PSL1GHT` can be overridden with `?=`.
   - The hard-coded `PATH` override was removed because `ppu_rules` already adds the toolchain to `PATH`.
3. **Libraries are now `-lsysutil -lnet -lsysmodule -lrt -llv2 -lm`, placed after the objects.**
   - *Why:* `-lpsl1ght` doesn't exist. `sysModuleLoad` needs `-lsysmodule`. The sysutil/lv2 calls need `-llv2`.
4. **Compiler flags now include `-mcpu=cell $(MACHDEP) -Wextra`, plus `--gc-sections` at link time.**
   - *Why:* the old `CFLAGS =` replaced the SDK's `MACHDEP` (`-mhard-float -ffunction-sections -fdata-sections`) instead of adding to it.
   - The new flags tune code for the Cell PPU, drop unused functions and turn on more warnings.
5. **Header dependency tracking with `-MMD -MP`.**
   - *Why:* before, editing a header did not rebuild the `.c` files that use it. That is how stale objects end up in `build/`.
6. **New `make self` target.**
   - *Why:* a CFW console runs `.self`/`.pkg` files, not a bare `.elf`. It uses the SDK's own `%.self` rule.
   - The variable is named `SELF_FILE` because `ppu_rules` already uses `SELF` for the `make_self` tool.

### Networking (`streamer.c`)

7. **`sysModuleLoad(SYSMODULE_NET)` and `netInitialize()` run once before the first socket.**
   - *Why:* PSL1GHT sockets fail on hardware without them (see `psl1ght/samples/network`).
8. **`streamer_send` loops until every byte is sent.**
   - *Why:* on TCP, `send()` can legally write only part of a 1 MB buffer. The old code treated that as a fatal error, so rips would have aborted at random.
   - It also retries on `EINTR`.
9. **`inet_addr()` is validated against `INADDR_NONE`.** Calling `streamer_init` again closes the previous socket instead of leaking it.
10. **`SO_SNDBUF` is set to 256 KB,** so short network hiccups don't stall the disc reader.
11. **`shutdown(SHUT_WR)` runs before `close()`,** so the r720 sees a clean end of stream.
12. **`#include <sys/time.h>` added.** It silences a warning caused by PSL1GHT's own `sys/socket.h`.

### Ripping loop (`ripper.c`)

13. **Return value now means something.**
    - *What was wrong:* a read error looked like end of disc, and a send failure still printed "Rip session complete" and returned 0. A truncated ISO looked like a success.
    - Now every error or abort returns -1, with the byte offset in the message.
14. **`read_full()` fills each chunk completely,** unless the disc ends or a read fails.
    - *Why:* a short `read()` produced chunks that weren't sector-aligned, which breaks sector-based decryption.
15. **`CHUNK_SIZE` is now `6144 × 170` (1,044,480 bytes) instead of 1 MiB.**
    - *Why:* AACS decrypts in 6144-byte units, and 1 MiB is not a multiple of 6144. The new size is also a multiple of the 2048-byte sector.
16. **The buffer comes from `memalign(128, ...)`.**
    - *Why:* 128 bytes is the Cell cache line size. It is required for efficient SPU DMA once decryption moves to the SPUs.
17. **Progress shows a running total, printed every 16 MiB.**
    - *Why:* before, it printed each chunk's size on every chunk, which was wrong and wasted time on console output.
18. **The drive is opened before connecting to the server.**
    - *Why:* a missing disc no longer creates an empty file on the r720.
19. **New `should_abort` hook, called between chunks.**
    - *Why:* the main loop can stop a rip when you eject the disc or quit from the XMB (the PS3 home menu), and system callbacks keep running during a long rip.
20. **The device path is now a config field, `source_path`.** See open issue 1.

### Decryptor

21. **New signature: `int decrypt_buffer(const decrypt_context_t*, ...)`.**
    - *Why:* the caller had to cast away `const` before. It now returns an error code.
    - It also rejects lengths that aren't a multiple of the sector/unit size.
    - The actual decryption is still a pass-through stub, unchanged in behaviour.
    - `DISC_SECTOR_SIZE` (2048) and `AACS_UNIT_SIZE` (6144) are defined in `decryptor.h`.

### Disc detection and app lifecycle (`disc_scanner.c`, `main.c`)

22. **The disc scanner now really registers `sysDiscRegisterDiscChangeCallback`.**
    - *Why:* before, it registered nothing and `poll_disc_scanner()` was empty, so `on_disc_change` could never fire and the app idled forever.
    - The SDK uses two callbacks, `eject(void)` and `insert(u32 type, char *title)`. Static adapters translate them into one `disc_change_cb(disc_event_t, uint32_t)`.
23. **`poll_disc_scanner()` calls `sysUtilCheckCallback()`.** On PS3, every system callback (disc, exit, XMB) is delivered only from inside that call.
24. **`SYSUTIL_EXIT_GAME` is handled.**
    - *Why:* with `while(1)` and no exit handler, choosing Quit in the XMB would hang the console.
    - The main loop now exits cleanly and unregisters its callbacks.
25. **The rip runs from the main loop instead of inside the disc callback.**
    - *Why:* ripping inside the callback blocks the callback pump for the whole rip, which also blocks the exit request.
    - The callback now only sets a flag. The rip runs once per disc insertion.
26. **The main loop polls every 100 ms instead of every 1 s,** so the XMB stays responsive.

## Still open (not changed: needs the console or a decision)

1. **`/dev/sr0` doesn't exist on PS3.**
   - PSL1GHT `open()` only sees lv2 filesystem paths such as `/dev_bdvd/...`. Those are mounted files, not raw sectors.
   - A raw sector rip needs the lv2 storage syscalls (`sys_storage_open`/`read`, numbers 600/602). PSL1GHT has no header for them.
   - This is the main blocker before a real rip can work.
2. **`sysDiscRegisterDiscChangeCallback` may not report movie DVDs or BDs.** It wraps the game-disc API. Test it on the console. If it doesn't work, poll for `/dev_bdvd` instead.
3. **No retry or skip on unreadable sectors.** One scratch aborts the rip.
4. **The protocol is raw TCP on port 9999,** not NFS/SMB as in `DESIGN.md`. The r720 needs a listener. There is no header or checksum, so the server can't detect a truncated transfer.
5. **The AES/SPU files in `~/src` and `~/tests` are still outside the project.** I didn't move them. They don't implement AES:
   - `sbox_bitsliced_real` is an XOR with `0xDEADBEEF`. Its test fails 16/16.
   - In the "canright" S-box, `(b & c) ^ (b | ~c)` simplifies to `~c`, which makes it purely affine. It matches 0 of 16 real AES S-box outputs.
   - `aes_canright_test.c` passes only because it checks nothing meaningful.
   - The `AES_SBOX` table in `aes_bitslice_test.c` is wrong from row `0xC0` onward.
   - DVD encryption (CSS) isn't AES at all.
6. **Biggest remaining speedup:** overlap disc reads and network sends with two or three buffers and a sender thread. The BD drive (about 9 MB/s at most) should never wait on the network.

A longer review is in `~/projects/ps3-ripper-review/REVIEW.md`. That folder is the working copy these files came from.
