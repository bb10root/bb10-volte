/* SPDX-License-Identifier: MIT */
SECTIONS
{
    . = 0x450a58;
    .text : {
        *(.text.entry)
        *(.text*)
        *(.rodata*)
    }
    ASSERT(. <= 0x451000, "sms_ack_shim exceeds PT_LOAD[0] RX slack")
    /DISCARD/ : {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.eh_frame*)
        *(.comment)
        *(.ARM.attributes)
        *(.note*)
    }
}
