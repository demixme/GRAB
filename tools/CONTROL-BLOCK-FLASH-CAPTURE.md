# Capturing a Dashboard → Control Block firmware flash (BLE) — DRAFT

> **Status: DRAFT.** This guide is being written to unblock
> [issue #74](https://github.com/demixme/GRAB/issues/74) (GRAB can't yet flash a Control
> Block directly — the device never ACKs the first firmware packet). Steps below are not
> yet validated end-to-end on a Control Block; corrections welcome.

## Why we want this

GRAB's BLOCKS flasher is built and hardware-validated on a **master** block (Seaboard Block).
A **Control Block** (Live / Loop / Touch / Developer) is normally a DNA slave — ROLI Dashboard
pushes its firmware **through** the Lightpad/Seaboard it's snapped onto. GRAB doesn't drive that
path, so a flash aimed at a Control Block times out at **packet 0** (see
[FlashPanel.h](../src/gui/FlashPanel.h) and #65).

We already have a BLE capture of Dashboard flashing a **Seaboard Block**
([FIRMWARE.md §"BLOCKS on-wire flash over BLE"](../FIRMWARE.md)). What's missing is the
equivalent for a **Control Block**: the **begin-update / addressing** Dashboard uses to target
a block that is *not* the directly-connected master. A capture of that handshake lets us diff it
against GRAB's and add Control Block support.

## What a good capture needs to show

- The **begin-update** command Dashboard sends (does it address the host master, or the
  attached control block by **topology index**?).
- The **first `firmwareUpdatePacket`** and how it's **acknowledged** — the exact thing GRAB's
  version doesn't get an ACK for.
- Whether the stream is addressed to the host and *routed* to the slave, or sent to the slave
  directly.

A **same-version reflash** (flash `control 1.1.0` onto a block already on 1.1.0) captures the
whole sequence at the **lowest risk** — nothing changes on the device.

## Safety first

- **Battery ≥ 50%, ideally full.** A flash that loses power part-way can brick the block. (The
  #65 unit stalled at 25% on a low/unstable charge and completed once fully charged.)
- **Don't disconnect** mid-flash.
- Prefer a **same-version reflash** so a failed capture can't downgrade or corrupt anything.
- Only do this on a block you're willing to reflash. A healthy, working block is low-risk with a
  same-version reflash, but it is never zero-risk.

## Setup

- A **Control Block** (Live / Loop / Touch) **snapped onto a Lightpad or Seaboard Block** — the
  normal configuration Dashboard flashes it in. (If you have an isolated Control Block on its own
  BLE link, as in #65, capture that too — it's a useful second data point.)
- **ROLI Dashboard** able to see the device and offer / allow a firmware update.
- The **`control` firmware** `.syx` (1.1.0) if doing a manual same-version reflash — GRAB's
  **Advanced ▸ Download firmware for archiving** fetches it, or Dashboard supplies it.

---

> **Note on the general capture guide.** [`tools/CAPTURE-DASHBOARD.md`](CAPTURE-DASHBOARD.md)
> covers capturing Dashboard ↔ device traffic, but its macOS route (Method C, the MIDI Monitor
> "spy") **only sees the app-layer MIDI** — it catches the heartbeat, **not** the firmware
> flash, which rides a private BLE route *below* the app. For a flash capture you must go to the
> **Bluetooth HCI layer**, i.e. PacketLogger (macOS) or etwdump (Windows) below.

## Capturing on macOS (PacketLogger) — primary

macOS can log Bluetooth HCI below the app with Apple's **PacketLogger**.

1. Install **PacketLogger** — it ships in **Additional Tools for Xcode** (download from
   developer.apple.com → "More Downloads" → *Additional Tools for Xcode*; PacketLogger is under
   `Hardware/`). No full Xcode needed.
   - *Alternative:* Apple's **Bluetooth developer logging profile** enables a richer `PacketLogger`
     trace, but the plain app is enough.
2. Launch **PacketLogger** → **File ▸ New ▸ Live Capture** (or the "Record" button). You'll see
   live HCI/ATT traffic.
3. Get the block connected to Dashboard as usual (over BLE), **then start the capture** so the
   whole flash is in the log.
4. In Dashboard, trigger the update:
   - If Dashboard offers an update, **start it**; or
   - use **manual / "update from file"** and point it at the `control 1.1.0` `.syx` for a
     same-version reflash.
5. Let it **run to completion** and the device reboot. **Stop** the capture.
6. **File ▸ Save As** → `.pklg`. (Wireshark ≥ 4.x opens `.pklg`; you can also
   **File ▸ Export** to `.pcapng` there if you prefer.)

## Capturing on Windows (Wireshark etwdump) — alternative

Same method we used for the Seaboard Block (see
[FIRMWARE.md §"Capture method (BLE HCI, below the app)"](../FIRMWARE.md)):

1. **Wireshark ≥ 4.7.3** (we used 5.0.0rc2), run **as Administrator**.
2. Interface **`etwdump`** → provider **"Bluetooth Host Radio
   (Microsoft-Windows-BTH-BTHPORT)"**.
3. Start the capture, then in Dashboard do the update (manual same-version reflash is safest).
4. Let it finish + reboot; stop; **save as `.pcapng`**.

On the wire (both platforms): host→device is **ATT Write Command `0x52`** on the BLE-MIDI
characteristic; device→host is **Handle Value Notification `0x1b`**. Long SysEx is split across
BLE-MIDI fragments.

---

## Decode

From the repo, once you have a `.pcapng` (convert a `.pklg` in Wireshark first if needed):

```
tools/decode-capture.sh <capture>.pcapng
```

It auto-detects BLE and runs `seadecode --blemidi` over the ATT writes (`0x52`) and
notifications (`0x1b`), reassembling the BLE-MIDI fragments.

## Hand off

Attach the raw **`.pklg` / `.pcapng`** to [#74](https://github.com/demixme/GRAB/issues/74) (or
send it over) — the raw capture is the valuable part; I'll decode and pull out the begin-update
+ addressing + ACK sequence. A one-line note of **which block, attached to what, which firmware
version → which version** helps.

## Open questions (to resolve with the first good capture)

- Is the flash addressed to the **host master** and routed to the slave by topology index, or
  sent to the **Control Block directly**?
- What **begin-update** message precedes the first `firmwareUpdatePacket`, and does GRAB send it?
- Does the Control Block use the **same per-packet ACK** (`0x77`) as the Seaboard Block, or a
  different reply?
- Does an **isolated Control Block on its own BLE link** (the #65 case) use the same sequence as
  one attached to a host?
