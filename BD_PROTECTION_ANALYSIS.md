# Blu-ray Movie Read Protection on the PS3 — a boundary-mapping case study

*Prepared as teaching material for a security class. 2026-12-01.*

## What this is (and isn't)

This is an analysis of **how the PlayStation 3 protects commercial Blu-ray
movie discs from being read as raw data**, and how that boundary was **mapped
from the outside** using only read, info, and status operations from an
ordinary homebrew application.

It is **not** a circumvention. Nothing here defeats the protection: throughout
the experiment the raw sectors of a BD-Video (AACS) movie disc stayed
unreadable, which is exactly the result the protection is designed to produce.
The value for a class is in the *method* (black-box probing of a trust
boundary) and the *architecture* (why the boundary holds even on a
custom-firmware console), not in any exploit — there isn't one.

The test console runs custom firmware (4.93 CEX, Cobra 8.5, webMAN MOD) and the
discs and hardware belong to the operator. Even so, the console refused every
data read of the movie disc. That refusal is the finding.

---

## 1. Background: the stack and the players

A PS3 has three privilege layers relevant here:

| Layer | Role |
|-------|------|
| **lv1** | A hypervisor below the OS. Owns the physical devices, including the Blu-ray drive, and enforces access policy. |
| **lv2** | The GameOS kernel. Exposes storage to software through numbered syscalls. |
| **User process** | Games, the XMB, and — on CFW — homebrew apps like this one. |

The Blu-ray drive is addressed as a storage device (`BDVD`, device id
`0x101000000000006`). Software talks to it through a small set of lv2 syscalls:
`open` (600), `close` (601), `read` (602), `get_device_info` (609), and a
command passthrough, `execute_device_command` (616), used to send raw ATAPI/SCSI
packets such as INQUIRY and READ CAPACITY.

Discs carry a **device type**. A pressed PS3 game disc, a DVD, a data BD-R, and
a **commercial movie disc (BD-Video, protected by AACS)** are all distinct
types, and the system treats them differently. The movie type is the one under
study.

---

## 2. The trust boundary in one sentence

> On this console, the **raw sectors of a commercial movie disc can be read only
> by the system's own authenticated Blu-ray player** — not by a game, and not by
> a homebrew app, even one running with custom-firmware privileges.

The important part for a security class: that rule is **not enforced in the
application, and not even in the parts of the OS a homebrew app can reach.** It
sits at and below lv2. So "I have CFW, therefore I have full access" is false —
CFW widens what runs in the *user* layer, but it does not by itself hand a user
process the movie-disc read path that the licensed player uses.

---

## 3. Method: black-box boundary mapping

The approach is standard reconnaissance: from inside an unprivileged-ish vantage
(a homebrew app), send only **safe, read-class operations** and record, for
each, whether the system **answers**, **refuses**, or **silently blocks** it.
Nothing that writes, erases, or reconfigures the drive was used.

Operations exercised:

- `get_device_info` (609) — identification only.
- `open` / `close` (600 / 601).
- ATAPI status/identification via passthrough (616): TEST UNIT READY, INQUIRY,
  READ CAPACITY, REQUEST SENSE, GET_DEVICE_TYPE.
- `read` (602) — the actual data-read path.
- ATAPI `READ(10)` / `READ(12)` via passthrough — an alternate data-read path.

Each probe ran in an automated loop that builds the app, deploys it to the
console over the LAN, launches it, and collects the console's logs, with no
operator at the machine. (Harness details are in `HANDOFF.md`; they aren't part
of the security finding.)

---

## 4. Findings: what answers vs. what is blocked

**The drive and the system happily *identify* the disc:**

| Probe | Result |
|-------|--------|
| `get_device_info` (609) | OK — reports a 2048-byte sector size and 23,780,192 sectors |
| `open` (600) | OK — returns a handle |
| TEST UNIT READY | OK (rc 0) |
| INQUIRY | OK — `SONY PS-SYSTEM 306R`, firmware `6241`, peripheral type `0x05` |
| READ CAPACITY | OK — 23,780,192 × 2048, matching the device-info value |
| REQUEST SENSE | OK (response `0x70`) |
| GET_DEVICE_TYPE | OK — returns **`0x40`**, the BD-Video (movie) type |

**But every attempt to read *data* is refused:**

| Probe | Result | Reading |
|-------|--------|---------|
| `read` (602) | `0x8001002F` (`CELL_ENXIO`, "no such device/address") | The storage read path reports the device as not available *for reading* |
| ATAPI `READ(10)` PIO & DMA | `0xFFFFFFFF` (−1), buffer untouched | — |
| ATAPI `READ(12)` PIO & DMA | `0xFFFFFFFF` (−1), buffer untouched | — |
| REQUEST SENSE after a failed read | sense key `0x00`, asc `0x00`, ascq `0x00` | **The drive reports no error** — meaning the read never reached the drive; something above it dropped it |

**And the disc-authentication entry point is closed to a non-system caller:**

| Probe | Result |
|-------|--------|
| disc auth (syscall 864, the arguments the system uses on insert) | `0x80010505` — refused for a process that isn't the authorized system process |

Two independent corroborations: the system never mounts a filesystem for the
disc (`/dev_bdvd` is empty), and the firmware's own UI tags the drive as holding
a `BDV` (BD-Video) disc rather than a readable volume.

---

## 5. Why this is interesting for security

1. **A trust boundary enforced below the OS.** The clean-sense result is the
   teachable moment: the read didn't fail *at the drive*, it was filtered
   *before* reaching it. The enforcement point is deeper than the attacker's
   vantage, so no amount of retrying or reformatting the request at the user
   layer changes the outcome. This is defense-in-depth done correctly — the
   control lives on the right side of the boundary.

2. **"Identify but don't read."** Status and identification channels stay fully
   open (type, capacity, vendor, ready-state) while the data channel is closed.
   That's a deliberate design choice: software needs to *recognize* a movie disc
   (to hand it to the player, show cover art, etc.) without being able to
   *extract* it. For a class, it's a clean example of **separating the
   capability to identify from the capability to access.**

3. **Error codes as an oracle.** The three different failure signatures —
   `ENXIO` from the storage path, a bare `−1` with clean sense from the
   passthrough, and a distinct `0x80010505` from the auth call — each leak
   *where* in the stack the request died. Mapping those codes is how you locate
   a boundary from outside without ever crossing it. (It also shows the defender
   leaking a little structural information through distinguishable errors — worth
   discussing both ways.)

4. **CFW ≠ ring-0-over-everything.** A common misconception is that custom
   firmware means "the user controls the whole machine." This case shows a
   privilege the *user* layer still doesn't hold: the movie-disc read path is
   reserved for a specific authenticated system component, and the auth gate
   checks the *caller's* identity, not just the request.

5. **Contrast class: the protection is type-specific.** PS3 game discs are a
   different device type and *are* readable by the open-source dumping tools;
   the movie gate is specific to the AACS/BD-Video type. The protection isn't
   "the drive is locked," it's "this *content class* is policy-gated." Good
   material for a threat-model exercise: enumerate what each disc type exposes.

---

## 6. The protection model (why it's built this way)

Commercial Blu-ray movies are protected by **AACS**, a licensing and encryption
scheme. A compliant player holds device keys and is licensed to decrypt; the
disc's content is encrypted at rest. The PS3 ships as a licensed player.

The console layers a second control *underneath* the encryption: it won't even
hand the **ciphertext** to arbitrary software. So an attacker who somehow
obtained keys still couldn't trivially pull the encrypted stream through the
normal storage API, and software that only wants the raw bytes can't get them
either. Encryption protects the content; the read gate protects the *channel*.
Two independent controls, so defeating one is not enough — the essence of
defense-in-depth.

This is also why "I own the disc and the hardware" doesn't translate into "the
console will read it for me": ownership isn't the thing being checked. The gate
checks *which component is asking*, and reserves the movie-read path for the
licensed player regardless of who owns the disc.

---

## 7. Where the analysis stops

The boundary was located, characterized, and explained **without crossing it**.
Going further would mean modifying the system software specifically to remove the
content-class read gate — i.e., building a circumvention of a commercial
copy-protection measure. That's outside the scope of this write-up by design:
the interesting security content is the boundary and the model, both of which are
fully covered above, and neither of which requires defeating anything.

For completeness in a classroom: the legitimate way to study or back up the
*content* of a disc you own is with general-purpose optical hardware and the
standard tooling for it, which is a different exercise from probing this
console's trust boundary.

---

## 8. References (public sources)

- **Cobra/Mamba** `stage2/storage_ext.c` — the firmware's own disc-type query
  (`get_disc_type`, which issues the same GET_DEVICE_TYPE used here) and disc-auth
  hook (`emu_disc_auth`, syscall 864). Illustrates where the system itself places
  these operations. (github.com/aldostools/Mamba)
- **ManaGunZ**, **IRISMAN**, **webMAN MOD** — open-source disc tools whose dumpers
  handle *game* discs and stop short of movie discs, corroborating the type-specific
  boundary. (github.com/Zarh/ManaGunZ, github.com/aldostools)
- **Linux `ps3rom.c`** (OtherOS era) — shows data reads routed through the storage
  read path, with ATAPI passthrough subject to lv1 policy. (kernel source,
  drivers/scsi/ps3rom.c)
- **This project's `updates.md`** — the raw probe logs for hardware runs 9–13,
  from which the result tables above are taken.

Syscall numbers and the device-info layout were cross-checked against RPCS3's
syscall table and PS3HEN's headers; `psdevwiki` was not used (it refuses
automated access).
