# Vodafone Romania (experimental)

This branch proposes `pkg/data/carrier-293-volte.xml`, copied from the device-generated `carrier-auto-293-volte.xml` supplied by a Vodafone Romania user. The user reports that VoLTE calls stayed on LTE and the VoLTE indicator appeared on a BlackBerry SQN100-1. Putting a call on hold disconnects it with an error; the exact error has not been captured. This profile is experimental and needs maintainer review and more testing.

The Android carrier catalog has listed Vodafone Romania under carrier ID `2391` (and older catalog entries use ID `23`). These IDs help identify the operator; they do not prove that Vodafone provisions or accepts VoLTE on a BlackBerry 10 device.

## What is and is not established

- Carrier identification and APN-based profile generation are supported by the addon's generic provisioning code.
- Vodafone Romania VoLTE on BlackBerry 10 has not been verified by this fork.
- No Vodafone-specific IMS APN, IMS domain, IR.92 settings, or QoS values are supplied here. Do not copy values from another Vodafone country or guess them.
- Successful VoLTE still depends on the exact BlackBerry model and firmware, the SIM and subscription, and Vodafone's IMS provisioning and network policy.

## Before testing

- Use a supported BlackBerry 10 device with OS 10.3.x and AutoRoot v4 or newer.
- Confirm that VoLTE is enabled for the SIM and subscription.
- Back up important data and keep a recovery method available.
- Provide working Wi-Fi or mobile data for the first carrier-data download.
- Check the carrier ID and generated profile on the phone before concluding that VoLTE is working. Correct any APN shown in the phone's normal network settings; a wrong APN can interrupt LTE data.

## Evidence needed to claim support

A Vodafone Romania report should include the exact phone variant and OS version, whether IMS registered, and successful incoming and outgoing LTE calls. Redact phone numbers, IMSI, ICCID, SSH keys, and other private identifiers from any logs or debug reports.

Upstream references: [carrier provisioning and installation](https://github.com/bb10root/bb10-volte#carrier-provisioning) · [Android carrier IDs](https://android.googlesource.com/platform/packages/providers/TelephonyProvider/+/refs/heads/main/assets/latest_carrier_id/carrier_list.textpb)
