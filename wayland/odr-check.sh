#!/bin/bash
# ODR check (copy of build/qt3-runtime/lto.sh): the library built with -flto -Wodr (under /var/tmp, ~0.5 GB);
# prints the -Wodr / -Wlto-type-mismatch diagnostics
L=/var/tmp/qt3-runtime-lto
mkdir -p $L/gen && cp -u /home/serghei/Projects/kde3/build/qt3-runtime/gen/* $L/gen/
cd /home/serghei/Projects/kde3/kde3-qt-wayland || exit 1
make -f wayland/Makefile.rt BUILD=$L MOC=/home/serghei/Projects/kde3/build/kde3-qt-master/bin/moc \
  OPT="-O2 -flto=auto" LDFLAGS="-O2 -flto=auto -Wodr -Wlto-type-mismatch" -j12 all > $L/build.log 2>&1
echo "make rc=$?"
grep -E "violates|lto-type-mismatch|warning:|error:|note:" $L/build.log | grep -v "^g++" | sort | uniq | head -40
echo "diagnostics: $(grep -vE '^g\+\+ ' $L/build.log | grep -cE 'violates|lto-type-mismatch|warning:')"
