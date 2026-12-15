"""Checks the decoder against the real capture in data/. Run: python test/test_rc3.py"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import rc3  # noqa: E402

CAPTURE = os.path.join(HERE, "..", "data", "rc3-capture-sim-mode.txt")
pk = list(rc3.read_capture(CAPTURE))
fails = 0


def check(ok, msg):
    global fails
    print(("PASS " if ok else "FAIL ") + msg)
    fails += not ok


check(len(pk) == 12077, f"capture parsed: {len(pk)} packets")
chans = [rc3.channels(p) for _, p in pk]
check(all(192 <= c <= 1792 for ch in chans for c in ch), "every channel within 192..1792")
check(all(min(ch[i] for ch in chans) == 192 and max(ch[i] for ch in chans) == 1792 for i in range(4)),
      "all four channels reach both ends (full throws were recorded)")
check(all(p[6] >> 4 == 0 for _, p in pk), "byte 6 high nibble always 0 (exactly 44 channel bits)")
check(all(s <= 2 for _, p in pk for s in rc3.decode(p).switches), "switch fields only take 0, 1, 2")
check(all(p[0] == 0 and p[7] == 0x40 and p[8] == 0 and p[9] == 0x12 and p[11] == 0 for _, p in pk),
      "bytes 0, 7, 8, 9, 11 constant")

# Order of full-throw sweeps in the capture: one stick at a time, each channel once both ways.
first_full = {}
for t, p in pk:
    for i, c in enumerate(rc3.channels(p)):
        if c in (192, 1792) and (i, c) not in first_full and t - pk[0][0] > 27000:
            first_full[(i, c)] = t
order = [k[0] for k in sorted(first_full, key=first_full.get)]
seq = [order[0]] + [b for a, b in zip(order, order[1:]) if b != a]
check(seq == [2, 3, 1, 0], f"sweep order by channel {seq} = left Y, left X, right Y, right X")

# HID report conversion (mirrors goggles/g3pad.c packet_to_report)
centre = bytes([0, 0xDA, 0x03, 0x1F, 0x30, 0xC0, 0x07, 0x40, 0, 0x12, 0, 0, 0])  # g3pad's default report
r = rc3.gamepad_report(centre)
ax = [int.from_bytes(r[i:i + 2], "little") for i in range(0, 8, 2)]
check(790 <= ax[0] <= 810 and ax[1] == 1600 and 790 <= ax[2] <= 810 and 790 <= ax[3] <= 810,
      f"g3pad default packet -> sticks centred, throttle (left Y) at the bottom: {ax}")


def pack(ch, b10=0, b12=0):
    v = sum(c << (11 * i) for i, c in enumerate(ch))
    return bytes([0]) + v.to_bytes(6, "little") + bytes([0x40, 0, 0x12, b10, 0, b12])


r = rc3.gamepad_report(pack([1792, 1792, 1792, 1792], b10=0xA5, b12=0x80))
ax = [int.from_bytes(r[i:i + 2], "little") for i in range(0, 8, 2)]
check(ax == [1600, 0, 1600, 0] and r[8] == 0x80 and r[9] == 0xA5, f"full up/right -> X,Z=1600, Y,Rz=0 (HID up = low): {ax}")
d = rc3.decode(pack([192, 1792, 992, 992], b10=0xA5, b12=0x80))
check((d.right_x, d.right_y, d.left_y, d.left_x) == (-1.0, 1.0, 0.0, 0.0) and d.start_stop and d.switches == (1, 1, 2, 2),
      "decode: normalised sticks, start/stop bit, switch fields")
check(round(rc3.norm(1600 + 192), 6) == 1.0 and rc3.norm(0) == -1.0, "norm clamps")

print("ALL PASSED" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
