# DJI FPV Remote Controller 3 — stick packet reference

How the RC 3's sticks, switches and buttons arrive on the DJI Goggles 3, where they can be
read, and how this project turns them into a standard USB gamepad.

Every claim is tagged:
- **[fact]** observed directly: in the real capture in `data/`, in running code, or in flight.
- **[inference]** reasoned from evidence but not confirmed independently.

Nothing here transmits anything. Both taps only read what the goggles already receive.

## 1. The 13-byte packet

```
byte:  0    1    2    3    4    5    6    7    8    9    10   11   12
      00 | four 11-bit channels, LE  | 40   00   12 | SW | 00 | BTN
```

| Bytes | Meaning | Status |
|---|---|---|
| 0 | always `00` | [fact] constant across the capture |
| 1–6 | four 11-bit channels, little-endian, bit 0 = byte 1 bit 0 (44 bits; the top nibble of byte 6 is always 0) | [fact] |
| 7, 8, 9 | always `40 00 12` | [fact] constant in the capture; meaning unknown |
| 10 | switches: four 2-bit fields (bits 1-0, 3-2, 5-4, 7-6), each 0, 1 or 2 | fields and values [fact]; that each field is one 3-position switch [inference] |
| 11 | always `00` | [fact] constant in the capture |
| 12 | buttons, one bit each; bit 7 is set while **start/stop** is held | bit 7 [fact] (used in flight); bits 0, 2, 3 seen, their physical buttons not labelled |

Decoding the channels:

```python
v = int.from_bytes(p[1:7], "little")
ch = [(v >> (11 * i)) & 0x7FF for i in range(4)]
```

### Channels

| Channel | Stick | Direction | Status |
|---|---|---|---|
| ch0 | right stick X | right = high | [fact] |
| ch1 | right stick Y | up = high | [fact] |
| ch2 | left stick Y | up = high | [fact] |
| ch3 | left stick X | right = high | [fact] |

- **Range:** 192 to 1792 (1600 steps). Every channel hits both ends in the capture. [fact]
- **Centre:** about 992; the capture's medians are 986–992, a few counts of trim. [fact]
- **Left stick Y does not self-centre** in the capture (it sits at 192 for the first 27 s);
  treat it as throttle. [fact] for this unit; the RC 3's throttle centring is set mechanically.
- In **Mode 2** (throttle left) that gives: left Y = throttle, left X = yaw, right Y = pitch,
  right X = roll. This mapping has been flown in a simulator over the gamepad below. [fact]

Evidence for the channel map: the capture records one stick at a time being swept fully both
ways, in the order left Y, left X, right Y, right X (`test/test_rc3.py` checks this order), and
the same map drove a flight simulator through `g3pad`.

### Rate

About **196 packets per second** while the RC 3 is linked to the goggles (15,000 packets in
about 76 s in the capture). [fact] The capture file keeps only packets that changed, so it has
fewer lines than that.

## 2. Where to read it on the Goggles 3

Both need root (see [CREDITS](../CREDITS.md) for public rooting methods). Both are runtime-only:
restarting the DJI service, or rebooting, removes them.

### A. Without a drone: inside `dji_gfsk_agent` (full stream, ~196 Hz)

With no aircraft linked, the RC 3 talks to the goggles and `dji_gfsk_agent` receives the
stick packets. Its `gfsk_stick_fwd()` compares each incoming packet with the previous one using
`memcmp(last, packet, 13)`. [fact]

`goggles/g3hook.c` is an `LD_PRELOAD` library that wraps `memcmp`: every call with length 13
hands the second argument to the tap, then calls the real `memcmp`, so the agent behaves
exactly as before. [fact] It also logs the agent's own forwards from `duss_event_send`
(command `0x0102` = the raw 13 bytes, `0x0605` = RC channels), sampled at 4 Hz. [fact]

Output:
- every packet as a 13-byte datagram on the abstract Unix socket `@g3stick`
- changed packets as text lines to `G3HOOK_LOG` (default `/data/local/tmp/sticks.txt`),
  the format of `data/rc3-capture-sim-mode.txt`

Caveat: any other 13-byte `memcmp` in that process would also be reported. None showed up
in the capture (every line decodes to plausible stick data), but nothing rules it out. [inference]

### B. With a drone: DUML 06/05 inside `dji_glasses` (on change)

In flight, `dji_glasses` receives DJI's internal bus as datagrams through `recvfrom()`; each
frame starts with `21 12 ad de` and a 24-byte header (u16 cmd_id at +16, u16 cmd_set at +18,
u32 payload length at +20). [fact] Command set 6, id 5 carries the controller's state on change,
and its byte 12 has bit 7 set while start/stop is held. [fact] (A `recvfrom` wrapper that copies
those frames out is how this was used in flight; it is not part of this repository.)

That the 06/05 payload is the same 13-byte layout as above is [inference]: only byte 12 has
been checked on that path.

## 3. The gamepad: `goggles/g3pad.c`

Turns the goggles into a USB HID gamepad for whatever they are plugged into (Android phone or
handheld, PC). The kernel has no `f_hid`, so it uses **FunctionFS**: `g3pad` writes the HID
interface, HID class and interrupt-IN endpoint descriptors to `ep0`, answers the class requests
(GET_DESCRIPTOR report/HID, SET_IDLE, SET_PROTOCOL, GET_REPORT, GET_IDLE, GET_PROTOCOL) and writes
11-byte input reports to `ep1`. [fact] `goggles/g3pad.sh` restarts `dji_gfsk_agent` with the tap,
mounts FunctionFS, adds the function next to the existing ACM and adb functions and re-binds the
gadget so the host re-enumerates. [fact]

### Report (11 bytes)

| Bytes | Usage | From |
|---|---|---|
| 0–1 | X — left stick X | ch3 − 192, clamped 0..1600 |
| 2–3 | Y — left stick Y | 1600 − (ch2 − 192): **inverted**, HID/Android "up = low" |
| 4–5 | Z — right stick X | ch0 − 192 |
| 6–7 | Rz — right stick Y | 1600 − (ch1 − 192): inverted |
| 8 | buttons 1–8 | packet byte 12 |
| 9 | buttons 9–16 | packet byte 10 (so a 3-position switch shows as a pair of buttons) |
| 10 | Dial — heartbeat | flips 0 ↔ 255 every 8 fresh packets (~12 Hz) |

**Why the heartbeat:** hosts report an axis only when it changes, so sticks held perfectly
still sent nothing and a simulator's "no fresh input for 1 s" check cut the motors mid-flight.
The Dial flips only when new packets arrive from the tap, so a live link always changes
something and a dead link (frozen report) still fails safe. Dial sorts after Rz, so hosts that
number axes by usage (Windows, SDL) keep X, Y, Z, Rz as axes 0–3. [fact]

**Default report** before any packet arrives: sticks centred, throttle (left Y) at the bottom,
no buttons. [fact]

### Calibrating on the host

Because switches arrive as bit patterns across buttons 9–16, a good host-side setup is:
centre (wait for still sticks), full throws per axis, then move each switch through its
positions and record the **set** of held buttons at each one. A function (arm, pause...) is
then bound to one pattern of one switch. Throttle should use endpoints only, since it may not
self-centre.
