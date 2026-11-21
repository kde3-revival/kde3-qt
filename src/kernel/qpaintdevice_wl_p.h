/****************************************************************************
**
** Qt3 with the platform chosen at run time: the memory of the paint
** devices of the Wayland back end (widget backing stores, pixmaps).
**
** On QWS these were the virtuals QPaintDevice::scanLine() and
** bytesPerLine(); the X11 class layout has no such virtuals, so the
** back end asks these functions, which look at devType().
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#ifndef QPAINTDEVICE_WL_P_H
#define QPAINTDEVICE_WL_P_H

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API.  It exists for the convenience
// of Qt's own implementation.  This header file may change from version
// to version without notice, or even be removed.
//

#ifndef QT_H
#include "qglobal.h"
#endif

class QPaintDevice;

// the first byte of line y of the device's memory (0: none)
uchar *qt_wl_scanline( const QPaintDevice *pd, int y );
int qt_wl_bytes_per_line( const QPaintDevice *pd );
// a QGfx on the device's memory (0: none); the caller deletes it
class QGfx;
QGfx *qt_wl_graphics_context( const QPaintDevice *pd );

#endif
