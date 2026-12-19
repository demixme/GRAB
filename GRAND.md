# Seaboard GRAND — protocol & recovery notes for contributors

**The Seaboard GRAND is fully supported (v0.1.52)** — read and write. It is a `0x78`
RISE-family device: it shares the Seaboard RISE's `0x78 3D` / RPN / NRPN write protocol — see
**[RISE-GRAND.md](RISE-GRAND.md)** for that shared base — with a handful of **GRAND-specific
differences** and a compact **87-byte `3A` reply** (vs the RISE's 224). It is **4D — no slide**.
The whole protocol was reverse-engineered from **BabeleDunnit's** Dashboard captures
([issue #6](../../issues/6)); it reports its full state, so everything round-trips.

GRAND-specific differences from the RISE: **3 pedals** + switch types (the RISE has one pedal);
glide stored **inverted** (byte = 127 − v); octave **+64** bias (RISE uses +4); and mode set with a
leading **`RPN 6 = 16` on ch 1** "reset".

> The first-generation GRAND is **not a reflashable microcontroller** like a BLOCK or RISE — it is a
> small embedded-Linux computer, so a dead sound engine is recovered by **re-imaging two microSD
> cards**, not over MIDI. See [microSD card recovery](#microsd-card-recovery-onboard-linux-restore)
> below — GRAB ships a guided recovery wizard for it.

Both `Seaboard RISE…` and `Seaboard GRAND` route to GRAB's RISE page (the `0x78` path). As of v0.1.31
`isBlocksDevice()` excludes "grand" and `rise2::isRisePort()` includes it, so a real GRAND no longer
gets grabbed by the BLOCKS detector (which left it showing no controls while `0x77` timed out).

## Complete protocol (v0.1.52)
Fully reverse-engineered from BabeleDunnit's Dashboard captures (issue #6). The GRAND is a `0x78`
RISE-family device, **4D (no slide)**, with an **87-byte `3A` reply** (`goffset::` in
`Rise2Protocol.h`). It uses the RISE's write protocol with these differences:

**Writes** (`grandMidiMode()` / `writeFor()` in `Rise2Component.cpp`):
| setting | write | notes |
|---|---|---|
| Pedal 1/2/3 CC | `3D 08/0A/0C <cc>` | 3 pedals (RISE has 1) |
| Pedal 1/2/3 type | `3D 09/0B/0D <0\|1>` | Switch/Continuous; **write-only** (not in reply) |
| Glide sensitivity | `3D 17 <v>` | stored **inverted**: byte = 127 − v |
| MPE on/off | `3D 0E <1\|0>` | the mode flag |
| **Mode / channel** | `3D 0E <mpe>`, then **`RPN 6 = 16` on ch 1** (reset), `RPN 6 = <count>` + `RPN 0 = <bend>` on the start channel | MPE: members on ch 2 · Multi/Single: count on the chosen channel. The leading ch-1 reset is mandatory — omitting it makes a channel ≠ 1 read as an MPE-zone start |
| Octave | `NRPN 2 = octave + 64` | RISE uses +4; reads back at byte 78 |
| Transpose | `NRPN 3 = t + 64` | same as RISE; reads back at byte 79 |
| Glide Tracking | `NRPN 0 = <1-4>` | GRAND sends NRPN 0 only (no Slide/NRPN 7); reads back at byte 73 |
| Press Tracking | `NRPN 4 = <0-4>` | "Press Mode" in Multi; reads back at byte 75 |

**Reads** (`goffset::`): model 6, firmware 38, keyCount 62, mode block first 63 / last 64 / master
65 / mpeOn 66, pedals 67/69/71, **glide tracking 73 (1-4), press mode 75 (0-4)**, bend 77, **octave
78, transpose 79** (both +64), glide 80 (un-invert: `127 − byte`), press 81. The GRAND reports all of
these, so everything round-trips — nothing is write-only. (Confirmed by diffing a non-default reply
against a default one, issue #6: transpose +11 → byte 79 = 75, Glide Disabled → 73 = 4, Press Poly →
75 = 0.)

**Editions:** key count (byte 62) distinguishes **Studio (37) / Stage (61-62) / First Edition
(88)**; GRAB sizes the keyboard graphic as `round(keyCount / 12)` octaves. **Live touch rings** are
synthesised from performance MIDI (per-channel note + channel pressure + pitch bend), as the GRAND
has no BLOCKS touch surface. The **program-change wheel** emits ordinary Program Change messages
(not a config setting). Below is the incremental decode history that led here.

## First capture (Oct 2026)
A contributed auto-explore capture (macOS) settles the big question: **the GRAND is a `0x78`
RISE-family device**, not a BLOCKS (`0x77`) one. It answers the ROLI identify
`F0 00 21 10 78 3F F7` with a `0x78 3A` reply, and emits ordinary MPE (pitch bend, channel
pressure, notes). It did **not** stream any `0x77` BLOCKS traffic (so, unlike the Piano 49, it
is *not* dual-protocol).

The GRAND's `3A` reply is **87 bytes** — not the RISE's full 224-byte dump. Decoded header
(differs from the RISE layout):
- offset 6: model `GRND` + format version `1.01`
- offset 14: a hardware/ID code (`SBG-…`; redacted by the anonymiser)
- then version strings `0.0.7` (bootloader), `0.6.9`, `0.6.9`, `1.9.5`
- then a ~22-byte **settings tail** (see below) + checksum

### GRAND config IS the RISE `0x78 3D` protocol (Dashboard capture, Oct 2026)
A **ROLI Dashboard↔GRAND 62 capture** (contributed by Fishbonecreek / BabeleDunnit, macOS,
Dashboard 4.7.2) settles it: **the GRAND is configured with the same `F0 00 21 10 78 3D
<param> <value> F7` set-param protocol as the RISE** — 308 such writes in the session. It does
**not** use `0x77`: Dashboard sent 690 BLOCKS `requestTopology` probes and the GRAND **never
replied** to any (so it is not BLOCKS, not dual-protocol). So the earlier "identity-only,
unmappable" note was wrong — GRAND config is **writable exactly like a RISE**.

Params seen written (mapped against `Rise2Protocol.h` set-param ids):
- `0x08 / 0x0A / 0x0C` = **three pedal CCs** (e.g. 60 / 67 / 66), each with a `0x09 / 0x0B /
  0x0D` companion byte — a **GRAND-specific** feature (a grand has 3 pedals; the RISE has 1).
- `0x0E` = **MIDI mode** (0 = Single, 1 = MPE).
- `0x17` = **Glide sensitivity**.
- No Strike/Slide params — the GRAND is **4D (no slide axis)**; its Dashboard has no Strike
  Sensitivity or Slide CC. This **first** capture was partial; a **full** capture followed and is
  decoded in the next section.

**The 87-byte `3A` reply carries live settings, not just identity.** Its ~22-byte tail is
`3E 01 0F 00 01 | 3C 00 43 00 42 00 | 01 00 01 00 | 30 | 40 40 | 00 0C 00 00` + checksum —
and `3C 00 43 00 42 00` = the three pedal CCs (60/67/66) **echoing the values written**. So the
GRAND is **writable like a RISE and readable** via a GRAND-specific (compact, not 224-byte) offset
map — now decoded in the next section from the full capture.

### Full Dashboard capture (Oct 2026, BabeleDunnit) — GRAND `3A` offset map

A **complete** GRAND 62 Dashboard capture (MIDI Monitor `.mmon`, every pedal + mode + glide
exercised) was decoded by diffing its **28 `0x3A` state dumps**. The reply body (after
`F0 00 21 10 78 3A`) is 80 bytes; offsets below are **from `F0`** (what `rise2::State::at()` uses),
and are the `goffset::` constants in `Rise2Protocol.h`. Verified: pedals read 60/67/66, glide
tracked a 0→127 sweep, key count = 62.

| offset (from F0) | field | notes |
|---|---|---|
| 6 | model | `GRND1.01` |
| 38 | firmware | `0.6.9` |
| 62 | key count | `0x3E` = 62 (GRAND **62**) |
| 67 / 69 / 71 | pedal 1 / 2 / 3 CC | low byte of a 2-byte pair; 60 / 67 / 66 |
| 77 | pitch bend range | 48 default (seen 12/48/60/72) |
| 78 | transpose | 64 = centre |
| 80 / 81 | glide / press sensitivity | 0..127 |

Write params (`3D`), confirmed from the same capture: pedals `08/0A/0C` (+ companion toggles
`09/0B/0D`), MIDI mode `0E` (0 Single / 1 MPE), glide sensitivity `17`.

**All now confirmed** (see "Complete protocol" at the top): the MIDI-mode block reads at offsets
63–66, mode/bend/members write via RPN (with the mandatory `RPN 6 = 16` ch-1 reset), octave/transpose
via NRPN, and glide tracking / press mode / octave / transpose all read back at bytes 73 / 75 / 78 /
79. The sections above are the incremental decode history.

### GRAND Dashboard settings (from the ROLI Dashboard manual, chapter 5)

The Dashboard manual confirms the GRAND's full settings panel — it is the **same set as the RISE**
(the GRAND speaks the same `0x78` dialect), so the RISE write code applies:

- **Pedals** (x3): a **CC** (01–119; presets CC64 Sustain / 65 Portamento / 66 Sostenuto / 67 Soft /
  68 Legato) **and a pedal type** — Switch (auto / press-close / press-open), Continuous (type 1 =
  wiper on ring, e.g. Roland DP-10 / type 2 = wiper on tip). The type is the `0x09 / 0x0B / 0x0D`
  companion byte next to each pedal CC.
- **Pitch:** Octave (±4), Transpose (±semitones), Pitch Bend Range — options **2, 12, 24, 36, 48,
  60, 72, 84, 96** (default 48).
- **Glide:** glide sensitivity / expression curve.
- **MIDI Settings:** Channel Mode (Multi / Single), MPE (On/Off), Ch. Range, Global Channel, and
  Glide/Slide + Press tracking.

**Tracking options (RISE *and* GRAND):** Glide/Slide Tracking (NRPN 0/7) and Press (NRPN 4) are
**Last Played, Highest, Lowest, Disabled**. Press is actually one NRPN-4 enum that Dashboard shows
as two controls: **Press Mode** (Poly Aftertouch = 0, Channel Pressure = 1-4) and **Press Tracking**
(the 1-4 part). GRAB models the whole NRPN as one "Press Mode" dropdown. Confirmed end to end from
BabeleDunnit's sweep captures (issue #6): glide/press sweeps gave 1-4, Press Mode toggles gave 0
(Poly) vs the current tracking value — so `Disabled = 4` is now in GRAB for RISE and GRAND alike.
The pedal type being auto-detected on the RISE but a dropdown on the GRAND matches what we see: the
RISE has one pedal, the GRAND three with explicit type.

**To capture one:** in GRAB, **Advanced… ▸ Capture MIDI** → pick `Seaboard RISE` → **Start** → play
and operate the device (and change settings on it) → **Save to file** → attach the `.txt` to an
issue. That recording is the raw material for refining support.

## Config parameters — reference (GRAND)
Host-side variable names + defaults from ROLI Dashboard's preset files. Smaller exposed set than the
RISE (a different form factor with three pedals). See the RISE table in
[RISE-GRAND.md](RISE-GRAND.md) for the fuller RISE set.

| Dashboard variable | Example value | Notes |
|---|---|---|
| `UseMPE` | true/false | MIDI mode |
| `MIDIStartChannel` / `MIDIEndChannel` | 2 / 16 | |
| `GlideTrackingMode` / `PressureTrackingMode` | Last Played | |
| `pressMode` | Channel Pressure | Poly Aftertouch / Channel Pressure |
| `Octave` / `Transpose` / `PitchBendRange` | 0 / 0 / 48 | |
| `GlideSensitivity` | 115 | (only Glide sensitivity is exposed) |
| `PedalInputCC1/2/3` + `PedalSwitch1/2/3` | 60 / 67 / 66, Switch (auto-detect) | three pedal inputs |

## First Edition GRAND 88 — not yet confirmed
Key count (byte 62) distinguishes the editions; the original **88-key First Edition** is the older
model. On Windows it has been seen to **not answer the ROLI identify at all** (it stays silent, so
GRAB can't read it). This is **not** a GRAB decode bug — the protocol is the same — but likely older
firmware and/or a Windows-MIDI quirk. Workaround: use **Windows MIDI Services** (Windows 11 25H2+),
close ROLI Dashboard / DAWs, and try the **latest** GRAB; a Mac cleanly separates "Windows problem"
from "this firmware". If yours answers, a capture would confirm it for everyone
([issue #14](../../issues/14)).

## microSD card recovery (onboard-Linux restore)

The first-generation Seaboard GRAND is **not a reflashable microcontroller** like a BLOCK or RISE —
it is a small embedded-Linux computer (an i.MX6 Quad **Voipac "REX" computer-on-module**, U-Boot
2014, Buildroot, with the Equator sound engine running onboard). **Nothing GRAB does over MIDI can
repair it**, because its fault is in the onboard OS/data, not in any settings the `0x78` dialect
reaches. GRAB can still read a GRAND's identity and settings; it cannot restore the engine.

### The dead-engine wire signature (how to recognise it)
A healthy GRAND answers the identify `F0 00 21 10 78 3F F7` with its `0x78 3A` reply (the live-settings
dump decoded above — the serial sits at **offset 14**, `SBG-…`). The `3A` is produced by the **onboard
engine**. A GRAND whose engine never comes up answers the identify with **only a pitch-bend reset
`E0 00 40` and never sends the `3A`** — the keybed↔USB-MIDI bridge is alive but the engine is not.
Symptoms owners report: **sound-dial LED spins indefinitely**, not recognised by Dashboard/Equator,
but still usable as a USB-MIDI controller. (Confirmed from maximaliks-hub's teardown + wire capture,
issue #6 — an independent cross-check of the engine-down diagnosis.)

### ROLI's own fix: re-image two microSD cards
Behind the sound dial the GRAND carries a REX module and **two microSD slots** (CN4 = SD1 top,
CN11 = SD2 bottom). **Luminary ROLI's official 2021 repair** — published to owners as *"Seaboard GRAND
Repair Procedure"* + *"Rewriting Seaboard GRAND microSD Cards"* — is simply to **raw-image both cards**
from ROLI's disk images. No bootloader entry, no special tooling; a plain block-image write
(`Win32 Disk Imager` on Windows, `dd … bs=131072` on macOS/Linux).

The two images (release **seaboard-os-2.0.0**), verified here by reading their partition tables:

| Sticker | File | Size | Partition layout (confirmed from MBR) | Role | Slot |
|---|---|---|---|---|---|
| **Blue** | `seaboard-os-2.0.0(Blue).data` | 3.85 GB | one FAT32 (type `0x0c`) spanning the card | **Sound package / sample data** | SD1 (CN4, **top**) |
| **Yellow/White** | `seaboard-os-2.0.0(Yellow).img` | 1.79 GB | FAT32 `Boot grand` 8.4 MB (`u-boot`/`boot.scr`) + Linux rootfs ~1.77 GB (type `0x83`) | **Bootloader + OS** | SD2 (CN11, **bottom**) |

This maps exactly onto a common failure: a **blank SD1** (missing Blue sound package) leaves the OS
booting but the engine with no library → dial spins forever, MIDI bridge still works. Re-imaging the
Blue card (and Yellow for a clean OS) restores it.

**SHA-256** (so a download can be verified byte-for-byte before any card is written):
- Blue `seaboard-os-2.0.0(Blue).data` — `3b110dc67530241a53cff494d3b1c0f543a8c1dd74f5a9bb8c1bf21a81e0309f`
- Yellow `seaboard-os-2.0.0(Yellow).img` — `cc4eee1392a320b6778f29f6ca916c63a840aab57ce1d22dffcf8aeea9ecb0f4`

### Procedure summary (full steps in ROLI's two PDFs)
1. Unplug everything; Torx **M4**; remove the 13 countersunk screws (14 mm with brass feet / 12 mm) from
   the underside, lifting the chassis carefully.
2. Lift the top chassis near the sound dial and **disconnect the blue sound-dial wire first** — then the
   top comes off, exposing the GRAND PCB.
3. **Remove the REX module** (keep its **blue foam heat-sink pad**); cards may be taped down.
4. Open both SD holders, remove both cards, and **raw-write** each image to a card (any **≥4 GB** microSD;
   the originals were 4 GB). On Windows, Win32 Disk Imager will later offer to "format" the Linux
   partition — **always Cancel**, never format.
5. Reinsert **blue top / yellow bottom**, refit the REX module (2 mm gap, wire tucked under), reconnect the
   sound-dial wire, reassemble.
6. Power on: the **sound-dial LED cycles for ~1 minute (a first-boot update/provision pass)**, then settles
   at the **12 o'clock** position = success. Reconnect over USB; a `3A` identify reply now = recovered.
   (That ~1-min update pass is almost certainly the same behaviour behind the undocumented centre-button
   `66 0B` beacon owners have seen — the update path, which needs the data card present to complete.)

### GRAB's guided recovery flow (shipped)
GRAB implements this end to end at **Advanced… ▸ Recover Seaboard GRAND (microSD)**
([`src/gui/GrandRecoveryPanel.h`](src/gui/GrandRecoveryPanel.h)):
1. **Ownership** — the owner enters their GRAND serial (`SBG-…`), validated against the server
   (Phase 2 will add a serial-plate photo for dead units the maintainer approves).
2. **Download + verify** — GRAB streams the two images (and ROLI's two repair PDFs) from the gated
   endpoint and **SHA-256-verifies each** against the manifest before anything is written. Downloads
   use **HTTP Range in 256 MiB chunks** (the host caps a single response ~1 GB) and hash inline, so
   there is no separate verify pass.
3. **Write** — GRAB generates the exact imager/`dd` commands and **hands the raw-disk write to a
   trusted imager** (balenaEtcher / Win32 Disk Imager / `dd`); it never writes a block device itself,
   since picking the wrong disk would wipe the owner's own drive.
4. **Guide** — it walks the teardown/reassembly, and the two ROLI PDFs open in the system viewer
   (gated, owner-only) for the full illustrated steps.

Server side: [`server/grand.php`](server/grand.php) serves a public **manifest**, a serial-gated
**unlock** (returns per-file download URLs + a `docs` array for the PDFs), and a Range-capable
**download**. The images/PDFs live **outside the web root** in `grandMediaDir` (self-resolving to
`<home>/private/grand-media`) — never on a public path.

### Provenance & distribution
These images and PDFs are **Luminary/ROLI property**. Luminary discontinued the GRAND, withdrew all
support and spares, and **published this procedure to owners** telling them to download and write these
images themselves — so owner self-service is the explicit intent — but the files are still proprietary
and **must not be publicly re-hosted**. GRAB's flow keeps them gated: held privately on demix.me and
released only through GRAB to verified owners. The bundle is **gitignored** in this repo (never
committed).

## Adding / refining support
1. Connect the device and run ROLI Dashboard. Capture its MIDI as you change one setting at a time
   (move each slider / toggle each option). The GRAND uses plain `0x78` SysEx, so a MIDI monitor or
   `seaprobe raw` (if you can see the port) reveals the exact `<param> <value>` bytes per setting.
   (`tools/decode-capture.sh` auto-detects USB vs BLE.)
2. Compare with the tables above. `seaprobe rise2 identify` shows whether the device answers the
   identify request and how long the reply is (the GRAND's is 87 bytes).
3. Extend `src/common/Rise2Protocol.h` (the `goffset::` map / set-param ids) and
   `src/gui/Rise2Component.cpp`.
4. Please re-verify every value on your firmware and note the model + firmware version in the PR.

## Sources
- **BabeleDunnit / Fishbonecreek** — Dashboard↔GRAND 62 captures that cracked the config
  ([issue #6](../../issues/6)).
- **maximaliks-hub** — GRAND Stage teardown + dead-engine wire capture (issue #6).
- **Liz** — knowledge and understanding of the GRAND's onboard microSD system, which shaped the
  recovery flow.
- ROLI Dashboard manual (chapter 5) and `.mode` preset files (local install), decoded here.
- The shared Seaboard RISE `0x78` / RPN / NRPN base protocol: **[RISE-GRAND.md](RISE-GRAND.md)**.
