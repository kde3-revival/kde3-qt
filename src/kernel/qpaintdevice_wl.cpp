/****************************************************************************
**
** Qt3 with the platform chosen at run time: the memory of the paint
** devices of the Wayland back end.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qpaintdevice.h"
#include "qpaintdevice_wl_p.h"

// TODO (runtime-platform step 4: QPixmap in memory, step 6: backing
// stores): the memory of pixmaps and widgets
uchar *qt_wl_scanline( const QPaintDevice *pd, int y )
{
    Q_UNUSED( pd );
    Q_UNUSED( y );
    return 0;
}

int qt_wl_bytes_per_line( const QPaintDevice *pd )
{
    Q_UNUSED( pd );
    return 0;
}

// The painters on widgets get a new QGfx when the regions change.
// TODO (runtime-platform step 4: QPainter through WlDev)
void qwsUpdateActivePainters()
{
}
