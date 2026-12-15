# dji-fpv-remote3-gamepad

Your DJI FPV Remote Controller 3 is a good set of gimbals with proper throws, switches and
buttons. Out of the box it only talks to DJI aircraft and the DJI Goggles 3. This project gets
its sticks out, so the same controller in your hands can fly a simulator on a phone, a handheld
or a PC.

Plug rooted Goggles 3 into a host over USB, turn the RC 3 on, and the host sees an ordinary
**USB gamepad**: four axes, sixteen buttons, no driver. Underneath that is the part that
was missing: **the RC 3's stick packet, decoded**, and where to read it on the goggles.

- [`docs/PROTOCOL.md`](docs/PROTOCOL.md) — the 13-byte packet byte by byte, the channel map,
  ranges and rate, the two places to tap it on the goggles, and the HID report layout. Every
  claim is tagged `[fact]` or `[inference]`.
- [`data/rc3-capture-sim-mode.txt`](data/rc3-capture-sim-mode.txt) — a real 76-second capture
  (12,077 changed packets): each stick swept fully both ways, then the switches and buttons.
  Check our reading of it, or use it to test your own decoder.
- [`tools/rc3.py`](tools/rc3.py) — a dependency-free decoder: library plus `summary`,
  `timeline` and `csv` commands.
- [`goggles/`](goggles/) — the goggles side: `g3hook.c` (reads the packets inside DJI's
  controller-link service without changing what it does), `g3pad.c` (the USB gamepad, via
  FunctionFS) and `g3pad.sh` (turns it on and off).

> Scope: everything here **reads** what the goggles already receive. Nothing transmits, and
> nothing changes how the controller, the goggles or an aircraft behave.

## The short version

```
byte:  0    1    2    3    4    5    6    7    8    9    10   11   12
      00 | four 11-bit channels, LE  | 40   00   12 | SW | 00 | BTN
```

- **Channels** (bytes 1–6, little-endian, 11 bits each, 192–1792, centre ~992):
  ch0 right X, ch1 right Y, ch2 left Y, ch3 left X. Up and right are high.
- **Mode 2:** left Y throttle, left X yaw, right Y pitch, right X roll.
- **Switches** (byte 10): four 2-bit fields, values 0–2.
- **Buttons** (byte 12): one bit each; bit 7 is start/stop.
- **Rate:** about 196 packets per second.

## Try the decoder on the real capture

```sh
python tools/rc3.py summary  data/rc3-capture-sim-mode.txt
python tools/rc3.py timeline data/rc3-capture-sim-mode.txt
python test/test_rc3.py
```

```python
from rc3 import decode
d = decode(packet)          # 13 bytes
d.left_y, d.right_x         # -1..1, up/right positive
d.switches, d.start_stop    # (0..2, 0..2, 0..2, 0..2), bool
```

## Run the gamepad on your goggles

Needs **root** on the Goggles 3 (this repo does not cover rooting; see
[CREDITS](CREDITS.md) for public methods) and the Android NDK to build.

```sh
cd goggles && ./build.sh            # or build.ps1 on Windows; makes out/g3hook.so, out/g3pad, out/g3pad.sh
adb push out/g3hook.so /data/local/tmp/
adb shell mkdir -p /data/local/tmp/g3view
adb push out/g3pad out/g3pad.sh /data/local/tmp/g3view/
adb shell chmod 755 /data/local/tmp/g3view/g3pad /data/local/tmp/g3view/g3pad.sh
adb shell "setsid sh /data/local/tmp/g3view/g3pad.sh </dev/null >/dev/null 2>&1 &"
```

`g3pad.sh` assumes the goggles' USB gadget is `g1` on controller `f9100000.usb`, as on the unit
it was written for; check `/sys/kernel/config/usb_gadget` on yours. Run it detached as shown: re-binding the USB gadget drops the adb session that started it. The
host then re-enumerates the goggles with a gamepad next to adb. `g3pad.sh off` removes it and
restarts DJI's stock service, and so does a reboot. It writes nothing to flash.

What it does, step by step (`g3pad.sh`, about 50 lines; read it before running):
1. restarts `dji_gfsk_agent` with `g3hook.so` preloaded, which publishes every packet on the
   abstract socket `@g3stick`
2. mounts a FunctionFS instance for the HID function
3. starts `g3pad`, which writes the gamepad descriptors
4. links the function next to ACM and adb and re-binds the gadget

On the host, calibrate as you would any controller: centre, full throws, then record each
switch position as the set of buttons it holds (switches arrive as button pairs on 9–16).
`docs/PROTOCOL.md` explains the report and the heartbeat axis that keeps held-still sticks
from looking like a lost link.

## How it was checked

| What | How | Result |
|---|---|---|
| Packet layout | Every byte profiled across the real capture | channels 192–1792 on all four sticks, byte 6 top nibble always 0, switch fields only 0–2, bytes 0/7/8/9/11 constant |
| Channel map | Order of the full-throw sweeps in the capture | left Y, left X, right Y, right X, one at a time; checked by `test/test_rc3.py` |
| In use | The gamepad drove a flight simulator in Mode 2 on an Android handheld | flown, including the heartbeat fix for held-still sticks |
| Start/stop bit | Used in flight on the 06/05 path | byte 12 bit 7 |
| Goggles code | Built with the NDK (`-Wall -Wextra`) | no warnings |

Tested on one RC 3 and one Goggles 3. Other firmware may differ; check with the decoder first.

## Not known yet

- Which physical switch is which byte-10 field, and which buttons bits 0, 2 and 3 are. The
  capture shows them moving but nobody wrote down the order.
- What bytes 7–9 (`40 00 12`) mean. They never changed.
- Whether the in-flight 06/05 frames carry the same whole layout. Only byte 12 has been
  checked there.

If you have an RC 3, a labelled capture would settle the first point: open an issue.

## License

MIT, see [LICENSE](LICENSE). DJI, DJI FPV Remote Controller 3 and DJI Goggles 3 are DJI
trademarks; this project is not affiliated with or endorsed by DJI and contains no DJI code.
