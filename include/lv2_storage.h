#ifndef LV2_STORAGE_H
#define LV2_STORAGE_H
/* READ-ONLY lv2 storage syscalls for raw Blu-ray sector access (PS3 build only).
 *
 * ONLY these syscalls may ever be called: open (600), close (601), read (602),
 * get_device_info (609), and execute_device_command (616) for ATAPI
 * passthrough. 616 is reachable ONLY through atapi_send() in disc_reader.c,
 * which enforces an allowlist of read-only ATAPI opcodes with data direction
 * device->memory (user decision 2026-12-01: "do option 2", raw reads via ATAPI
 * as ManaGunZ does, because syscall 602 returns ENXIO for the BD drive).
 * Do NOT add write (603), async write (607) or region/ACL calls: a write-class
 * call can damage the console. 604 (send_device_command) is used ONLY through
 * lv2_storage_get_device_type() (the fixed read-only GET_DEVICE_TYPE query).
 * 864 (disc auth) is used ONLY through lv2_disc_auth_bd() with the exact
 * (0x5004, 0x29) arguments the XMB itself uses on disc insert; the console
 * refuses it for a non-system process (hardware run 13: 0x80010505), so it is
 * kept only as a documented experiment for Hermes to inspect, NOT a working
 * path. Do NOT widen its arguments, and do NOT add other device ids:
 * BDVD_DRIVE is the only device this program may open.
 *
 * Sources (cross-checked 2026-12-01; psdevwiki was not used):
 *  - Syscall numbers: RPCS3 rpcs3/Emu/Cell/lv2/lv2.cpp, g_ppu_syscall_table
 *    ("BIND_SYSC(sys_storage_open), //600 (0x258) ROOT" ... "//609 (0x261)"),
 *    and PS3HEN lv2/include/lv2/syscall.h ("#define SYS_STORAGE_OPEN 600" ...
 *    "#define SYS_STORAGE_GET_DEVICE_INFO 609"). They agree for 600-619.
 *  - Prototypes and argument order: webMAN-MOD _Projects_/rawseciso/storage.h
 *    and cobra/storage.h (code that runs on real consoles), RPCS3
 *    Emu/Cell/lv2/sys_storage.h. Real-console call sites (rawseciso main.c)
 *    pass 0 for open's two extra arguments and for read's mode and flags.
 *  - BD device id 0x101000000000006 ("BDVD_DRIVE"): identical in webMAN-MOD,
 *    RPCS3 and PS3HEN.
 *  - Device info layout (what syscall 609 returns to a user process):
 *    webMAN-MOD sys_device_info_t and RPCS3 StorageDeviceInfo agree:
 *    char label[32] @0x00, u32 @0x20, u32 @0x24, u64 sector_count @0x28,
 *    u32 sector_size @0x30, u32 @0x34, u8[8] @0x38 (0x40 bytes, big-endian
 *    like everything on the PPU). PS3HEN's kernel-internal struct differs, so
 *    callers must pass an oversized buffer and sanity-check the values.
 *  See updates.md "Raw Blu-ray backend" for the full notes. */

#ifndef OSAL_POSIX
#include <ppu-lv2.h>
#include <ppu-types.h>

#define LV2_STORAGE_BDVD_DRIVE      0x101000000000006ULL
#define LV2_STORAGE_INFO_SIZE       0x40        /* documented struct size */
#define LV2_STORAGE_INFO_BUF        0x100       /* what we actually pass */
#define LV2_STORAGE_INFO_COUNT_OFF  0x28        /* u64 sector_count */
#define LV2_STORAGE_INFO_SIZE_OFF   0x30        /* u32 sector_size */

/* 600: open a storage device by id. Writes a u32 handle. */
LV2_SYSCALL lv2_storage_open(u64 device_id, u64 unk, u32 *handle, u64 unk2)
{
    lv2syscall4(600, device_id, unk, (u64)handle, unk2);
    return_to_user_prog(s32);
}

/* 601: close a handle returned by lv2_storage_open. */
LV2_SYSCALL lv2_storage_close(u32 handle)
{
    lv2syscall1(601, handle);
    return_to_user_prog(s32);
}

/* 602: read sector_count sectors starting at start_sector into buf;
 * *nread = sectors actually read. mode and flags: 0 (as rawseciso). */
LV2_SYSCALL lv2_storage_read(u32 handle, u64 mode, u64 start_sector, u32 sector_count,
                             void *buf, u32 *nread, u64 flags)
{
    lv2syscall7(602, handle, mode, start_sector, sector_count, (u64)buf, (u64)nread, flags);
    return_to_user_prog(s32);
}

/* 609: device info by id (no handle needed). buf must be at least
 * LV2_STORAGE_INFO_BUF bytes. */
LV2_SYSCALL lv2_storage_get_device_info(u64 device_id, void *buf)
{
    lv2syscall2(609, device_id, (u64)buf);
    return_to_user_prog(s32);
}

/* 604 with STORAGE_COMMAND_GET_DEVICE_TYPE (0x11) only: a read-only query.
 * Same call Cobra/Mamba's get_disc_type() makes (indata 0x01010000, 4-byte
 * answer). Known answers (Mamba lv2/include/lv2/storage.h): 0x40 BD-ROM
 * (movie), 0xFF71 PS3 game BD, 0x10 DVD, 0x08 CD. */
#define LV2_STORAGE_CMD_GET_DEVICE_TYPE 0x11
LV2_SYSCALL lv2_storage_get_device_type(u32 handle, u32 *type)
{
    u32 indata = 0x01010000;
    lv2syscall7(604, handle, LV2_STORAGE_CMD_GET_DEVICE_TYPE, (u64)&indata, sizeof indata,
                (u64)type, sizeof *type, 0);
    return_to_user_prog(s32);
}

/* 864 (sys_ss disc auth), func 0x5004 / param 0x29: the disc authentication
 * the XMB runs when a disc is inserted (source: Mamba stage2/storage_ext.c
 * emu_disc_auth). The console REFUSED this for our process on hardware run 13
 * (rc 0x80010505 — allowed only for a system process), so it is NOT a working
 * read path; kept for reference/inspection. No other func/param may be used. */
LV2_SYSCALL lv2_disc_auth_bd(void)
{
    lv2syscall2(864, 0x5004, 0x29);
    return_to_user_prog(s32);
}

/* ---- ATAPI passthrough (syscall 616, command 1) ----
 * Source: ManaGunZ MGZ/source/bd/storage.h (struct lv2_atapi_cmnd_block,
 * sys_storage_init_atapi_cmnd, sys_storage_send_atapi_command) and bd.c
 * (do_cdb, test_unit_ready, read_pic). 616 is SYS_STORAGE_EXECUTE_DEVICE_COMMAND
 * in both RPCS3's syscall table and PS3HEN's syscall.h. */
#define LV2_STORAGE_SEND_ATAPI_COMMAND 1

struct lv2_atapi_cmnd_block {
    u8  pkt[32];        /* packet command block */
    u32 pktlen;         /* 12 for ATAPI */
    u32 blocks;
    u32 block_size;     /* transfer size is block_size * blocks */
    u32 proto;          /* transfer mode */
    u32 in_out;         /* transfer direction */
    u32 unknown;
} __attribute__((packed));

#define LV2_ATAPI_NON_DATA_PROTO    0
#define LV2_ATAPI_PIO_DATA_IN_PROTO 1
#define LV2_ATAPI_DMA_PROTO         3
#define LV2_ATAPI_DIR_WRITE         0   /* memory -> device: only ManaGunZ's
                                           TEST UNIT READY (no data) uses it */
#define LV2_ATAPI_DIR_READ          1   /* device -> memory */

/* Do not call directly: use atapi_send() in disc_reader.c (opcode allowlist). */
LV2_SYSCALL lv2_storage_atapi_raw(u32 handle, struct lv2_atapi_cmnd_block *cmd, void *buf)
{
    u64 tag = 0;
    lv2syscall7(616, handle, LV2_STORAGE_SEND_ATAPI_COMMAND, (u64)cmd,
                sizeof(struct lv2_atapi_cmnd_block), (u64)buf, cmd->block_size, (u64)&tag);
    return_to_user_prog(s32);
}
#endif /* !OSAL_POSIX */

#endif
