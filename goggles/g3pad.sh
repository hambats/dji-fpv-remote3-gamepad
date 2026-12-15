#!/system/bin/sh
# Turn on the FPV-controller gamepad: hooked gfsk agent (stick source) + FunctionFS HID gadget (g3pad).
# Runtime only; a goggles restart (or `g3pad.sh off`) removes everything.
# Run detached: re-binding the USB gadget drops the adb session that started it.
D=/data/local/tmp/g3view
G=/sys/kernel/config/usb_gadget/g1
F=/dev/usb-ffs/hid
exec >> $D/g3pad_setup.log 2>&1
echo "=== $(date) g3pad.sh ${1:-on}"

if [ "$1" = "off" ]; then
  kill $(pidof g3pad) 2>/dev/null
  rm -f $G/configs/c.1/f9
  echo "" > $G/UDC; sleep 1; echo f9100000.usb > $G/UDC
  kill $(pidof dji_gfsk_agent) 2>/dev/null; sleep 1
  runcon u:r:init:s0 /system/bin/setprop ctl.start dji_gfsk_agent
  echo "off: gadget relinked without HID, stock gfsk agent restarted"
  exit 0
fi

# 1. stick source: dji_gfsk_agent with g3hook.so (publishes packets on @g3stick)
P=$(pidof dji_gfsk_agent)
if [ -z "$P" ] || ! grep -q g3hook /proc/$P/maps 2>/dev/null; then
  runcon u:r:init:s0 /system/bin/setprop ctl.stop dji_gfsk_agent
  sleep 1
  G3HOOK_LOG=/dev/null LD_PRELOAD=/data/local/tmp/g3hook.so setsid /system/bin/dji_gfsk_agent </dev/null >/dev/null 2>&1 &
  sleep 2
fi
echo "agent pid $(pidof dji_gfsk_agent), hooked: $(grep -c g3hook /proc/$(pidof dji_gfsk_agent)/maps)"

# 2. FunctionFS instance for the HID function
mkdir -p $G/functions/ffs.hid
mkdir -p $F
grep -q " $F " /proc/mounts || mount -t functionfs hid $F
echo "ffs mounted: $(grep -c " $F " /proc/mounts)"

# 3. g3pad writes the descriptors (the function is only usable after that)
kill $(pidof g3pad) 2>/dev/null; sleep 0.5
setsid $D/g3pad $F > $D/g3pad.log 2>&1 < /dev/null &
sleep 1
echo "g3pad pid $(pidof g3pad)"

# 4. link next to acm+adb and re-bind so the host re-enumerates with the gamepad
[ -e $G/configs/c.1/f9 ] || ln -s $G/functions/ffs.hid $G/configs/c.1/f9
echo "udc before: $(cat $G/UDC)"
echo "" > $G/UDC
sleep 1
echo f9100000.usb > $G/UDC
sleep 3
echo "udc after: $(cat $G/UDC); config: $(ls $G/configs/c.1 | tr '\n' ' ')"
echo "adbd: $(pidof adbd)"
