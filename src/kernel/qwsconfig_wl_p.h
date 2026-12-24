/* The QWS configuration of the Wayland back end in the runtime-platform library:
   the first header of the *_wl.cpp and QWS sources (wayland/sources-wl.txt),
   before any other: QT_WAYLAND and the QWS features are theirs only. */
#ifndef QWS_CONFIG_WL_H
#define QWS_CONFIG_WL_H
#define QT_WAYLAND
/* QWS features that make no sense on Wayland */
#define QT_NO_QWS_MULTIPROCESS
#define QT_NO_QWS_CURSOR
#define QT_NO_QWS_LINUXFB
#define QT_NO_QWS_VFB
#define QT_NO_QWS_VNC
#define QT_NO_QWS_TRANSFORMED
#define QT_NO_QWS_REPEATER
#define QT_NO_QWS_SHADOWFB
#define QT_NO_QWS_VGA16
#define QT_NO_QWS_SNAP
#define QT_NO_QWS_MACH64
#define QT_NO_QWS_VOODOO3
#define QT_NO_QWS_MATROX
#define QT_NO_QWS_KEYBOARD
#define QT_NO_QWS_MOUSE_AUTO
#define QT_NO_QWS_MOUSE_PC
#define QT_NO_QWS_KBD_SL5000
#define QT_NO_QWS_KBD_TTY
#define QT_NO_QWS_KBD_USB
#define QT_NO_QWS_KBD_YOPY
#define QT_NO_QWS_KBD_VR41
#define QT_NO_QWS_PROPERTIES_DISABLED
#define QT_NO_COP
#define QT_NO_SOUND
#define QT_NO_QWS_IM
#define QT_NO_DIRECTPAINTER
#define QT_NO_BDF
#define QT_NO_QWS_SAVEFONTS
#define QT_NO_QWS_DEPTH_4
#define QT_NO_QWS_DEPTH_8
#define QT_NO_QWS_DEPTH_8GRAYSCALE
#define QT_NO_QWS_DEPTH_15
#define QT_NO_QWS_DEPTH_16
#define QT_NO_QWS_DEPTH_24
#define QT_NO_QWS_BEOS_WM_STYLE
#define QT_NO_QWS_HYDRO_WM_STYLE
#define QT_NO_QWS_KDE_WM_STYLE
#define QT_NO_QWS_INTERLACE
/* only the Wayland decoration (qwsdecoration_wayland.cpp) */
#define QT_NO_QWS_WINDOWS_WM_STYLE
#define QT_NO_QWS_KDE2_WM_STYLE
#endif
