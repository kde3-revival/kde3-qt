/****************************************************************************
**
** The window system Qt runs on, chosen once at start-up (X11 or Wayland).
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qplatform_p.h"
#include <stdlib.h>
#include <string.h>

bool qt_wayland = FALSE;

static bool set( const char *s )
{
    return s && *s;
}

/*
  $QT3_PLATFORM = x11|wayland wins; otherwise X11 when $DISPLAY is set (also
  under a Wayland session, through Xwayland: KDE 3 is complete only on X11
  for now), else Wayland when $WAYLAND_DISPLAY is set, else X11 (which then
  reports the missing display as before).  No command line option: KDE's
  KCmdLineArgs refuses options it does not know.  qt_init() also falls back
  to Wayland when the X display cannot be opened and $WAYLAND_DISPLAY is set.
*/
const Qt3InternalPlatform *qt_wl_internal = 0;

int qt3_internal_platform( const Qt3InternalPlatform *platform )
{
    if ( !platform || platform->version < 1 )
	return FALSE;
    qt_wl_internal = platform;
    return TRUE;
}

void qt_choose_platform()
{
    if ( qt_wl_internal ) {
	qt_wayland = TRUE;	// the Wayland back end, without a connection
	return;
    }
    const char *choice = getenv( "QT3_PLATFORM" );
    if ( set( choice ) )
	qt_wayland = !strcmp( choice, "wayland" );
    else
	qt_wayland = !set( getenv( "DISPLAY" ) ) && set( getenv( "WAYLAND_DISPLAY" ) );
}
