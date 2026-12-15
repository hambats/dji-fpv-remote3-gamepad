#!/usr/bin/env python3
"""Decode DJI FPV Remote Controller 3 stick packets (13 bytes). Python 3.8+, standard library only.

    python rc3.py summary  capture.txt     channel ranges, centres, switch/button activity
    python rc3.py timeline capture.txt     when each stick left centre, and every switch/button change
    python rc3.py csv      capture.txt     one row per packet: t_ms, sticks (-1..1), switches, buttons

Capture format (what goggles/g3hook.c writes): "<ms> PKT <13 hex bytes>" per changed packet;
lines starting with '#' and other tags are ignored.

As a library:
    from rc3 import decode
    d = decode(packet_bytes)        # d.left_x, d.left_y, d.right_x, d.right_y in -1..1 (up/right = +1)
"""
import sys
from typing import Iterator, List, NamedTuple, Tuple

PACKET_LEN = 13
RAW_MIN, RAW_CENTRE, RAW_MAX = 192, 992, 1792   # observed on hardware; 992 = midpoint
HALF_SPAN = (RAW_MAX - RAW_MIN) / 2


class Rc3(NamedTuple):
    raw: Tuple[int, int, int, int]   # ch0 right X, ch1 right Y, ch2 left Y, ch3 left X (192..1792)
    right_x: float
    right_y: float
    left_y: float
    left_x: float
    switches: Tuple[int, int, int, int]   # byte 10 as four 2-bit fields, bits 1-0 first (0, 1 or 2)
    buttons: int                          # byte 12; bit 7 = start/stop held (seen on the 06/05 path)

    @property
    def start_stop(self) -> bool:
        return bool(self.buttons & 0x80)


def channels(p: bytes) -> Tuple[int, int, int, int]:
    """The four 11-bit channels packed little-endian in bytes 1..6 (bit 0 = byte 1 bit 0)."""
    v = int.from_bytes(p[1:7], "little")
    return tuple((v >> (11 * i)) & 0x7FF for i in range(4))  # type: ignore[return-value]


def norm(raw: int) -> float:
    """Raw channel to -1..1, centre 992. Up and right are positive on the RC 3."""
    return max(-1.0, min(1.0, (raw - RAW_CENTRE) / HALF_SPAN))


def decode(p: bytes) -> Rc3:
    if len(p) != PACKET_LEN:
        raise ValueError(f"expected {PACKET_LEN} bytes, got {len(p)}")
    ch = channels(p)
    sw = tuple((p[10] >> (2 * i)) & 3 for i in range(4))
    return Rc3(ch, norm(ch[0]), norm(ch[1]), norm(ch[2]), norm(ch[3]), sw, p[12])  # type: ignore[arg-type]


def gamepad_report(p: bytes) -> bytes:
    """The 10-byte axes+buttons part of the HID report goggles/g3pad.c sends (heartbeat byte not included).

    X, Y = left stick, Z, Rz = right stick, uint16 LE 0..1600; Y axes inverted (HID: up = low);
    then byte 12 (buttons 1-8) and byte 10 (buttons 9-16)."""
    ch = channels(p)

    def axis(raw: int, invert: bool) -> int:
        v = max(0, min(1600, raw - RAW_MIN))
        return 1600 - v if invert else v

    ax = (axis(ch[3], False), axis(ch[2], True), axis(ch[0], False), axis(ch[1], True))
    return b"".join(a.to_bytes(2, "little") for a in ax) + bytes((p[12], p[10]))


def read_capture(path: str) -> Iterator[Tuple[int, bytes]]:
    with open(path, encoding="ascii", errors="replace") as f:
        for line in f:
            t = line.split()
            if len(t) == 2 + PACKET_LEN and t[1] == "PKT":
                yield int(t[0]), bytes(int(x, 16) for x in t[2:])


NAMES = ("right X", "right Y", "left Y", "left X")


def summary(pk: List[Tuple[int, bytes]]) -> None:
    span = (pk[-1][0] - pk[0][0]) / 1000
    print(f"{len(pk)} changed packets over {span:.1f} s")
    for i in range(4):
        col = sorted(channels(p)[i] for _, p in pk)
        n = len(col)
        print(f"ch{i} {NAMES[i]:8s} min {col[0]:4d}  p1 {col[n // 100]:4d}  median {col[n // 2]:4d}  "
              f"p99 {col[n * 99 // 100]:4d}  max {col[-1]:4d}")
    for i in range(4):
        seen = sorted({decode(p).switches[i] for _, p in pk})
        print(f"switch field {i} (byte 10 bits {2 * i + 1}-{2 * i}): positions seen {seen}")
    bits = [b for b in range(8) if any(p[12] >> b & 1 for _, p in pk)]
    print(f"button bits seen in byte 12: {bits or 'none'}")
    fixed = [i for i in (0, 7, 8, 9, 11) if len({p[i] for _, p in pk}) == 1]
    print("constant bytes: " + ", ".join(f"b{i}={pk[0][1][i]:02x}" for i in fixed))


def timeline(pk: List[Tuple[int, bytes]]) -> None:
    t0 = pk[0][0]
    active = {}
    last_sw = None
    for t, p in pk:
        d = decode(p)
        s = (t - t0) / 1000
        for i, v in enumerate((d.right_x, d.right_y, d.left_y, d.left_x)):
            state = "+" if v > 0.375 else "-" if v < -0.375 else None
            cur = active.get(i)
            if cur and cur[0] != state:
                print(f"{cur[1]:7.2f}-{s:7.2f}s  {NAMES[i]:8s} {'up/right' if cur[0] == '+' else 'down/left':9s} peak {cur[2]:+.2f}")
                active.pop(i)
                cur = None
            if state and not cur:
                active[i] = [state, s, v]
            elif state:
                cur[2] = max(cur[2], v) if state == "+" else min(cur[2], v)
        sw = (d.switches, d.buttons)
        if sw != last_sw:
            print(f"{s:7.2f}s           switches {d.switches}  buttons {d.buttons:08b}")
            last_sw = sw


def csv(pk: List[Tuple[int, bytes]]) -> None:
    print("t_ms,left_x,left_y,right_x,right_y,sw0,sw1,sw2,sw3,buttons")
    for t, p in pk:
        d = decode(p)
        print(f"{t},{d.left_x:.4f},{d.left_y:.4f},{d.right_x:.4f},{d.right_y:.4f},"
              + ",".join(map(str, d.switches)) + f",{d.buttons}")


def main(argv: List[str]) -> int:
    if len(argv) != 3 or argv[1] not in ("summary", "timeline", "csv"):
        print(__doc__)
        return 2
    pk = list(read_capture(argv[2]))
    if not pk:
        print("no PKT lines found")
        return 1
    {"summary": summary, "timeline": timeline, "csv": csv}[argv[1]](pk)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
