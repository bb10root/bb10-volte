/* SPDX-License-Identifier: MIT */
/* Run with `make test`. Builds ims_patch.c with host stubs for QNX path/logging calls. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The real header needs QNX's slog2. */
#define LOG_UTILS_H
void log_msg(const char *fmt, ...);

#include "ims_patch.c"
#include "sms_ack_core.h"

char g_init_path[512] = "/tmp";

static int g_stub_spawn_rc = 0;
static int g_stub_symlink_rc = 0;
static int g_stub_unlink_rc = 0;
static int g_stub_fail_restore_rename = 0;
static int g_stub_unlink_calls = 0;
static int g_stub_reveal_stock = 0;
static char g_stub_underlying_stock[256];
static char g_stub_bak_path[528];

void log_msg(const char *fmt, ...)
{
    (void)fmt;
}

int run_cmd_spawn(char *const argv[], const char *log_path)
{
    (void)argv;
    (void)log_path;
    return g_stub_spawn_rc;
}

int pathmgr_symlink(const char *path, const char *linkpath)
{
    if (g_stub_symlink_rc != 0)
    {
        errno = EPERM;
        return -1;
    }
    unlink(linkpath);
    return symlink(path, linkpath);
}

static int stub_unlink(const char *path)
{
    g_stub_unlink_calls++;
    if (g_stub_unlink_rc != 0)
    {
        errno = EPERM;
        return -1;
    }
    if (unlink(path) != 0)
        return -1;
    /* Simulate QNX rcfs revealing the underlying file after overlay symlink removal. */
    if (g_stub_reveal_stock)
    {
        if (link(g_stub_underlying_stock, path) != 0)
            return -1;
    }
    return 0;
}

static int stub_rename(const char *oldpath, const char *newpath)
{
    if (g_stub_fail_restore_rename && strcmp(oldpath, g_stub_bak_path) == 0)
    {
        errno = EIO;
        return -1;
    }
    return rename(oldpath, newpath);
}

static void put_le16(unsigned char *p, uint16_t v)
{
    p[0] = (unsigned char)(v & 0xffU);
    p[1] = (unsigned char)((v >> 8) & 0xffU);
}

static void put_le32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xffU);
    p[1] = (unsigned char)((v >> 8) & 0xffU);
    p[2] = (unsigned char)((v >> 16) & 0xffU);
    p[3] = (unsigned char)((v >> 24) & 0xffU);
}

static void compute_sha256(const unsigned char *buf, size_t len, unsigned char out[32])
{
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, buf, len);
    sha256_final(&ctx, out);
}

static void write_file_bytes(const char *path, const unsigned char *buf, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    size_t done = 0;
    assert(fd >= 0);
    while (done < len)
    {
        ssize_t n = write(fd, buf + done, len - done);
        assert(n > 0);
        done += (size_t)n;
    }
    assert(close(fd) == 0);
}

static void read_file_exact(const char *path, unsigned char *buf, size_t len)
{
    int fd = open(path, O_RDONLY);
    size_t done = 0;
    assert(fd >= 0);
    while (done < len)
    {
        ssize_t n = read(fd, buf + done, len - done);
        assert(n > 0);
        done += (size_t)n;
    }
    assert(close(fd) == 0);
}

static void init_synthetic_ims_rrm(unsigned char *buf)
{
    size_t i;

    memset(buf, 0, IMS_RRM_SIZE);
    memcpy(buf, "\x7f" "ELF", 4);
    buf[4] = 1U;
    buf[5] = 1U;
    put_le16(buf + 18, 40U);
    put_le32(buf + 28, ELF_PHOFF);
    put_le16(buf + 42, ELF_PHENTSIZE);
    put_le16(buf + 44, ELF_PHNUM);

    put_le32(buf + PHDR_RX_OFF + 0, 1U);
    put_le32(buf + PHDR_RX_OFF + 4, 0U);
    put_le32(buf + PHDR_RX_OFF + 8, 0U);
    put_le32(buf + PHDR_RX_OFF + 16, RX_STOCK_FILESZ);
    put_le32(buf + PHDR_RX_OFF + 20, RX_STOCK_FILESZ);
    put_le32(buf + PHDR_RX_OFF + 24, 5U);

    put_le32(buf + PHDR_RW_OFF + 0, 1U);
    put_le32(buf + PHDR_RW_OFF + 4, RW_FILE_OFF);
    put_le32(buf + PHDR_RW_OFF + 8, RW_FILE_OFF);
    put_le32(buf + PHDR_RW_OFF + 16, RW_FILESZ);
    put_le32(buf + PHDR_RW_OFF + 20, RW_STOCK_MEMSZ);
    put_le32(buf + PHDR_RW_OFF + 24, 6U);

    for (i = 0; i < PATCH_COUNT; i++)
        memcpy(buf + patches[i].off, patches[i].from, 2);

    memcpy(buf + HOOK_RX_PC, g_stock_rx, 4);
    memcpy(buf + HOOK_TX_PC, g_stock_tx, 4);
    memcpy(buf + 0x36ebabU, "In-Reply-To", 12);
}

static void test_sha256(void)
{
    static const unsigned char exp_empty[32] = {
        0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14, 0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
        0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c, 0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55
    };
    static const unsigned char exp_abc[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    static const unsigned char exp_multi[32] = {
        0x24, 0x8d, 0x6a, 0x61, 0xd2, 0x06, 0x38, 0xb8, 0xe5, 0xc0, 0x26, 0x93, 0x0c, 0x3e, 0x60, 0x39,
        0xa3, 0x3c, 0xe4, 0x59, 0x64, 0xff, 0x21, 0x67, 0xf6, 0xec, 0xed, 0xd4, 0x19, 0xdb, 0x06, 0xc1
    };
    const char *multi = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    unsigned char out[32];

    compute_sha256((const unsigned char *)"", 0U, out);
    assert(memcmp(out, exp_empty, 32U) == 0);
    compute_sha256((const unsigned char *)"abc", 3U, out);
    assert(memcmp(out, exp_abc, 32U) == 0);
    compute_sha256((const unsigned char *)multi, strlen(multi), out);
    assert(memcmp(out, exp_multi, 32U) == 0);
}

static void test_cache(void)
{
    sms_ack_cache_t cache;
    const uint8_t mt_data_1[] = {RP_MTI_DATA_N2M, 0x3c};
    const uint8_t mo_ack_1[] = {RP_MTI_ACK_M2N, 0x3c};
    const uint8_t mo_err_1[] = {RP_MTI_ERROR_M2N, 0x3c};
    const uint8_t mo_data[] = {0x00, 0x3c};
    const uint8_t mt_ack[] = {0x03, 0x3c};
    const uint8_t short_pdu[] = {RP_MTI_DATA_N2M};
    const uint8_t mt_data_7[] = {RP_MTI_DATA_N2M, 7U};
    const uint8_t mo_ack_7[] = {RP_MTI_ACK_M2N, 7U};
    const uint8_t mo_err_7[] = {RP_MTI_ERROR_M2N, 7U};
    const uint8_t mt_data_8[] = {RP_MTI_DATA_N2M, 8U};
    const uint8_t mo_ack_8[] = {RP_MTI_ACK_M2N, 8U};
    const uint8_t mo_data_8[] = {0x00, 8U};
    const char *cid1 = "abc-123@ims.example";
    const char *cid2 = "def-456@ims.example";
    char long_cid[SMS_ACK_CALLID_MAX];
    char out[SMS_ACK_CALLID_MAX];
    size_t out_len = 0;

    memset(&cache, 0, sizeof(cache));
    memset(long_cid, 'x', sizeof(long_cid));

    assert(sms_ack_cache_record(&cache, mt_data_1, sizeof(mt_data_1), cid1, strlen(cid1)) == 1);
    assert(sms_ack_cache_take(&cache, mo_ack_1, sizeof(mo_ack_1), out, sizeof(out), &out_len) == 1);
    assert(out_len == strlen(cid1) && strcmp(out, cid1) == 0);
    assert(sms_ack_cache_take(&cache, mo_ack_1, sizeof(mo_ack_1), out, sizeof(out), &out_len) == 0);

    assert(sms_ack_cache_record(&cache, mt_data_1, sizeof(mt_data_1), cid2, strlen(cid2)) == 1);
    assert(sms_ack_cache_take(&cache, mo_err_1, sizeof(mo_err_1), out, sizeof(out), &out_len) == 1);
    assert(out_len == strlen(cid2) && strcmp(out, cid2) == 0);

    assert(sms_ack_cache_record(&cache, mo_data, sizeof(mo_data), cid1, strlen(cid1)) == 0);
    assert(sms_ack_cache_record(&cache, mt_ack, sizeof(mt_ack), cid1, strlen(cid1)) == 0);
    assert(sms_ack_cache_record(&cache, short_pdu, sizeof(short_pdu), cid1, strlen(cid1)) == 0);

    /* Unrecordable Call-ID invalidates pending MR 7 while preserving MR 8 and MO DATA. */
    for (int mode = 0; mode < 3; mode++)
    {
        memset(&cache, 0, sizeof(cache));
        assert(sms_ack_cache_record(&cache, mt_data_7, sizeof(mt_data_7), cid1, strlen(cid1)) == 1);
        assert(sms_ack_cache_record(&cache, mt_data_8, sizeof(mt_data_8), cid2, strlen(cid2)) == 1);
        if (mode == 0)
            assert(sms_ack_cache_record(&cache, mt_data_7, sizeof(mt_data_7), NULL, 0U) == 0);
        else if (mode == 1)
            assert(sms_ack_cache_record(&cache, mt_data_7, sizeof(mt_data_7), "", 0U) == 0);
        else
            assert(sms_ack_cache_record(&cache, mt_data_7, sizeof(mt_data_7), long_cid, SMS_ACK_CALLID_MAX) == 0);
        assert(sms_ack_cache_take(&cache, mo_ack_7, sizeof(mo_ack_7), out, sizeof(out), &out_len) == 0);
        assert(sms_ack_cache_take(&cache, mo_err_7, sizeof(mo_err_7), out, sizeof(out), &out_len) == 0);
        assert(sms_ack_cache_take(&cache, mo_data_8, sizeof(mo_data_8), out, sizeof(out), &out_len) == 0);
        assert(sms_ack_cache_take(&cache, mo_ack_8, sizeof(mo_ack_8), out, sizeof(out), &out_len) == 1);
        assert(strcmp(out, cid2) == 0);
    }

    /* Duplicate MR returns newest first; 10-message burst wraps 8-slot ring buffer. */
    memset(&cache, 0, sizeof(cache));
    assert(sms_ack_cache_record(&cache, mt_data_1, sizeof(mt_data_1), cid1, strlen(cid1)) == 1);
    assert(sms_ack_cache_record(&cache, mt_data_1, sizeof(mt_data_1), cid2, strlen(cid2)) == 1);
    assert(sms_ack_cache_take(&cache, mo_ack_1, sizeof(mo_ack_1), out, sizeof(out), &out_len) == 1);
    assert(strcmp(out, cid2) == 0);
    assert(sms_ack_cache_take(&cache, mo_ack_1, sizeof(mo_ack_1), out, sizeof(out), &out_len) == 1);
    assert(strcmp(out, cid1) == 0);

    memset(&cache, 0, sizeof(cache));
    for (uint8_t i = 0; i < 10U; i++)
    {
        uint8_t pdu[2] = {RP_MTI_DATA_N2M, i};
        char cid[32];
        int n = snprintf(cid, sizeof(cid), "cid-%u", (unsigned)i);
        assert(n > 0);
        assert(sms_ack_cache_record(&cache, pdu, sizeof(pdu), cid, (size_t)n) == 1);
    }
    for (uint8_t i = 0; i < 2U; i++)
    {
        uint8_t ack[2] = {RP_MTI_ACK_M2N, i};
        assert(sms_ack_cache_take(&cache, ack, sizeof(ack), out, sizeof(out), &out_len) == 0);
    }
    for (uint8_t i = 2U; i < 10U; i++)
    {
        uint8_t ack[2] = {RP_MTI_ACK_M2N, i};
        char expected[32];
        snprintf(expected, sizeof(expected), "cid-%u", (unsigned)i);
        assert(sms_ack_cache_take(&cache, ack, sizeof(ack), out, sizeof(out), &out_len) == 1);
        assert(strcmp(out, expected) == 0);
    }
}

static void test_thumb2_bl(void)
{
    const struct
    {
        uint32_t pc;
        uint32_t target;
        uint8_t bytes[4];
    } vectors[] = {
        {0x002ee000U, 0x002ee104U, {0x00, 0xf0, 0x80, 0xf8}},
        {0x002ee004U, 0x002edf08U, {0xff, 0xf7, 0x80, 0xff}},
        {0x002ee008U, 0x004ee00cU, {0x00, 0xf2, 0x00, 0xf8}},
        {0x002ee00cU, 0x000ee010U, {0x00, 0xf6, 0x00, 0xf8}},
    };
    const int64_t diffs[] = {0, 0x100, 0x200000, 0x0fffffe, -0x100, -0x200000, -0x1000000};
    const uint32_t base_pc = 0x02000000U;
    uint8_t enc[4] = {0};
    uint32_t decoded = 0;

    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++)
    {
        assert(thumb2_bl_encode(vectors[i].pc, vectors[i].target, enc) == 0);
        assert(memcmp(enc, vectors[i].bytes, 4) == 0);
        assert(thumb2_bl_decode(vectors[i].pc, enc, &decoded) == 0);
        assert(decoded == vectors[i].target);
    }
    for (size_t i = 0; i < sizeof(diffs) / sizeof(diffs[0]); i++)
    {
        uint32_t target = (uint32_t)((int64_t)base_pc + 4LL + diffs[i]);
        assert(thumb2_bl_encode(base_pc, target, enc) == 0);
        assert(thumb2_bl_decode(base_pc, enc, &decoded) == 0);
        assert(decoded == target);
    }
    assert(thumb2_bl_encode(base_pc, base_pc + 4U + 0x1000000U, enc) == -1);
    assert(thumb2_bl_encode(base_pc, base_pc + 4U - 0x1000002U, enc) == -1);
    assert(thumb2_bl_encode(base_pc | 1U, base_pc + 0x10U, enc) == -1);
}

static void test_coexistence_and_digest(void)
{
    unsigned char *buf = malloc(IMS_RRM_SIZE);
    unsigned char *orig = malloc(IMS_RRM_SIZE);
    unsigned char stock_sha[32];
    uint32_t target = 0;

    assert(buf && orig);
    init_synthetic_ims_rrm(buf);
    compute_sha256(buf, IMS_RRM_SIZE, stock_sha);

    /* Default OS 10.3.3.3216 digest skips SMS shim on synthetic fixture while still patching 2-byte sites. */
    g_ims_patch_home_domain = 0;
    g_ims_patch_rtcp_bw = 0;
    ims_patch_test_set_stock_sha256(NULL);
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 1);
    assert(memcmp(buf + HOOK_RX_PC, g_stock_rx, 4) == 0);
    assert(memcmp(buf + HOOK_TX_PC, g_stock_tx, 4) == 0);
    assert(read_le32(buf + PHDR_RX_OFF + 16) == RX_STOCK_FILESZ);

    /* With matching stock digest, apply BOTH upstream 2-byte patches and SMS ACK shim, idempotently. */
    ims_patch_test_set_stock_sha256(stock_sha);
    init_synthetic_ims_rrm(buf);
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 1);
    assert(read_le32(buf + PHDR_RX_OFF + 16) == RX_STOCK_FILESZ + SMS_ACK_SHIM_BLOB_LEN);
    assert(read_le32(buf + PHDR_RX_OFF + 20) == RX_STOCK_FILESZ + SMS_ACK_SHIM_BLOB_LEN);
    assert(read_le32(buf + PHDR_RW_OFF + 20) == RW_PATCHED_MEMSZ);
    assert(memcmp(buf + RX_STOCK_FILESZ, g_sms_ack_shim_blob, SMS_ACK_SHIM_BLOB_LEN) == 0);
    assert(thumb2_bl_decode(HOOK_RX_PC, buf + HOOK_RX_PC, &target) == 0 && target == SHIM_ENTRY_RX_VADDR);
    assert(thumb2_bl_decode(HOOK_TX_PC, buf + HOOK_TX_PC, &target) == 0 && target == SHIM_ENTRY_TX_VADDR);
    memcpy(orig, buf, IMS_RRM_SIZE);
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 0);
    assert(memcmp(buf, orig, IMS_RRM_SIZE) == 0);

    /* Toggling upstream home-domain and RTCP-bw flags keeps SMS ACK shim intact and stays normalized. */
    g_ims_patch_home_domain = 1;
    g_ims_patch_rtcp_bw = 1;
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 1);
    assert(memcmp(buf + 0x8d176, "\x02\x0e", 2) == 0);
    assert(memcmp(buf + 0x1d9b16, "\x00\xbf", 2) == 0);
    assert(memcmp(buf + 0x1d9c1c, "\xef\x15", 2) == 0);
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 0);

    /* Apply SMS shim on top of already-upstream-patched image. */
    init_synthetic_ims_rrm(buf);
    for (size_t i = 0; i < PATCH_COUNT; i++)
        if (patch_wanted(i))
            memcpy(buf + patches[i].off, patches[i].to, 2);
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 1);
    assert(read_le32(buf + PHDR_RX_OFF + 16) == RX_STOCK_FILESZ + SMS_ACK_SHIM_BLOB_LEN);
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 0);

    /* 1-byte mutation outside known sites skips SMS shim safely without touching hook sites. */
    init_synthetic_ims_rrm(buf);
    buf[0x36ebabU] ^= 0x01U;
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 1);
    assert(memcmp(buf + HOOK_RX_PC, g_stock_rx, 4) == 0);
    assert(memcmp(buf + HOOK_TX_PC, g_stock_tx, 4) == 0);

    /* Non-zero RX slack byte safely skips SMS shim. */
    init_synthetic_ims_rrm(buf);
    buf[RX_STOCK_FILESZ + 16U] = 0xaaU;
    assert(ims_patch_buffer(buf, IMS_RRM_SIZE) == 1);
    assert(memcmp(buf + HOOK_RX_PC, g_stock_rx, 4) == 0);

    g_ims_patch_home_domain = 0;
    g_ims_patch_rtcp_bw = 0;
    ims_patch_test_set_stock_sha256(NULL);
    free(buf);
    free(orig);
}

static void assert_symlink_target(const char *linkpath, const char *expected)
{
    char got[512];
    ssize_t n = readlink(linkpath, got, sizeof(got) - 1U);
    assert(n > 0);
    got[n] = '\0';
    assert(strcmp(got, expected) == 0);
}

static void test_ims_rrm_binary_preservation(void)
{
    char root[] = "/var/tmp/bb10-pr-r101-XXXXXX";
    char sys_path[256];
    char init_dir[256];
    char target_bin[512];
    char bak_bin[528];
    char other_overlay[256];
    unsigned char *stock = malloc(IMS_RRM_SIZE);
    unsigned char *patched = malloc(IMS_RRM_SIZE);
    unsigned char *check = malloc(IMS_RRM_SIZE);
    unsigned char stock_sha[32];
    const unsigned char junk[64] = "incompatible-image";
    mode_t old_umask;

    assert(stock && patched && check);
    assert(mkdtemp(root) != NULL);

    snprintf(sys_path, sizeof(sys_path), "%s/sys_ims_rrm", root);
    snprintf(init_dir, sizeof(init_dir), "%s/init", root);
    snprintf(target_bin, sizeof(target_bin), "%s/ims_rrm", init_dir);
    snprintf(bak_bin, sizeof(bak_bin), "%s.bak", target_bin);
    snprintf(g_stub_bak_path, sizeof(g_stub_bak_path), "%s", bak_bin);
    snprintf(other_overlay, sizeof(other_overlay), "%s/other_overlay", root);
    snprintf(g_stub_underlying_stock, sizeof(g_stub_underlying_stock), "%s/underlying_stock", root);

    assert(mkdir(init_dir, 0755) == 0);
    snprintf(g_init_path, sizeof(g_init_path), "%s", init_dir);

    init_synthetic_ims_rrm(stock);
    compute_sha256(stock, IMS_RRM_SIZE, stock_sha);
    ims_patch_test_set_system_path(sys_path);
    ims_patch_test_set_stock_sha256(stock_sha);
    ims_patch_test_set_unlink_cb(stub_unlink);
    ims_patch_test_set_rename_cb(stub_rename);

    memcpy(patched, stock, IMS_RRM_SIZE);
    assert(ims_patch_buffer(patched, IMS_RRM_SIZE) == 1);

    /* Restrictive umask 0077 must still produce mode 0755 via fchmod. */
    write_file_bytes(sys_path, stock, IMS_RRM_SIZE);
    g_stub_reveal_stock = 0;
    old_umask = umask(0077);
    assert(strcmp(ims_rrm_binary(), sys_path) == 0);
    umask(old_umask);
    {
        struct stat st;
        assert(stat(target_bin, &st) == 0);
        assert((st.st_mode & 0777) == 0755);
    }
    unlink(sys_path);
    unlink(target_bin);

    /* Case 1: stock + write failure -> never unlinks system_path. */
    write_file_bytes(sys_path, stock, IMS_RRM_SIZE);
    g_stub_unlink_calls = 0;
    assert(chmod(init_dir, 0555) == 0);
    if (geteuid() != 0)
    {
        assert(strcmp(ims_rrm_binary(), sys_path) == 0);
        assert(g_stub_unlink_calls == 0);
    }
    assert(chmod(init_dir, 0755) == 0);
    unlink(sys_path);

    /* Case 2: incompatible overlay + incompatible stock -> restores original link. */
    write_file_bytes(other_overlay, junk, sizeof(junk));
    write_file_bytes(g_stub_underlying_stock, junk, sizeof(junk));
    g_stub_reveal_stock = 1;
    assert(symlink(other_overlay, sys_path) == 0);
    assert(strcmp(ims_rrm_binary(), sys_path) == 0);
    assert_symlink_target(sys_path, other_overlay);
    unlink(sys_path);
    unlink(g_stub_underlying_stock);

    /* Case 3: "/./" overlay + failed pathtrust + failed restore rename (incompatible overlay). */
    {
        char dot_link[512];
        unsigned char saved_bak[64];
        struct stat st;
        snprintf(dot_link, sizeof(dot_link), "%s/./ims_rrm", init_dir);
        write_file_bytes(target_bin, junk, sizeof(junk));
        write_file_bytes(g_stub_underlying_stock, stock, IMS_RRM_SIZE);
        g_stub_reveal_stock = 1;
        g_stub_spawn_rc = -1;
        g_stub_fail_restore_rename = 1;
        assert(symlink(dot_link, sys_path) == 0);
        assert(strcmp(ims_rrm_binary(), sys_path) == 0);
        assert(lstat(sys_path, &st) == 0 && !S_ISLNK(st.st_mode));
        read_file_exact(sys_path, check, IMS_RRM_SIZE);
        assert(memcmp(check, stock, IMS_RRM_SIZE) == 0);
        read_file_exact(bak_bin, saved_bak, sizeof(saved_bak));
        assert(memcmp(saved_bak, junk, sizeof(saved_bak)) == 0);
        assert(access(target_bin, F_OK) != 0);
        g_stub_fail_restore_rename = 0;
        g_stub_spawn_rc = 0;
        unlink(sys_path);
        unlink(bak_bin);
        unlink(g_stub_underlying_stock);
    }

    /* Case 4: stock-copy "/./" overlay + failed pathtrust + failed restore rename. */
    {
        char dot_link[512];
        struct stat st;
        const char *chosen;
        snprintf(dot_link, sizeof(dot_link), "%s/./ims_rrm", init_dir);
        write_file_bytes(target_bin, stock, IMS_RRM_SIZE);
        write_file_bytes(g_stub_underlying_stock, stock, IMS_RRM_SIZE);
        g_stub_reveal_stock = 1;
        g_stub_spawn_rc = -1;
        g_stub_fail_restore_rename = 1;
        assert(symlink(dot_link, sys_path) == 0);
        chosen = ims_rrm_binary();
        assert(strcmp(chosen, sys_path) == 0);
        assert(lstat(chosen, &st) == 0 && !S_ISLNK(st.st_mode));
        read_file_exact(chosen, check, IMS_RRM_SIZE);
        assert(memcmp(check, stock, IMS_RRM_SIZE) == 0);
        read_file_exact(bak_bin, check, IMS_RRM_SIZE);
        assert(memcmp(check, stock, IMS_RRM_SIZE) == 0);
        assert(access(target_bin, F_OK) != 0);
        g_stub_fail_restore_rename = 0;
        g_stub_spawn_rc = 0;
        unlink(sys_path);
        unlink(bak_bin);
        unlink(g_stub_underlying_stock);
    }

    /* Case 5: stock-copy overlay + failed unlink -> preserves working overlay. */
    {
        char dot_link[512];
        snprintf(dot_link, sizeof(dot_link), "%s/./ims_rrm", init_dir);
        write_file_bytes(target_bin, stock, IMS_RRM_SIZE);
        write_file_bytes(g_stub_underlying_stock, stock, IMS_RRM_SIZE);
        g_stub_reveal_stock = 1;
        g_stub_unlink_rc = -1;
        assert(symlink(dot_link, sys_path) == 0);
        assert(strcmp(ims_rrm_binary(), sys_path) == 0);
        assert_symlink_target(sys_path, dot_link);
        read_file_exact(sys_path, check, IMS_RRM_SIZE);
        assert(memcmp(check, stock, IMS_RRM_SIZE) == 0);
        g_stub_unlink_rc = 0;
        unlink(sys_path);
        unlink(target_bin);
        unlink(g_stub_underlying_stock);
    }

    /* Case 6: stock + failed symlink -> returns trusted target_bin. */
    write_file_bytes(sys_path, stock, IMS_RRM_SIZE);
    g_stub_reveal_stock = 0;
    g_stub_symlink_rc = -1;
    assert(strcmp(ims_rrm_binary(), target_bin) == 0);
    read_file_exact(target_bin, check, IMS_RRM_SIZE);
    assert(memcmp(check, patched, IMS_RRM_SIZE) == 0);
    g_stub_symlink_rc = 0;

    ims_patch_test_set_system_path(NULL);
    ims_patch_test_set_stock_sha256(NULL);
    ims_patch_test_set_unlink_cb(NULL);
    ims_patch_test_set_rename_cb(NULL);
    unlink(sys_path);
    unlink(target_bin);
    unlink(bak_bin);
    unlink(other_overlay);
    unlink(g_stub_underlying_stock);
    rmdir(init_dir);
    rmdir(root);
    free(stock);
    free(patched);
    free(check);
}

int main(void)
{
    test_sha256();
    test_cache();
    test_thumb2_bl();
    test_coexistence_and_digest();
    test_ims_rrm_binary_preservation();
    printf("test_sms_ack: OK\n");
    return 0;
}
