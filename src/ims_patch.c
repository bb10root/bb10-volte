#include "ims_patch.h"
#include "sha256.h"
#include "sys_utils.h"
#include "thumb2_bl.h"
#include <sms_ack_shim_blob.h>

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/pathmgr.h>
#include <sys/stat.h>
#include <unistd.h>

#define SYSTEM_PATH "/radio/bin/ims_rrm"
#define PATH_BUF    (512 + 16)

/* Verified stock OS 10.3.3.3216 /radio/bin/ims_rrm SHA-256 digest:
 * 043d38b0f08cf6a9696ef405f3976679e32ff9ad943ec35294c3d3da69a12b67 */
static const unsigned char g_stock_os_3216_sha256[32] = {
    0x04, 0x3d, 0x38, 0xb0, 0xf0, 0x8c, 0xf6, 0xa9,
    0x69, 0x6e, 0xf4, 0x05, 0xf3, 0x97, 0x66, 0x79,
    0xe3, 0x2f, 0xf9, 0xad, 0x94, 0x3e, 0xc3, 0x52,
    0x94, 0xc3, 0xd3, 0xda, 0x69, 0xa1, 0x2b, 0x67
};

/* Verified stock OS 10.3.3.3216 /radio/bin/ims_rrm ELF32 layout for zero-growth SMS ACK shim. */
#define ELF_PHOFF            0x34U
#define ELF_PHENTSIZE        32U
#define ELF_PHNUM            9U
#define PHDR_RX_OFF          (ELF_PHOFF + 3U * ELF_PHENTSIZE) /* 0x94 */
#define PHDR_RW_OFF          (ELF_PHOFF + 4U * ELF_PHENTSIZE) /* 0xb4 */

#define RX_STOCK_FILESZ      0x450a58U
#define RX_SLACK_MAX         0x5a8U /* 0x450a58..0x451000 */
#define RW_FILE_OFF          0x451960U
#define RW_FILESZ            0x3eee0U
#define RW_STOCK_MEMSZ       0x5155cU
#define RW_PATCHED_MEMSZ     0x5198cU /* +0x430 bytes zero-init .bss at 0x4a2ec0 */

#define HOOK_RX_PC           0x2eeff2U
#define HOOK_TX_PC           0x2ee3c6U
#define SHIM_ENTRY_RX_VADDR  0x450a58U
#define SHIM_ENTRY_TX_VADDR  0x450a5cU

static const unsigned char g_stock_rx[4] = {0x29, 0xf7, 0x51, 0xf8};
static const unsigned char g_stock_tx[4] = {0xc7, 0xf6, 0xc5, 0xfc};

/* The home-domain site is only wanted when a carrier uses its own learned domain (sip-learned).
   With this off it is reverted to the stock bytes. */
int g_ims_patch_home_domain = 0;

/* The RTCP-bandwidth site is only wanted for carriers that ship data/rtcp-bw-<id>; otherwise it is reverted to the stock bytes. */
int g_ims_patch_rtcp_bw = 0;

enum
{
    PATCH_ALWAYS,
    PATCH_HOME,   /* only with g_ims_patch_home_domain */
    PATCH_RTCP,   /* only with g_ims_patch_rtcp_bw */
    PATCH_RETIRED /* shipped by 2.34-2.37, now always reverted to stock */
};

typedef struct
{
    size_t off;
    unsigned char from[2];
    unsigned char to[2];
    int use;
} patch_t;

static const patch_t patches[] = {
    /* SDP parser: an e= line it can't parse aborted the whole answer and hung up the call
       (Telus sends e=imsstirshaken@telus.com, valid per RFC 4566).
       `cbnz r0` becomes `b`, so the line is skipped. */
    {0x2086ae, {0x68, 0xb9}, {0x0d, 0xe0}, PATCH_ALWAYS},
    /* Remote numbers without a '+' were shown as user@host (Viettel national format).
       `beq` becomes `nop`, so the user part is always used. */
    {0xd9ffa, {0x08, 0xd0}, {0x00, 0xbf}, PATCH_ALWAYS},
    /* The SDP answer carried our own AMR/AMR-WB mode-set instead of the offered one.
       Telus offers mode-set=7 in an UPDATE and rejects 0,2,4,7 with 406, killing the call.
       ims_rrm can copy the offered mode-set, gated on AMR[WB].CopyRemoteModeSet, but only
       the '3GPP' scheme sets those to 1, and onMobileTechnologyChanged renames an unknown
       scheme ('3GPP' included) to 'Vodafone' first, so the gate always read its default 0.
       `movs r1, #0` becomes `movs r1, #1`: the default for AMR-WB, then AMR. */
    {0x24c6d8, {0x00, 0x21}, {0x01, 0x21}, PATCH_ALWAYS},
    {0x24c700, {0x00, 0x21}, {0x01, 0x21}, PATCH_ALWAYS},
    /* SDP b=RR/b=RS. Every SDP says b=RS:0 b=RR:0 (RTCP off); Telekom DE ends calls with
       503 (1:223) as soon as it sees our SDP, and its own offers carry b=RS:600 b=RR:2000.
       calcRtcpBandwidth (0x1d9ac8) first checks the RTCP period at this+0x608 and writes
       RR = RS = 0 when it is <= 0. The period is getInt("MediaDialog.PeriodSR", 1000) only if
       the media check at vtable +0x120 (0x1db26c) passes, else 0, and on these calls it is 0.
       `ble` becomes `nop`, so the scheme-3GPP formula always runs: RR = 3.75% and RS = 1.25%
       of AudioBandwidth * 1000. The non-3GPP branch divides by the period, so this stays
       per carrier (data/rtcp-bw-<id>), on carriers known to use scheme 3GPP. */
    {0x1d9b16, {0x55, 0xdd}, {0x00, 0xbf}, PATCH_RTCP},
    /* The formula reads "Updated.MediaDialog.AudioBandwidth", 0 at offer time. The literal
       read at 0x1d9b6e is moved 8 bytes on, to the string's own suffix
       "MediaDialog.AudioBandwidth" (41 from startup), giving b=RR:1537 b=RS:512. */
    {0x1d9c1c, {0xe7, 0x15}, {0xef, 0x15}, PATCH_RTCP},
    /* Per-carrier home domain. The setter (0x8d0ea) keeps the domain in the base slot +0x300
       with its source; while that source is 9 (IMSI/IMPU-derived) or 2 (@ims
       Home_network_domain_name), it only accepts a new value from source 7 or 9, so the
       carrier config always lost to the IMSI domain. `sub.w lr, r4, #9` becomes `#2`: the
       accepted pair is now 7 or 2, so the config replaces the IMSI domain whichever comes
       first and the IMSI domain can't take it back. The value stays in +0x300 with the stock
       write, so every reader agrees (the dial getter, the HomeDomain dump, registration). */
    {0x8d176, {0x09, 0x0e}, {0x02, 0x0e}, PATCH_HOME},
    /* 2.34-2.37 moved source 2 into the override slot +0x320 as source 7 instead. That left
       +0x300 empty, which code reading it directly can't handle: CoopVoce logged
       `HomeDomain[0]:` and looped on `route: INVALID to CELL` with no REGISTER. */
    {0x8d218, {0x07, 0x2c}, {0x02, 0x2c}, PATCH_RETIRED},
    {0x8d220, {0x22, 0x46}, {0x07, 0x22}, PATCH_RETIRED},
};

#define PATCH_COUNT (sizeof(patches) / sizeof(patches[0]))

#ifdef IMS_PATCH_HOST_TEST
static const char *g_test_system_path = NULL;
static int g_test_has_sha = 0;
static unsigned char g_test_stock_sha256[32];
static int (*g_test_unlink_cb)(const char *path) = NULL;
static int (*g_test_rename_cb)(const char *oldpath, const char *newpath) = NULL;

void ims_patch_test_set_system_path(const char *path)
{
    g_test_system_path = path;
}

void ims_patch_test_set_stock_sha256(const unsigned char sha256[32])
{
    if (sha256)
    {
        memcpy(g_test_stock_sha256, sha256, 32U);
        g_test_has_sha = 1;
    }
    else
    {
        g_test_has_sha = 0;
    }
}

void ims_patch_test_set_unlink_cb(int (*cb)(const char *path))
{
    g_test_unlink_cb = cb;
}

void ims_patch_test_set_rename_cb(int (*cb)(const char *oldpath, const char *newpath))
{
    g_test_rename_cb = cb;
}

static const char *active_system_path(void)
{
    return g_test_system_path ? g_test_system_path : SYSTEM_PATH;
}

static const unsigned char *active_stock_sha256(void)
{
    return g_test_has_sha ? g_test_stock_sha256 : g_stock_os_3216_sha256;
}

static int ims_unlink(const char *path)
{
    return g_test_unlink_cb ? g_test_unlink_cb(path) : unlink(path);
}

static int ims_rename(const char *oldpath, const char *newpath)
{
    return g_test_rename_cb ? g_test_rename_cb(oldpath, newpath) : rename(oldpath, newpath);
}
#else
static const char *active_system_path(void)
{
    return SYSTEM_PATH;
}

static const unsigned char *active_stock_sha256(void)
{
    return g_stock_os_3216_sha256;
}

static int ims_unlink(const char *path)
{
    return unlink(path);
}

static int ims_rename(const char *oldpath, const char *newpath)
{
    return rename(oldpath, newpath);
}
#endif

static uint32_t read_le32(const unsigned char *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t read_le16(const unsigned char *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void write_le32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xffU);
    p[1] = (unsigned char)((v >> 8) & 0xffU);
    p[2] = (unsigned char)((v >> 16) & 0xffU);
    p[3] = (unsigned char)((v >> 24) & 0xffU);
}

static int patch_wanted(size_t i)
{
    return patches[i].use == PATCH_ALWAYS ||
           (patches[i].use == PATCH_HOME && g_ims_patch_home_domain) ||
           (patches[i].use == PATCH_RTCP && g_ims_patch_rtcp_bw);
}

/* Streaming SHA-256 of buf normalized back to stock across all known 2-byte sites and the
 * MT SMS In-Reply-To shim regions, without mutating buf or allocating a second image buffer. */
static int sha256_matches_normalized(const unsigned char *buf, size_t len,
                                     size_t blob_len,
                                     const unsigned char expected[32])
{
    typedef struct
    {
        size_t off;
        size_t len;
        const unsigned char *stock; /* NULL means zero bytes */
    } norm_span_t;

    unsigned char stock_rx_sizes[8];
    unsigned char stock_rw_memsz[4];
    unsigned char zeros[64];
    unsigned char digest[32];
    sha256_ctx_t ctx;
    size_t pos = 0U;
    size_t i;

    write_le32(stock_rx_sizes + 0, RX_STOCK_FILESZ);
    write_le32(stock_rx_sizes + 4, RX_STOCK_FILESZ);
    write_le32(stock_rw_memsz, RW_STOCK_MEMSZ);
    memset(zeros, 0, sizeof(zeros));

    /* Strictly ascending, non-overlapping offsets across all upstream and SMS ACK sites. */
    const norm_span_t spans[] = {
        {PHDR_RX_OFF + 16U, 8U, stock_rx_sizes},
        {PHDR_RW_OFF + 20U, 4U, stock_rw_memsz},
        {0x08d176U, 2U, patches[6].from},
        {0x08d218U, 2U, patches[7].from},
        {0x08d220U, 2U, patches[8].from},
        {0x0d9ffaU, 2U, patches[1].from},
        {0x1d9b16U, 2U, patches[4].from},
        {0x1d9c1cU, 2U, patches[5].from},
        {0x2086aeU, 2U, patches[0].from},
        {0x24c6d8U, 2U, patches[2].from},
        {0x24c700U, 2U, patches[3].from},
        {HOOK_TX_PC, 4U, g_stock_tx},
        {HOOK_RX_PC, 4U, g_stock_rx},
        {RX_STOCK_FILESZ, blob_len, NULL},
    };

    sha256_init(&ctx);
    for (i = 0; i < sizeof(spans) / sizeof(spans[0]); i++)
    {
        if (spans[i].off < pos || spans[i].off + spans[i].len > len)
            return 0;
        if (spans[i].off > pos)
            sha256_update(&ctx, buf + pos, spans[i].off - pos);
        if (spans[i].stock)
        {
            sha256_update(&ctx, spans[i].stock, spans[i].len);
        }
        else
        {
            size_t rem = spans[i].len;
            while (rem > 0U)
            {
                size_t chunk = rem < sizeof(zeros) ? rem : sizeof(zeros);
                sha256_update(&ctx, zeros, chunk);
                rem -= chunk;
            }
        }
        pos = spans[i].off + spans[i].len;
    }
    if (pos < len)
        sha256_update(&ctx, buf + pos, len - pos);
    sha256_final(&ctx, digest);

    return memcmp(digest, expected, 32U) == 0;
}

/* Applies or verifies the clean-room MT SMS In-Reply-To shim on the verified OS 10.3.3.3216 image.
 * Returns IMS_PATCH_APPLIED (1), IMS_PATCH_ALREADY (0), or IMS_PATCH_ERR_MISMATCH (-1) without
 * modifying buf if the image does not match the exact normalized stock digest. */
static int sms_ack_patch_apply(unsigned char *buf, size_t len,
                               const unsigned char expected_stock_sha256[32])
{
    static const unsigned char elf_magic[4] = {0x7f, 'E', 'L', 'F'};
    unsigned char bl_rx[4];
    unsigned char bl_tx[4];
    uint32_t rx_filesz;
    uint32_t rx_memsz;
    uint32_t rw_memsz;
    size_t blob_len = SMS_ACK_SHIM_BLOB_LEN;
    size_t i;

    if (!buf || !expected_stock_sha256 || len != IMS_RRM_SIZE ||
        blob_len == 0U || blob_len > RX_SLACK_MAX)
        return IMS_PATCH_ERR_MISMATCH;

    if (memcmp(buf, elf_magic, 4) != 0 ||
        buf[4] != 1U || buf[5] != 1U ||
        read_le16(buf + 18) != 40U ||
        read_le32(buf + 28) != ELF_PHOFF ||
        read_le16(buf + 42) != ELF_PHENTSIZE ||
        read_le16(buf + 44) != ELF_PHNUM)
        return IMS_PATCH_ERR_MISMATCH;

    if (read_le32(buf + PHDR_RX_OFF + 0) != 1U ||
        read_le32(buf + PHDR_RX_OFF + 4) != 0U ||
        read_le32(buf + PHDR_RX_OFF + 8) != 0U ||
        read_le32(buf + PHDR_RX_OFF + 24) != 5U)
        return IMS_PATCH_ERR_MISMATCH;

    rx_filesz = read_le32(buf + PHDR_RX_OFF + 16);
    rx_memsz = read_le32(buf + PHDR_RX_OFF + 20);
    if (rx_filesz != rx_memsz)
        return IMS_PATCH_ERR_MISMATCH;

    if (read_le32(buf + PHDR_RW_OFF + 0) != 1U ||
        read_le32(buf + PHDR_RW_OFF + 4) != RW_FILE_OFF ||
        read_le32(buf + PHDR_RW_OFF + 8) != RW_FILE_OFF ||
        read_le32(buf + PHDR_RW_OFF + 16) != RW_FILESZ ||
        read_le32(buf + PHDR_RW_OFF + 24) != 6U)
        return IMS_PATCH_ERR_MISMATCH;

    rw_memsz = read_le32(buf + PHDR_RW_OFF + 20);

    if (thumb2_bl_encode(HOOK_RX_PC, SHIM_ENTRY_RX_VADDR, bl_rx) != 0 ||
        thumb2_bl_encode(HOOK_TX_PC, SHIM_ENTRY_TX_VADDR, bl_tx) != 0)
        return IMS_PATCH_ERR_MISMATCH;

    if (rx_filesz == RX_STOCK_FILESZ + (uint32_t)blob_len &&
        rw_memsz == RW_PATCHED_MEMSZ &&
        memcmp(buf + HOOK_RX_PC, bl_rx, 4) == 0 &&
        memcmp(buf + HOOK_TX_PC, bl_tx, 4) == 0 &&
        memcmp(buf + RX_STOCK_FILESZ, g_sms_ack_shim_blob, blob_len) == 0)
    {
        return sha256_matches_normalized(buf, len, blob_len, expected_stock_sha256)
                   ? IMS_PATCH_ALREADY
                   : IMS_PATCH_ERR_MISMATCH;
    }

    if (rx_filesz != RX_STOCK_FILESZ ||
        rw_memsz != RW_STOCK_MEMSZ ||
        memcmp(buf + HOOK_RX_PC, g_stock_rx, 4) != 0 ||
        memcmp(buf + HOOK_TX_PC, g_stock_tx, 4) != 0)
        return IMS_PATCH_ERR_MISMATCH;

    for (i = 0; i < blob_len; i++)
    {
        if (buf[RX_STOCK_FILESZ + i] != 0x00U)
            return IMS_PATCH_ERR_MISMATCH;
    }

    if (!sha256_matches_normalized(buf, len, blob_len, expected_stock_sha256))
        return IMS_PATCH_ERR_MISMATCH;

    memcpy(buf + RX_STOCK_FILESZ, g_sms_ack_shim_blob, blob_len);
    memcpy(buf + HOOK_RX_PC, bl_rx, 4);
    memcpy(buf + HOOK_TX_PC, bl_tx, 4);
    write_le32(buf + PHDR_RX_OFF + 16, RX_STOCK_FILESZ + (uint32_t)blob_len);
    write_le32(buf + PHDR_RX_OFF + 20, RX_STOCK_FILESZ + (uint32_t)blob_len);
    write_le32(buf + PHDR_RW_OFF + 20, RW_PATCHED_MEMSZ);
    return IMS_PATCH_APPLIED;
}

/* A site may already hold its patched bytes, since other addons copy and stack on our copy.
   Anything else at a site means a different build, and nothing is touched. */
int ims_patch_buffer(unsigned char *buf, size_t len)
{
    int changed = 0;
    size_t i;

    for (i = 0; i < PATCH_COUNT; i++)
    {
        if (patches[i].off + 2 > len ||
            (memcmp(buf + patches[i].off, patches[i].from, 2) != 0 &&
             memcmp(buf + patches[i].off, patches[i].to, 2) != 0))
            return IMS_PATCH_ERR_MISMATCH;
    }

    for (i = 0; i < PATCH_COUNT; i++)
    {
        int want_to = patch_wanted(i);
        const unsigned char *target = want_to ? patches[i].to : patches[i].from;
        const unsigned char *other = want_to ? patches[i].from : patches[i].to;

        if (memcmp(buf + patches[i].off, target, 2) != 0 &&
            memcmp(buf + patches[i].off, other, 2) == 0)
        {
            memcpy(buf + patches[i].off, target, 2);
            changed = 1;
        }
    }

    if (len == IMS_RRM_SIZE &&
        sms_ack_patch_apply(buf, len, active_stock_sha256()) == IMS_PATCH_APPLIED)
        changed = 1;

    return changed;
}

/* The whole file in memory, or NULL unless it is exactly IMS_RRM_SIZE bytes. */
static unsigned char *read_exact(const char *path)
{
    unsigned char *buf = malloc(IMS_RRM_SIZE + 1U);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t len = 0;
    ssize_t n = 0;

    if (!buf || fd < 0)
    {
        free(buf);
        if (fd >= 0)
            close(fd);
        return NULL;
    }

    /* One byte more than expected, so a longer file shows up as a size mismatch. */
    while (len <= IMS_RRM_SIZE)
    {
        n = read(fd, buf + len, IMS_RRM_SIZE + 1U - len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        len += (size_t)n;
    }
    close(fd);

    if (n < 0 || len != IMS_RRM_SIZE)
    {
        free(buf);
        return NULL;
    }
    return buf;
}

static int write_all_tmp(const char *tmp, const unsigned char *buf, size_t len)
{
    size_t done = 0;
    int fd;
    int mode_ok;
    int close_ok;

    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
    if (fd < 0)
        return -1;

    while (done < len)
    {
        ssize_t n = write(fd, buf + done, len - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        done += (size_t)n;
    }

    /* Ensure 0755 even when launched under a restrictive umask (e.g. 0077). */
    mode_ok = (done == len && fchmod(fd, 0755) == 0);
    close_ok = (close(fd) == 0);
    if (!mode_ok || !close_ok)
    {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* Writes <dst>.tmp, then renames it over dst, so dst is never half written. */
static int write_replace(const char *dst, const unsigned char *buf, size_t len)
{
    char tmp[PATH_BUF];

    if (snprintf(tmp, sizeof(tmp), "%s.tmp", dst) >= (int)sizeof(tmp))
        return -1;

    if (write_all_tmp(tmp, buf, len) != 0)
        return -1;

    if (ims_rename(tmp, dst) != 0)
    {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* src and dst may be the same file: src is read fully first and dst is replaced by a rename. */
int ims_patch_file(const char *src, const char *dst)
{
    unsigned char *buf = read_exact(src);
    int rc;

    if (!buf)
        return IMS_PATCH_ERR_MISMATCH;

    rc = ims_patch_buffer(buf, IMS_RRM_SIZE);
    if (rc == IMS_PATCH_APPLIED && write_replace(dst, buf, IMS_RRM_SIZE) != 0)
        rc = IMS_PATCH_ERR_WRITE;

    free(buf);
    return rc;
}

static const char *restore_overlay(const char *system_path, const char *prev_link)
{
    if (pathmgr_symlink(prev_link, system_path) == 0)
        return system_path;
    log_msg("[BBE] IMS_RRM: restore overlay link failed: %s", strerror(errno));
    return prev_link;
}

/* The installer links SYSTEM_PATH to <init>/ims_rrm at boot, and another addon installed later can
   link its own patched copy over ours. A reinstall copies the file onto itself, which leaves it
   empty (or stale, if ims_rrm was running). So check whatever SYSTEM_PATH resolves to before each
   start and rebuild our copy safely without ever leaving the active executable missing. */
const char *ims_rrm_binary(void)
{
    static char path[PATH_BUF];
    static char prev_link[PATH_BUF];
    char tmp[PATH_BUF];
    char bak[PATH_BUF];
    char trust[PATH_BUF + 1];
    const char *system_path = active_system_path();
    struct stat st;
    int has_prev_link = 0;
    int overlay_removed = 0;
    int has_bak = 0;
    unsigned char *buf;
    int rc;

    if (snprintf(path, sizeof(path), "%s/ims_rrm", g_init_path) >= (int)sizeof(path) ||
        snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp) ||
        snprintf(bak, sizeof(bak), "%s.bak", path) >= (int)sizeof(bak))
    {
        log_msg("[BBE] IMS_RRM: unpatched (path too long)");
        return system_path;
    }

    if (lstat(system_path, &st) == 0 && S_ISLNK(st.st_mode))
    {
        ssize_t n = readlink(system_path, prev_link, sizeof(prev_link));
        if (n > 0 && n < (ssize_t)sizeof(prev_link))
        {
            prev_link[n] = '\0';
            has_prev_link = 1;
        }
    }

    buf = read_exact(system_path);
    rc = buf ? ims_patch_buffer(buf, IMS_RRM_SIZE) : IMS_PATCH_ERR_MISMATCH;

    if (rc == IMS_PATCH_ALREADY)
    {
        free(buf);
        log_msg("[BBE] IMS_RRM: patched");
        return system_path;
    }

    if (has_prev_link)
    {
        /* Detach any active overlay and verify underlying system_path BEFORE touching `path`. */
        free(buf);
        buf = NULL;
        if (ims_unlink(system_path) != 0)
        {
            log_msg("[BBE] IMS_RRM: overlay unlink failed: %s", strerror(errno));
            return system_path;
        }
        overlay_removed = 1;

        buf = read_exact(system_path);
        rc = buf ? ims_patch_buffer(buf, IMS_RRM_SIZE) : IMS_PATCH_ERR_MISMATCH;
        if (rc == IMS_PATCH_ALREADY)
        {
            free(buf);
            log_msg("[BBE] IMS_RRM: patched");
            return system_path;
        }
        if (rc != IMS_PATCH_APPLIED)
        {
            free(buf);
            log_msg("[BBE] IMS_RRM: unpatched (unknown build); restoring overlay");
            return restore_overlay(system_path, prev_link);
        }
    }
    else if (rc != IMS_PATCH_APPLIED)
    {
        free(buf);
        log_msg("[BBE] IMS_RRM: unpatched (unknown build)");
        return system_path;
    }

    if (write_all_tmp(tmp, buf, IMS_RRM_SIZE) != 0)
    {
        free(buf);
        log_msg("[BBE] IMS_RRM: write failed: %s", strerror(errno));
        return overlay_removed ? restore_overlay(system_path, prev_link) : system_path;
    }
    free(buf);

    /* Preserve any existing destination binary regardless of how prev_link is spelled. */
    if (lstat(path, &st) == 0)
    {
        if (ims_rename(path, bak) != 0)
        {
            unlink(tmp);
            log_msg("[BBE] IMS_RRM: backup failed: %s", strerror(errno));
            return overlay_removed ? restore_overlay(system_path, prev_link) : system_path;
        }
        has_bak = 1;
    }

    if (ims_rename(tmp, path) != 0)
    {
        unlink(tmp);
        if (has_bak && ims_rename(bak, path) != 0)
        {
            log_msg("[BBE] IMS_RRM: replace and rollback failed: %s; keeping backup %s",
                    strerror(errno), bak);
            return system_path;
        }
        log_msg("[BBE] IMS_RRM: replace failed: %s", strerror(errno));
        return overlay_removed ? restore_overlay(system_path, prev_link) : system_path;
    }

    /* Files written at runtime are untrusted and can't be executed.
       The addon installer trusts its own files the same way. */
    snprintf(trust, sizeof(trust), "!%s", path);
    char *argv[] = {"/proc/boot/pathtrust", trust, NULL};
    if (run_cmd_spawn(argv, NULL) != 0)
    {
        if (has_bak)
        {
            if (ims_rename(bak, path) != 0)
            {
                int saved_err = errno;
                if (unlink(path) != 0)
                    log_msg("[BBE] IMS_RRM: failed to drop untrusted %s: %s",
                            path, strerror(errno));
                log_msg("[BBE] IMS_RRM: trust and rollback failed: %s; keeping backup %s",
                        strerror(saved_err), bak);
                return system_path;
            }
        }
        else if (unlink(path) != 0)
        {
            log_msg("[BBE] IMS_RRM: failed to drop untrusted %s: %s", path, strerror(errno));
        }
        log_msg("[BBE] IMS_RRM: trust failed; keeping previous executable");
        return overlay_removed ? restore_overlay(system_path, prev_link) : system_path;
    }

    if (pathmgr_symlink(path, system_path) != 0)
    {
        if (has_bak)
            unlink(bak);
        log_msg("[BBE] IMS_RRM: link failed: %s", strerror(errno));
        return path;
    }

    if (has_bak)
        unlink(bak);
    log_msg("[BBE] IMS_RRM: repaired");
    return system_path;
}
