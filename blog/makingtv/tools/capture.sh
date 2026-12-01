#!/bin/bash
# The Terminal Velocity post's captures: native machines (scripts/tvnet-duo.sh, scripts/tvrun.sh) at the page's
# settings (640 x 240 drawn on a 640 x 480 screen, the best detail but debris, 55,000 cycles), each recording every
# picture by emulated time (WCLAB=<dir>: rec.bin, src/cpu/wcnet_lab.h), so the clips drop nothing however busy the
# machine is.  Needs a native build with !tvspanmap and WCNET_TV_OWNLOG, and the shareware unpacked and set up in TVDIR
# (default ~/dev/tv/tvgame).  Several GB a run (each new picture is kept whole).
#
#   tools/capture.sh OUT [duo|tunnel|boss|shadows|wait|spans|all]
#
#   duo      two pilots: a bunker, the wingman's afterburner, a dogfight, apart (the owners), together again
#   tunnel   the guest held for the host's launch (its screen), then both into the tunnel, one behind the other
#   boss     both on artic6.lvl at its boss, its hit zones gone in the guest's game only, the guest firing: one boss bar
#   spans    one pilot at the bunker from the cockpit: frames by the routine that drew each pixel (!tvspanmap)
#   wait     the host launches 30 s late: the guest's screen while it is held (no recording); then its span map
#   shadows  one pilot, the chase camera, low over the ground: Shadows Pentium (the page's) and Shadows 486
#
# The route (scripts/tvrun.sh): in flight at ~62 s of each machine's own clock (the key scripts' seconds are since
# its boot); the guest boots GUEST_LATE (1 s) after the host.
set -e
OUT=$(realpath -m "${1:?usage: capture.sh OUT [duo|tunnel|boss|shadows|wait|spans|all]}"); WHAT=${2:-all}
ROOT=$(cd "$(dirname "$0")" && git rev-parse --show-toplevel)
export DOSBOX=${DOSBOX:-$ROOT/build-native/src/dosbox} TVDIR=${TVDIR:-$HOME/dev/tv/tvgame}
export SVGA=1 CYCLES=${CYCLES:-55000}
frames() { local out=""; for t in $(seq $2 $4 $3); do out="$out,$t:!frame=$1$(printf %03d $t)"; done; echo "${out#,}"; }
want() { [ "$WHAT" = all ] || [ "$WHAT" = "$1" ]; }

if want duo; then
  # the host: the bunker (408), on to object 5 with a burn, the SnowScouts, then away to the fighters' field (132)
  # while the guest turns back (the owners split), then the guest on its wing again
  HX="62.5:!tvgod=1,62.6:!tvfuel=120,63:!tvfly=obj:408,63.5:!tvfire=1,80:!tvfire=0,80.2:!tvfly=obj:5,84:!tvburn=3"
  HX="$HX,100:!tvfly=near:7,100.2:!tvfire=1,121:!tvspanmap=fight,140:!tvfire=0,140.2:!tvfly=obj:132,160:!tvspanmap=far"
  HX="$HX,185:!tvfly=near:7,185.2:!tvfire=1,$(frames h 64 214 2)"
  GX="62.5:!tvgod=1,62.6:!tvfuel=120,63:!tvfly=partner:3:1:8,70:!tvfly=obj:408,70.5:!tvfire=1,80:!tvfire=0"
  GX="$GX,80.2:!tvfly=partner:2:0.5:7,92:!tvburn=4,100:!tvfly=near:7,100.2:!tvfire=1,140:!tvfire=0,140.2:!tvfly=head:180:0"
  GX="$GX,165:!tvfly=partner:3:1:9,185:!tvfly=near:7,185.2:!tvfire=1,$(frames g 64 214 2)"
  R=$OUT/duo; mkdir -p "$R/hlab" "$R/glab"
  # (each assignment before a command sees the ones before it: R is set first)
  OUT=$R PORT=${PORT:-7481} GUEST_LATE=1 HOSTENV="WCLAB=$R/hlab WCNET_TV_OWNLOG=1 WCNET_TV_SMOOTHLOG=1" \
    GUESTENV="WCLAB=$R/glab WCNET_TV_OWNLOG=1 WCNET_TV_SMOOTHLOG=1" "$ROOT/scripts/tvnet-duo.sh" 220 "$HX" "$GX"
fi

if want tunnel; then
  # the host launches 10 s late: the guest waits at its level call ("Waiting for HOST..."), then both dive into
  # tunnel 0, the guest some 1.5 s behind; out by its far end
  HX="72.5:!tvgod=1,73:!tvfly=tun:0,$(frames h 74 170 2),150:!tvtunnelend"
  GX="62:!frame=wait1,66:!frame=wait2,70:!frame=wait3,74:!tvgod=1,74.2:!tvfly=tun:0,$(frames g 74 170 2),152:!tvtunnelend"
  R=$OUT/tunnel; mkdir -p "$R/hlab" "$R/glab"
  OUT=$R PORT=${PORT2:-7482} GUEST_LATE=1 HOST_ROUTE_DELAY=10 HOSTENV="WCLAB=$R/hlab" GUESTENV="WCLAB=$R/glab" \
    "$ROOT/scripts/tvnet-duo.sh" 180 "$HX" "$GX"
fi

if want boss; then
  # the host's level done twice (artic.lvl, artic3.lvl: everybody's), Space through the statistics; on artic6.lvl
  # both put by its boss (object 0); the guest's game alone loses the four hit zones (1-4); the guest fires
  sp() { local out=""; for t in $(seq $1 $2); do out="$out,$t:space"; done; echo "${out#,}"; }
  nav() { local out=""; for t in $(seq $1 $2); do out="$out,$t.5:!tvnav"; done; echo "${out#,}"; }
  HX="62.5:!tvgod=1,64:!tvdone,80:!tvdone,$(sp 66 100),104:!tvnav=4,105:!tvwarp=obj:0:70:24,106:!tvfly=obj:0,$(nav 104 150)"
  HX="$HX,$(frames h 106 150 2)"
  GX="62.5:!tvgod=1,$(sp 66 100),104:!tvnav=4,105:!tvwarp=obj:0:90:30,106:!tvhp=1:0,106.1:!tvhp=2:0,106.2:!tvhp=3:0"
  GX="$GX,106.3:!tvhp=4:0,107:!tvfly=obj:0,107.5:!tvfire=hold,$(nav 104 150),$(frames g 106 150 2)"
  R=$OUT/boss; mkdir -p "$R"
  OUT=$R PORT=${PORT3:-7483} GUEST_LATE=1 "$ROOT/scripts/tvnet-duo.sh" 160 "$HX" "$GX"
fi

if want shadows; then
  # one pilot, the chase camera (B), at the bunker from above: the same flight with each shadow setting
  X="62.5:!tvgod=1,63:!tvfly=obj:408,64:b,$(frames s 66 90 1),70:!tvspanmap=chase,76:!tvspanmap=chase2"
  for d in pentium 486; do
    R=$OUT/shadows/$d; mkdir -p "$R/lab"
    OUT=$R COPY=1 DETAIL=$([ $d = 486 ] && echo shadow486 || echo debrisnormal) ENV="WCLAB=$R/lab" \
      "$ROOT/scripts/tvrun.sh" 95 "$X" &
  done
  wait
fi
if want wait; then
  R=$OUT/wait; mkdir -p "$R"
  # (and a frame of the guest's in flight by the routine that drew each pixel, the cockpit's view: !tvspanmap)
  GX="$(frames w 62 104 2),101:!tvspanmap=cockpit,103:!tvspanmap=cockpit2"
  OUT=$R PORT=${PORT4:-7484} GUEST_LATE=1 HOST_ROUTE_DELAY=30 "$ROOT/scripts/tvnet-duo.sh" 108 "" "$GX"
fi
if want spans; then
  R=$OUT/spans; mkdir -p "$R"
  X="62.5:!tvgod=1,63:!tvfly=obj:408,63.5:!tvfire=1,70:!tvspanmap=s70,72:!tvspanmap=s72,74:!tvspanmap=s74,76:!tvspanmap=s76"
  OUT=$R COPY=1 "$ROOT/scripts/tvrun.sh" 80 "$X"
fi
echo "captures in $OUT"
