#!/bin/bash
# Run a test scenario against a headless GNOME Shell (default) or mutter,
# in a private D-Bus session, with private XDG dirs (the user's settings,
# session and display are never touched; DISPLAY is unset, no Xwayland).
#   run-headless.sh [--mutter] [--size WxH] [--xwayland :N] scenario.py [args...]
# --xwayland :N also starts a rootful Xwayland on display :N (a window of the
# compositor, like Xephyr but without a host X server) and exports DISPLAY.
# The scenario (Python, see wldrive.py) drives the input through the
# compositor's RemoteDesktop D-Bus API and takes screenshots through
# org.gnome.Shell.Screenshot (GNOME Shell only).
COMP=gnome-shell; SIZE=1280x800; XWL=
while [ $# -gt 0 ]; do
    case $1 in
    --mutter) COMP=mutter; shift ;;
    --size) SIZE=$2; shift 2 ;;
    --xwayland) XWL=$2; shift 2 ;;
    *) break ;;
    esac
done
TOP=$(mktemp -d "${TMPDIR:-/tmp}/qt3wl.XXXXXX")
echo "logs: $TOP"
mkdir -p $TOP/run $TOP/config $TOP/data $TOP/cache $TOP/state
chmod 700 $TOP/run
unset DISPLAY WAYLAND_DISPLAY
export XDG_RUNTIME_DIR=$TOP/run XDG_CONFIG_HOME=$TOP/config XDG_DATA_HOME=$TOP/data \
       XDG_CACHE_HOME=$TOP/cache XDG_STATE_HOME=$TOP/state
export WLTOP=$TOP WLCOMP=$COMP WLXWL=$XWL
export PYTHONDONTWRITEBYTECODE=1
export PYTHONPATH=$(dirname "$(readlink -f "$0")")${PYTHONPATH:+:$PYTHONPATH}
exec dbus-run-session -- bash -c '
  if [ "$WLCOMP" = mutter ]; then
    mutter --headless --wayland --no-x11 --virtual-monitor '"$SIZE"' --wayland-display wl-qt3 > $WLTOP/compositor.log 2>&1 &
  else
    gnome-shell --headless --wayland --no-x11 --virtual-monitor '"$SIZE"' --wayland-display wl-qt3 > $WLTOP/compositor.log 2>&1 &
  fi
  CP=$!
  for i in $(seq 100); do [ -S $XDG_RUNTIME_DIR/wl-qt3 ] && break; sleep 0.1; done
  export WAYLAND_DISPLAY=wl-qt3
  if [ -n "$WLXWL" ]; then
    Xwayland $WLXWL -geometry 1024x700 -noreset > $WLTOP/xwayland.log 2>&1 &
    for i in $(seq 50); do [ -S /tmp/.X11-unix/X${WLXWL#:} ] && break; sleep 0.1; done
    export DISPLAY=$WLXWL
  fi
  python3 "$@"; RC=$?
  kill $CP; wait $CP 2>/dev/null
  echo "scenario exit $RC; logs in $WLTOP"
  exit $RC
' run-headless "$@"
