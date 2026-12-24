/* SPDX-License-Identifier: MIT */
#include "sms_ack_core.h"

/* Stock OS 10.3.3.3216 /radio/bin/ims_rrm Thumb-2 functions.
 * Declared as STT_FUNC with Thumb bit 0 set so armnto-ld emits Thumb BL (never BLX). */
__asm__(
    ".global ims_header_count\n\t"
    ".type ims_header_count, %function\n\t"
    ".set ims_header_count, 0x218587\n\t"
    ".global ims_get_call_id\n\t"
    ".type ims_get_call_id, %function\n\t"
    ".set ims_get_call_id, 0x11e561\n\t"
    ".global ims_set_header\n\t"
    ".type ims_set_header, %function\n\t"
    ".set ims_set_header, 0x218e81\n\t"
    ".global ims_orig_tx_fn\n\t"
    ".type ims_orig_tx_fn, %function\n\t"
    ".set ims_orig_tx_fn, 0x1b5d55\n\t");

extern int ims_header_count(void *msg, const char *name);
extern const void *ims_get_call_id(void *msg, int idx);
extern void ims_set_header(void *msg, const char *name, const char *val);
extern void *ims_orig_tx_fn(void *msg, void *arg1);

/* Exact 8-byte Thumb-2 entry table at PT_LOAD[0] slack (0x450a58). */
__asm__(
    ".section .text.entry, \"ax\", %progbits\n\t"
    ".syntax unified\n\t"
    ".thumb\n\t"
    ".global shim_entry_rx\n\t"
    "shim_entry_rx:\n\t"
    "    b.w hook_mt_rx\n\t"
    ".global shim_entry_tx\n\t"
    "shim_entry_tx:\n\t"
    "    b.w hook_mo_tx\n\t"
    ".text\n\t");

static inline sms_ack_cache_t *shim_cache(void)
{
    void *p;
    __asm__(
        "ldr %0, 2f\n\t"
        "1: add %0, pc\n\t"
        "b 3f\n\t"
        ".balign 4\n\t"
        "2: .word 0x4a2ec0 - (1b + 4)\n\t"
        "3:\n\t"
        : "=r"(p));
    return (sms_ack_cache_t *)p;
}

static inline const char *shim_str_call_id(void)
{
    void *p;
    __asm__(
        "ldr %0, 2f\n\t"
        "1: add %0, pc\n\t"
        "b 3f\n\t"
        ".balign 4\n\t"
        "2: .word 0x3593ef - (1b + 4)\n\t"
        "3:\n\t"
        : "=r"(p));
    return (const char *)p;
}

static inline const char *shim_str_in_reply_to(void)
{
    void *p;
    __asm__(
        "ldr %0, 2f\n\t"
        "1: add %0, pc\n\t"
        "b 3f\n\t"
        ".balign 4\n\t"
        "2: .word 0x36ebab - (1b + 4)\n\t"
        "3:\n\t"
        : "=r"(p));
    return (const char *)p;
}

static inline int32_t sip_string_len(const void *s, const char **out_ptr)
{
    const char *ptr;
    if (!s)
        return 0;
    ptr = *(const char *const *)s;
    if (!ptr)
        return 0;
    if (out_ptr)
        *out_ptr = ptr;
    return ((const int32_t *)ptr)[-3];
}

void *hook_mt_rx(void *msg)
{
    void *body = msg ? ((char *)msg + 32) : NULL;
    const char *pdu_ptr = NULL;
    int32_t pdu_len;

    if (!body)
        return NULL;

    pdu_len = sip_string_len(body, &pdu_ptr);
    if (pdu_len >= 2 && (((const uint8_t *)pdu_ptr)[0] & RP_MTI_MASK) == RP_MTI_DATA_N2M)
    {
        const char *cid_ptr = NULL;
        int32_t cid_len = 0;
        const char *hdr = shim_str_call_id();

        if (ims_header_count(msg, hdr) > 0)
        {
            const void *cid_obj = ims_get_call_id(msg, 0);
            cid_len = sip_string_len(cid_obj, &cid_ptr);
        }

        /* Always call record so missing, empty, or oversized Call-IDs invalidate stale MR entries. */
        sms_ack_cache_record(shim_cache(),
                             (const uint8_t *)pdu_ptr, (size_t)pdu_len,
                             cid_ptr, cid_len > 0 ? (size_t)cid_len : 0U);
    }

    return body;
}

void *hook_mo_tx(void *msg, void *arg1)
{
    if (msg)
    {
        const void *body = (const char *)msg + 32;
        const char *pdu_ptr = NULL;
        int32_t pdu_len = sip_string_len(body, &pdu_ptr);

        if (pdu_len >= 2)
        {
            uint8_t mti = ((const uint8_t *)pdu_ptr)[0] & RP_MTI_MASK;
            if (mti == RP_MTI_ACK_M2N || mti == RP_MTI_ERROR_M2N)
            {
                char cid_buf[SMS_ACK_CALLID_MAX];
                if (sms_ack_cache_take(shim_cache(),
                                       (const uint8_t *)pdu_ptr, (size_t)pdu_len,
                                       cid_buf, sizeof(cid_buf), NULL))
                {
                    ims_set_header(msg, shim_str_in_reply_to(), cid_buf);
                }
            }
        }
    }

    return ims_orig_tx_fn(msg, arg1);
}
