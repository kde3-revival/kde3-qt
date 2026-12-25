# The Wayland back end of the X11 library: one libkde3-qt, each process
# chooses X11 or Wayland at run time (kernel/qplatform.cpp: $QT3_PLATFORM,
# else X11 when $DISPLAY is set, else Wayland when $WAYLAND_DISPLAY is).
# wayland/Makefile.rt builds the same library outside configure.
#
# Needs wayland-client, wayland-cursor, xkbcommon (pkg-config) and
# wayland-scanner (qmake's WAYLANDCLIENTSOURCES).  The *_wl.cpp and QWS
# sources (wayland/sources-wl.txt) include their QWS configuration first
# (kernel/qwsconfig_wl_p.h).

WL_PKGS = wayland-client wayland-cursor xkbcommon
WL_CFLAGS = $$system(pkg-config --cflags $$WL_PKGS 2>/dev/null)
WL_LIBS = $$system(pkg-config --libs $$WL_PKGS 2>/dev/null)
isEmpty(WL_LIBS):error("Qt's Wayland back end needs pkg-config and the development files of $$WL_PKGS")
isEmpty(QMAKE_WAYLAND_SCANNER):QMAKE_WAYLAND_SCANNER = wayland-scanner
WL_SCANNER_PATH = $$system(command -v $$QMAKE_WAYLAND_SCANNER)
isEmpty(WL_SCANNER_PATH):error("Qt's Wayland back end needs $$QMAKE_WAYLAND_SCANNER")

DEFINES += QT_WL_BACKEND
# the public headers include the private *_wl_decl.h of the library's build
INCLUDEPATH += $$KERNEL_CPP
QMAKE_CXXFLAGS += $$WL_CFLAGS
QMAKE_CFLAGS += $$WL_CFLAGS
LIBS += $$WL_LIBS

SOURCES += $$KERNEL_CPP/qplatform.cpp $$system(cat $$QT_SOURCE_TREE/wayland/sources-wl.txt)
# (moc output included by qwsmanager_qws.cpp, with its QWS configuration)
HEADERS += $$KERNEL_CPP/qwsmanager_qws.h

WAYLAND_DIR = .wayland
WL_PROTOCOLS = $$QT_SOURCE_TREE/wayland/protocols
WAYLANDCLIENTSOURCES += $$WL_PROTOCOLS/xdg-shell.xml $$WL_PROTOCOLS/xdg-decoration-unstable-v1.xml \
			$$WL_PROTOCOLS/cursor-shape-v1.xml $$WL_PROTOCOLS/tablet-v2.xml \
			$$WL_PROTOCOLS/kde3-shell-v1.xml $$WL_PROTOCOLS/primary-selection-unstable-v1.xml \
			$$WL_PROTOCOLS/xdg-activation-v1.xml $$WL_PROTOCOLS/xdg-output-unstable-v1.xml \
			$$WL_PROTOCOLS/ext-image-capture-source-v1.xml $$WL_PROTOCOLS/ext-image-copy-capture-v1.xml \
			$$WL_PROTOCOLS/ext-foreign-toplevel-list-v1.xml
