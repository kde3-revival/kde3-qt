#!/bin/bash
# Global symbols defined both by the Wayland back end objects (sources-wl.txt)
# and by the X11 objects: strong ones break the link, weak ones (inline
# functions, template instances) are merged silently -- the dangerous ODR
# case unless the definitions are the same (shared Qt inline code).
#   wayland/symclash.sh BUILD
B=${1:?build dir}; S=$(dirname "$(readlink -f "$0")")
WL=$(sed "s|^\(.*\)\.cpp$|$B/obj/\1.o|" $S/sources-wl.txt)
X11=$(sed -n "s|^\(.*\)\.cpp$|$B/obj/\1.o|p" $S/sources-x11.txt; ls $B/obj/moc/*.o)
nm -g --defined-only $WL 2>/dev/null | awk 'NF==3{print $2, $3}' | sort -u -k2 > /tmp/claude-1000/wl.sym
nm -g --defined-only $X11 2>/dev/null | awk 'NF==3{print $2, $3}' | sort -u -k2 > /tmp/claude-1000/x11.sym
join -1 2 -2 2 /tmp/claude-1000/wl.sym /tmp/claude-1000/x11.sym | while read sym a b; do
  echo "$a$b $(echo $sym | c++filt)"
done
