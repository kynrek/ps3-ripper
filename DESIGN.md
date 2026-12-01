# PS3 Disc Ripper & Streamer - Design Document

## Overview
A custom PS3 homebrew application for CFW consoles that rips DVDs and Blu-rays, decrypts the content using hardware/SPU acceleration, and streams the resulting ISO directly to a network server (`r720`) via NFS/SMB.

## Architecture

### 1. Hardware Interface Layer
- **Optical Drive Access:** Utilizes low-level syscalls or a library to access the raw sector data from the Blu-ray/DVD drive.
- **Decryption Engine:** 
    - **Hardware Acceleration:** Interfaces with the PS3's dedicated AES/DES hardware decoders.
    - **SPU Fallback:** Implements high-performance SPU-based decryption for sectors/keys not handled by hardware.

### 2. Processing Pipeline (The "Rip Loop")
1.  **Initialization:** 
    - Detect disc type (DVD vs BD).
    - Read disc metadata (Volume ID, Filesystem type).
    - Establish network connection to `r720`.
2.  **Sector Read:** Request raw sector block from optical drive.
3.  **Decryption:** Pass sector block through the Decryption Engine.
4.  **ISO Formatting:** Wrap decrypted sectors into an ISO 9660/UDF compliant stream.
5.  **Network Stream:** Send the formatted stream to the `r720` server.

### 3. Network Layer
- **Protocol:** NFS (preferred for speed and low overhead) or SMB.
- **Target:** `r720` (192.168.1.9).
- **Implementation:** Lightweight NFS client implementation or integration with existing PS3 network stacks.

### 4. User Interface
- **Mode:** Minimalist UI (possibly web-based or via a simple LVGL-based menu).
- **Controls:** 
    - `Start Rip`
    - `Select Target Directory (on r720)`
    - `Progress Monitor (Speed, % Complete, ETA)`

## Implementation Phases

### Phase 1: Toolchain & Environment
- Establish the PS3 cross-compilation environment (`ps3dev` or similar).
- Verify basic "Hello World" deployment to a CFW console.

### Phase 2: Low-Level Prototyping
- Test raw sector reading from the drive.
- Test network write capabilities (streaming a dummy file to `r720`).

### Phase 3: Core Engine Development
- Integrate Decryption Engine.
- Implement the Rip Loop (Read -> Decrypt -> Stream).

### Phase 4: Refinement & Packaging
- Finalize ISO construction logic.
- Package as a `.pkg` for installation.
