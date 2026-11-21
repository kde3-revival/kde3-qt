/****************************************************************************
**
** Qt3 with the platform chosen at run time: the Wayland state of a
** QWidget (the QWS members of QWidget, QWExtra and QTLWExtra of the
** prototype), hung from QWExtra so that the X11 layout of the public
** classes stays as it is.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#ifndef QWIDGET_WL_P_H
#define QWIDGET_WL_P_H

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API.  It exists for the convenience
// of Qt's own implementation.  This header file may change from version
// to version without notice, or even be removed.
//

#ifndef QT_H
#include "qregion.h"
#endif

class QWSManager;

struct QWidgetWlData
{
    QWidgetWlData()
	: paintable_region_dirty( FALSE ), alloc_region_dirty( FALSE ),
	  overlapping_children( -1 ), alloc_region_index( -1 ),
	  alloc_region_revision( -1 ), isSettingGeometry( FALSE ), qwsManager( 0 ) {}

    QRegion req_region;				// requested region
    QRegion paintable_region;			// paintable region
    bool paintable_region_dirty;		// needs to be recalculated
    QRegion alloc_region;			// allocated region
    bool alloc_region_dirty;			// needs to be recalculated
    int overlapping_children;			// handle overlapping children
    int alloc_region_index;
    int alloc_region_revision;
    QRegion dirtyChildren;			// accumulated when children move
    bool isSettingGeometry;
    QRegion mask;				// widget mask
    // top-levels: the frame
    QRegion decor_allocated_region;		// decoration allocated region
    QWSManager *qwsManager;
};

#endif
