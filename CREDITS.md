# Prior art & credits

As far as we have found, the RC 3's stick packet layout and a goggles-as-gamepad bridge are
not published elsewhere. We searched GitHub (repositories and code) and the community
projects below; corrections and links to earlier work are welcome, open an issue.

- **Goggles 3 rooting.** Everything on the goggles side needs root, which this repository
  does not cover. Public methods:
  - OpenGoggles — <https://github.com/morrob955/OpenGoggles> (persistent root via the
    `/cache` `upgrade_test` saved command)
  - GogglesRoot-OpenDJI — <https://github.com/instant-picture/GogglesRoot-OpenDJI>
  - tinkerglass — <https://github.com/tinkerglass-org/tinkerglass>
- **Wider DJI / Goggles 3 reverse engineering**, including DUML/DUSS internals:
  - OpenDJI — <https://github.com/LAP87/OpenDJI>
  - dji-goggles3-device-reference — <https://github.com/wdunn001/dji-goggles3-device-reference>
- **Companion projects from the same work:**
  - dji-goggles3-stereo-3d — <https://github.com/hambats/dji-goggles3-stereo-3d>
    (per-eye 3D on the goggles' panels)

Credits name the upstream repositories; they do not imply those authors endorse this work. If
you are one of them and want the attribution changed or removed, open an issue.
