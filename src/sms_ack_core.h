/* SPDX-License-Identifier: MIT */
#ifndef SMS_ACK_CORE_H
#define SMS_ACK_CORE_H

#include <stddef.h>
#include <stdint.h>

#define SMS_ACK_SLOTS      8U
#define SMS_ACK_CALLID_MAX 128U

/* 3GPP TS 24.011 §7.3.1 RP message type indicators (MTI). */
#define RP_MTI_MASK        0x07U
#define RP_MTI_DATA_N2M    0x01U /* Network -> MS RP-DATA */
#define RP_MTI_ACK_M2N     0x02U /* MS -> Network RP-ACK */
#define RP_MTI_ERROR_M2N   0x04U /* MS -> Network RP-ERROR */

typedef struct
{
    uint8_t valid;
    uint8_t mr;
    uint16_t len;
    char call_id[SMS_ACK_CALLID_MAX];
} sms_ack_slot_t;

typedef struct
{
    volatile uint32_t lock;
    uint32_t next;
    sms_ack_slot_t slots[SMS_ACK_SLOTS];
} sms_ack_cache_t;

static inline void sms_ack_lock(volatile uint32_t *lock)
{
#if defined(__arm__)
    uint32_t tmp;
    uint32_t status;
    __asm__ volatile(
        "1:\n\t"
        "ldrex %0, [%2]\n\t"
        "cmp %0, #0\n\t"
        "bne 1b\n\t"
        "strex %1, %3, [%2]\n\t"
        "cmp %1, #0\n\t"
        "bne 1b\n\t"
        "dmb\n\t"
        : "=&r"(tmp), "=&r"(status)
        : "r"(lock), "r"(1U)
        : "cc", "memory");
#else
    while (__sync_lock_test_and_set(lock, 1U) != 0U)
    {
    }
#endif
}

static inline void sms_ack_unlock(volatile uint32_t *lock)
{
#if defined(__arm__)
    __asm__ volatile("dmb\n\t" : : : "memory");
    *lock = 0U;
#else
    __sync_lock_release(lock);
#endif
}

static inline int sms_ack_cache_record(sms_ack_cache_t *c,
                                       const uint8_t *pdu, size_t pdu_len,
                                       const char *call_id, size_t call_id_len)
{
    sms_ack_slot_t *slot;
    size_t i;

    if (!c || !pdu || pdu_len < 2U || (pdu[0] & RP_MTI_MASK) != RP_MTI_DATA_N2M)
        return 0;

    sms_ack_lock(&c->lock);
    if (!call_id || call_id_len == 0U || call_id_len >= SMS_ACK_CALLID_MAX)
    {
        for (i = 0; i < SMS_ACK_SLOTS; i++)
        {
            if (c->slots[i].valid && c->slots[i].mr == pdu[1])
                c->slots[i].valid = 0U;
        }
        sms_ack_unlock(&c->lock);
        return 0;
    }

    slot = &c->slots[c->next & (SMS_ACK_SLOTS - 1U)];
    c->next++;

    slot->mr = pdu[1];
    slot->len = (uint16_t)call_id_len;
    for (i = 0; i < call_id_len; i++)
        slot->call_id[i] = call_id[i];
    slot->call_id[call_id_len] = '\0';
    slot->valid = 1U;
    sms_ack_unlock(&c->lock);
    return 1;
}

static inline int sms_ack_cache_take(sms_ack_cache_t *c,
                                     const uint8_t *pdu, size_t pdu_len,
                                     char *out_buf, size_t out_cap,
                                     size_t *out_len)
{
    uint8_t mti;
    uint32_t k;
    int found = 0;

    if (!c || !pdu || pdu_len < 2U)
        return 0;

    mti = pdu[0] & RP_MTI_MASK;
    if (mti != RP_MTI_ACK_M2N && mti != RP_MTI_ERROR_M2N)
        return 0;

    sms_ack_lock(&c->lock);
    for (k = 1U; k <= SMS_ACK_SLOTS; k++)
    {
        uint32_t idx = (c->next - k) & (SMS_ACK_SLOTS - 1U);
        sms_ack_slot_t *slot = &c->slots[idx];

        if (slot->valid && slot->mr == pdu[1])
        {
            size_t len = (size_t)slot->len;
            size_t i;

            slot->valid = 0U;
            if (!out_buf || out_cap <= len)
                break;
            for (i = 0; i < len; i++)
                out_buf[i] = slot->call_id[i];
            out_buf[len] = '\0';
            if (out_len)
                *out_len = len;
            found = 1;
            break;
        }
    }
    sms_ack_unlock(&c->lock);

    return found;
}

#endif /* SMS_ACK_CORE_H */
