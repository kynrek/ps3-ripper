#include "disc_reader.h"
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <malloc.h>
#include "lv2_storage.h"

#define FILE_SECTOR_SIZE 2048u
#define KIND_FILE 0
#define KIND_BD   1

/* BD reads go through an internal aligned bounce buffer, at most this many
 * sectors per command (256 KiB: the read size webMAN's rawseciso uses on real
 * consoles). Callers' buffers can be any size and alignment. */
#define BD_SECTOR_SIZE      2048u
#define BD_MAX_PER_READ     128u
#define BD_BOUNCE_ALIGN     128u
/* ATAPI READ(12) starts with this many sectors per command; on a failure the
 * chunk is halved (down to 1) and the smaller size is kept from then on. */
#define BD_ATAPI_START_CHUNK 32u
/* Largest plausible disc: 128 GB BDXL = 62.5 M sectors. Anything bigger means
 * the device-info layout is not what we expect. */
#define BD_MAX_SECTORS      (64ull * 1024 * 1024)

struct disc_reader {
    int kind;
    int fd;                    /* file backend */
    uint32_t bd_handle;        /* BD backend */
    int bd_open;
    uint8_t *bounce;
    uint32_t bd_chunk;         /* current ATAPI sectors per command */
    uint8_t rd_op;             /* ATAPI read opcode in use: 0xA8 or 0x28 */
    uint32_t rd_proto;         /* ATAPI transfer protocol in use */
    int use_602;               /* 1: read with syscall 602 instead of ATAPI */
    disc_info_t info;
};

/* ------------------------------------------------------------ file backend */

static int file_open(disc_reader_t *d, const char *path) {
    d->fd = open(path, O_RDONLY);
    if (d->fd < 0) {
        log_error("[DISC] Cannot open image %s (errno %d)", path, errno);
        return -1;
    }
    off_t size = lseek(d->fd, 0, SEEK_END);
    if (size < 0) {
        log_error("[DISC] Cannot size %s (errno %d)", path, errno);
        close(d->fd);
        return -1;
    }
    if (size % FILE_SECTOR_SIZE)
        log_error("[DISC] %s is not a whole number of %u-byte sectors; last %lld bytes ignored",
                  path, FILE_SECTOR_SIZE, (long long)(size % FILE_SECTOR_SIZE));
    d->kind = KIND_FILE;
    d->info.sector_size = FILE_SECTOR_SIZE;
    d->info.total_sectors = (uint64_t)size / FILE_SECTOR_SIZE;
    d->info.backend = "file";
    return 0;
}

static int file_read(disc_reader_t *d, uint64_t lba, uint32_t count, void *buf, uint32_t *got) {
    *got = 0;
    if (lseek(d->fd, (off_t)(lba * d->info.sector_size), SEEK_SET) < 0) return -1;
    size_t want = (size_t)count * d->info.sector_size, have = 0;
    while (have < want) {
        ssize_t n = read(d->fd, (uint8_t *)buf + have, want - have);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        have += (size_t)n;
    }
    *got = (uint32_t)(have / d->info.sector_size);
    return *got == count ? 0 : -1;
}

/* -------------------------------------------------------------- BD backend */

/* Only the read-class syscalls in lv2_storage.h are used here (get_device_info,
 * open, read, close) and only on LV2_STORAGE_BDVD_DRIVE. See that header for
 * the sources. */
#ifdef OSAL_POSIX
static int bd_open(disc_reader_t *d) {
    (void)d;
    log_error("[DISC] The Blu-ray drive is only available on the PS3 build");
    return -1;
}
static int bd_read(disc_reader_t *d, uint64_t lba, uint32_t count, void *buf, uint32_t *got) {
    (void)d; (void)lba; (void)count; (void)buf; *got = 0;
    return -1;
}
static void bd_close(disc_reader_t *d) { (void)d; }
#else
static uint64_t be64_at(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}
static uint32_t be32_at(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void log_info_dump(const uint8_t *info) {
    char line[3 * 16 + 1];
    for (unsigned off = 0; off < LV2_STORAGE_INFO_SIZE; off += 16) {
        for (unsigned i = 0; i < 16; i++)
            snprintf(line + 3 * i, 4, "%02x ", info[off + i]);
        log_info("[DISC]   info+0x%02x: %s", off, line);
    }
}

/* ------------------------------------------- ATAPI passthrough (read-only) */

/* The ONLY caller of syscall 616. Every command must be on this allowlist:
 * TEST UNIT READY carries no data; the rest transfer device -> memory only.
 * Nothing that writes, ejects, changes drive modes or exchanges keys. */
static int atapi_opcode_allowed(uint8_t op, uint32_t proto, uint32_t dir, uint32_t len) {
    if (op == 0x00)                                         /* TEST UNIT READY */
        return proto == LV2_ATAPI_NON_DATA_PROTO && len == 0;
    if (dir != LV2_ATAPI_DIR_READ || len == 0) return 0;
    if (proto != LV2_ATAPI_PIO_DATA_IN_PROTO && proto != LV2_ATAPI_DMA_PROTO) return 0;
    switch (op) {
    case 0x03:  /* REQUEST SENSE */
    case 0x12:  /* INQUIRY */
    case 0x25:  /* READ CAPACITY(10) */
    case 0x28:  /* READ(10) */
    case 0xA8:  /* READ(12) */
        return 1;
    default:
        return 0;
    }
}

static s32 atapi_send(disc_reader_t *d, const uint8_t *cdb, unsigned cdb_len,
                      void *buf, uint32_t len, uint32_t proto, uint32_t dir) {
    if (cdb_len == 0 || cdb_len > 12 || !atapi_opcode_allowed(cdb[0], proto, dir, len)) {
        log_error("[DISC] ATAPI opcode 0x%02x (proto %u dir %u len %u) is not on the "
                  "read-only allowlist; not sent", cdb[0], proto, dir, len);
        return -1;
    }
    if (len > BD_MAX_PER_READ * BD_SECTOR_SIZE) return -1;   /* bounce buffer size */
    struct lv2_atapi_cmnd_block cmd;
    memset(&cmd, 0, sizeof cmd);
    memcpy(cmd.pkt, cdb, cdb_len);
    cmd.pktlen = 12;
    cmd.blocks = len ? 1 : 0;
    cmd.block_size = len;
    cmd.proto = proto;
    cmd.in_out = dir;
    return lv2_storage_atapi_raw(d->bd_handle, &cmd, len ? buf : NULL);
}

static s32 atapi_data_in(disc_reader_t *d, const uint8_t *cdb, unsigned cdb_len, uint32_t len) {
    memset(d->bounce, 0, len);
    return atapi_send(d, cdb, cdb_len, d->bounce, len,
                      LV2_ATAPI_PIO_DATA_IN_PROTO, LV2_ATAPI_DIR_READ);
}

static void atapi_log_sense(disc_reader_t *d, const char *what) {
    const uint8_t cdb[6] = { 0x03, 0, 0, 0, 18, 0 };
    s32 rc = atapi_data_in(d, cdb, sizeof cdb, 18);
    if (rc != 0) {
        log_error("[DISC]   (%s) REQUEST SENSE also failed: rc 0x%08x", what, (unsigned)rc);
        return;
    }
    const uint8_t *s = d->bounce;
    log_error("[DISC]   (%s) sense: key 0x%x asc 0x%02x ascq 0x%02x (resp 0x%02x)",
              what, s[2] & 0x0f, s[12], s[13], s[0]);
}

static s32 atapi_test_unit_ready(disc_reader_t *d) {
    /* Exactly as ManaGunZ bd.c test_unit_ready: 6 zero bytes, non-data. */
    const uint8_t cdb[6] = { 0, 0, 0, 0, 0, 0 };
    return atapi_send(d, cdb, sizeof cdb, NULL, 0, LV2_ATAPI_NON_DATA_PROTO, LV2_ATAPI_DIR_WRITE);
}

static void atapi_log_inquiry(disc_reader_t *d) {
    const uint8_t cdb[6] = { 0x12, 0, 0, 0, 36, 0 };
    s32 rc = atapi_data_in(d, cdb, sizeof cdb, 36);
    if (rc != 0) { log_error("[DISC] INQUIRY failed: rc 0x%08x", (unsigned)rc); return; }
    char vendor[9], product[17], rev[5];
    memcpy(vendor, d->bounce + 8, 8);   vendor[8] = 0;
    memcpy(product, d->bounce + 16, 16); product[16] = 0;
    memcpy(rev, d->bounce + 32, 4);     rev[4] = 0;
    for (char *p = vendor; *p; p++) if (*p < 32 || *p > 126) *p = '.';
    for (char *p = product; *p; p++) if (*p < 32 || *p > 126) *p = '.';
    for (char *p = rev; *p; p++) if (*p < 32 || *p > 126) *p = '.';
    log_info("[DISC] Drive: \"%s\" \"%s\" rev \"%s\" (type 0x%02x)", vendor, product, rev,
             d->bounce[0] & 0x1f);
}

/* Returns the sector count (last LBA + 1), or 0 on failure. */
static uint64_t atapi_read_capacity(disc_reader_t *d, uint32_t *block_len) {
    const uint8_t cdb[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    s32 rc = atapi_data_in(d, cdb, sizeof cdb, 8);
    if (rc != 0) {
        log_error("[DISC] READ CAPACITY failed: rc 0x%08x", (unsigned)rc);
        atapi_log_sense(d, "read capacity");
        return 0;
    }
    *block_len = be32_at(d->bounce + 4);
    return (uint64_t)be32_at(d->bounce) + 1;
}

/* READ(12) (0xA8) or READ(10) (0x28) of n sectors at lba into d->bounce. */
static s32 atapi_read_with(disc_reader_t *d, uint8_t op, uint32_t proto, uint64_t lba, uint32_t n) {
    uint8_t cdb[12];
    memset(cdb, 0, sizeof cdb);
    cdb[0] = op;
    cdb[2] = (uint8_t)(lba >> 24); cdb[3] = (uint8_t)(lba >> 16);
    cdb[4] = (uint8_t)(lba >> 8);  cdb[5] = (uint8_t)lba;
    if (op == 0xA8) {
        cdb[6] = (uint8_t)(n >> 24); cdb[7] = (uint8_t)(n >> 16);
        cdb[8] = (uint8_t)(n >> 8);  cdb[9] = (uint8_t)n;
    } else {
        cdb[7] = (uint8_t)(n >> 8);  cdb[8] = (uint8_t)n;
    }
    return atapi_send(d, cdb, op == 0xA8 ? 12 : 10, d->bounce, n * BD_SECTOR_SIZE,
                      proto, LV2_ATAPI_DIR_READ);
}

static s32 atapi_read(disc_reader_t *d, uint64_t lba, uint32_t n) {
    return atapi_read_with(d, d->rd_op, d->rd_proto, lba, n);
}

/* Hardware run 10: READ(12) with PIO data-in returned rc -1 while sense stayed
 * clean (the drive saw no error). Try each read variant once on one sector
 * and keep the first that works. All of them are read-only. */
static s32 try_602(disc_reader_t *d, uint64_t lba, const char *when) {
    uint32_t nread = 0;
    memset(d->bounce, 0, BD_SECTOR_SIZE);
    s32 rc = lv2_storage_read(d->bd_handle, 0, lba, 1, d->bounce, &nread, 0);
    log_info("[DISC] syscall 602 read at lba %llu %s: rc 0x%08x, nread %u, data %02x %02x %02x %02x %02x %02x",
             (unsigned long long)lba, when, (unsigned)rc, nread, d->bounce[0], d->bounce[1],
             d->bounce[2], d->bounce[3], d->bounce[4], d->bounce[5]);
    return rc;
}

static void log_device_type(disc_reader_t *d, const char *when) {
    uint32_t type = 0;
    s32 rc = lv2_storage_get_device_type(d->bd_handle, &type);
    log_info("[DISC] GET_DEVICE_TYPE %s: rc 0x%08x, type 0x%x%s", when, (unsigned)rc,
             (unsigned)type, type == 0x40 ? " (BD-ROM movie)" : type == 0xFF71 ? " (PS3 game BD)" : "");
}

/* Returns 0 if some ATAPI read variant works. */
static int atapi_pick_read_variant(disc_reader_t *d, uint64_t lba) {
    static const struct { uint8_t op; uint32_t proto; const char *name; } v[] = {
        { 0xA8, LV2_ATAPI_PIO_DATA_IN_PROTO, "READ(12) PIO" },
        { 0xA8, LV2_ATAPI_DMA_PROTO,         "READ(12) DMA" },
        { 0x28, LV2_ATAPI_PIO_DATA_IN_PROTO, "READ(10) PIO" },
        { 0x28, LV2_ATAPI_DMA_PROTO,         "READ(10) DMA" },
    };
    d->rd_op = v[0].op;
    d->rd_proto = v[0].proto;
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) {
        s32 rc = atapi_read_with(d, v[i].op, v[i].proto, lba, 1);
        const uint8_t *b = d->bounce;
        log_info("[DISC] Read variant %s at lba %llu: rc 0x%08x, data %02x %02x %02x %02x %02x %02x",
                 v[i].name, (unsigned long long)lba, (unsigned)rc, b[0], b[1], b[2], b[3], b[4], b[5]);
        if (rc == 0) {
            d->rd_op = v[i].op;
            d->rd_proto = v[i].proto;
            log_info("[DISC] Using %s", v[i].name);
            return 0;
        }
    }
    log_error("[DISC] No ATAPI read variant worked");
    return -1;
}

static int bd_open(disc_reader_t *d) {
    /* 1. Device info by id, before opening (as rawseciso does). The buffer is
     *    larger than the documented 0x40 bytes in case the kernel writes more. */
    uint8_t *info = memalign(16, LV2_STORAGE_INFO_BUF);
    if (!info) return -1;
    memset(info, 0, LV2_STORAGE_INFO_BUF);
    s32 rc = lv2_storage_get_device_info(LV2_STORAGE_BDVD_DRIVE, info);
    if (rc != 0) {
        log_error("[DISC] BD get_device_info failed: rc 0x%08x (no disc, or not permitted?)",
                  (unsigned)rc);
        free(info);
        return -1;
    }
    char label[33];
    for (int i = 0; i < 32; i++) {
        unsigned char c = info[i];
        label[i] = (c >= 32 && c < 127) ? (char)c : (c ? '.' : 0);
    }
    label[32] = 0;
    uint64_t sectors = be64_at(info + LV2_STORAGE_INFO_COUNT_OFF);
    uint32_t ssize = be32_at(info + LV2_STORAGE_INFO_SIZE_OFF);
    log_info("[DISC] BD device info: label \"%s\", %llu sectors x %u bytes",
             label, (unsigned long long)sectors, ssize);
    log_info_dump(info);
    free(info);

    if (ssize != BD_SECTOR_SIZE) {
        log_error("[DISC] Unexpected BD sector size %u (expected %u); refusing to read",
                  ssize, BD_SECTOR_SIZE);
        return -1;
    }
    if (sectors == 0) {
        log_error("[DISC] BD drive reports 0 sectors: is a disc inserted?");
        return -1;
    }
    if (sectors > BD_MAX_SECTORS) {
        log_error("[DISC] BD sector count %llu is implausible; device info layout may "
                  "differ from the documented one, refusing to read",
                  (unsigned long long)sectors);
        return -1;
    }

    /* 2. Open. Extra arguments 0, as the real-console callers do. */
    uint32_t handle = 0;
    rc = lv2_storage_open(LV2_STORAGE_BDVD_DRIVE, 0, &handle, 0);
    if (rc != 0) {
        log_error("[DISC] BD storage_open failed: rc 0x%08x", (unsigned)rc);
        return -1;
    }
    d->bounce = memalign(BD_BOUNCE_ALIGN, BD_MAX_PER_READ * BD_SECTOR_SIZE);
    if (!d->bounce) {
        lv2_storage_close(handle);
        return -1;
    }
    d->kind = KIND_BD;
    d->bd_handle = handle;
    d->bd_open = 1;
    d->bd_chunk = BD_ATAPI_START_CHUNK;

    /* 3. Talk to the drive over ATAPI (syscall 602 returns ENXIO for the BD
     *    drive on hardware, run 9). Same order as ManaGunZ: open, then TEST
     *    UNIT READY first. */
    s32 tur = atapi_test_unit_ready(d);
    log_info("[DISC] TEST UNIT READY: rc 0x%08x", (unsigned)tur);
    if (tur != 0) atapi_log_sense(d, "test unit ready");
    atapi_log_inquiry(d);
    uint32_t blen = 0;
    uint64_t cap = atapi_read_capacity(d, &blen);
    if (cap) {
        log_info("[DISC] READ CAPACITY: %llu sectors x %u bytes (device info said %llu)",
                 (unsigned long long)cap, blen, (unsigned long long)sectors);
        if (blen == BD_SECTOR_SIZE && cap <= BD_MAX_SECTORS && cap != sectors) {
            log_info("[DISC] Using the drive's capacity");
            sectors = cap;
        }
    }
    log_device_type(d, "after open");
    if (atapi_pick_read_variant(d, 16) != 0) {
        /* ATAPI reads were refused; also try the lv2 storage read path (602).
         * Both are read-only. */
        try_602(d, 16, "after ATAPI setup");
        /* Hardware runs 9-13: every read is refused before reaching the drive
         * on a BD movie disc (type 0x40). As an experiment we re-run the disc
         * authentication the XMB performs on insert (864, func 0x5004, param
         * 0x29; see lv2_storage.h) and retry. On run 13 the console REFUSED
         * this with rc 0x80010505 (allowed only for a system process), so this
         * is NOT a working path -- it is kept here, in context, for Hermes to
         * inspect. Other media (PS3 game disc, DVD, data disc) is untested. */
        s32 arc = lv2_disc_auth_bd();
        log_info("[DISC] disc auth (864, 0x5004, 0x29): rc 0x%08x", (unsigned)arc);
        log_device_type(d, "after disc auth");
        if (try_602(d, 16, "after disc auth") == 0) {
            d->use_602 = 1;
            log_info("[DISC] Using syscall 602 reads");
        } else {
            atapi_pick_read_variant(d, 16);
        }
    }

    d->info.sector_size = BD_SECTOR_SIZE;
    d->info.total_sectors = sectors;
    d->info.backend = d->use_602 ? "bd-lv2" : "bd-atapi";
    return 0;
}

static s32 read_602(disc_reader_t *d, uint64_t lba, uint32_t n) {
    uint32_t nread = 0;
    s32 rc = lv2_storage_read(d->bd_handle, 0, lba, n, d->bounce, &nread, 0);
    return (rc == 0 && nread != n) ? -1 : rc;
}

static int bd_read(disc_reader_t *d, uint64_t lba, uint32_t count, void *buf, uint32_t *got) {
    *got = 0;
    while (*got < count) {
        uint32_t n = count - *got;
        if (n > d->bd_chunk) n = d->bd_chunk;
        uint64_t at = lba + *got;
        s32 rc = d->use_602 ? read_602(d, at, n) : atapi_read(d, at, n);
        if (rc != 0) {
            log_error("[DISC] %s at lba %llu x %u sectors failed: rc 0x%08x",
                      d->use_602 ? "602 read" : "ATAPI read", (unsigned long long)at, n, (unsigned)rc);
            if (!d->use_602) atapi_log_sense(d, "read");
            if (n > 1) {                         /* try smaller commands */
                d->bd_chunk = n / 2;
                log_info("[DISC] Retrying with %u sectors per command", d->bd_chunk);
                continue;
            }
            return -1;
        }
        memcpy((uint8_t *)buf + (size_t)*got * BD_SECTOR_SIZE, d->bounce,
               (size_t)n * BD_SECTOR_SIZE);
        *got += n;
    }
    return 0;
}

static void bd_close(disc_reader_t *d) {
    if (d->bd_open) {
        s32 rc = lv2_storage_close(d->bd_handle);
        if (rc != 0) log_error("[DISC] BD storage_close: rc 0x%08x", (unsigned)rc);
        d->bd_open = 0;
    }
    free(d->bounce);
    d->bounce = NULL;
}
#endif

/* ---------------------------------------------------------------- dispatch */

int disc_open(disc_reader_t **out, const char *source) {
    *out = NULL;
    if (!source || !*source) { log_error("[DISC] No source given"); return -1; }
    disc_reader_t *d = calloc(1, sizeof *d);
    if (!d) return -1;
    d->fd = -1;
    int rc = strcmp(source, DISC_BD_SOURCE) == 0 ? bd_open(d) : file_open(d, source);
    if (rc != 0) { free(d); return -1; }
    log_info("[DISC] Opened %s (%s): %llu sectors x %u bytes = %llu MiB", source, d->info.backend,
             (unsigned long long)d->info.total_sectors, d->info.sector_size,
             (unsigned long long)((d->info.total_sectors * d->info.sector_size) >> 20));
    *out = d;
    return 0;
}

int disc_get_info(disc_reader_t *d, disc_info_t *info) {
    if (!d || !info) return -1;
    *info = d->info;
    return 0;
}

int disc_read_sectors(disc_reader_t *d, uint64_t lba, uint32_t count, void *buf, uint32_t *got) {
    uint32_t dummy;
    if (!got) got = &dummy;
    *got = 0;
    if (!d || !buf || count == 0) return -1;
    if (lba >= d->info.total_sectors || count > d->info.total_sectors - lba) {
        log_error("[DISC] Read past end: lba %llu + %u > %llu", (unsigned long long)lba, count,
                  (unsigned long long)d->info.total_sectors);
        return -1;
    }
    return d->kind == KIND_BD ? bd_read(d, lba, count, buf, got)
                              : file_read(d, lba, count, buf, got);
}

void disc_close(disc_reader_t *d) {
    if (!d) return;
    if (d->kind == KIND_BD) bd_close(d);
    if (d->fd >= 0) close(d->fd);
    free(d);
}
