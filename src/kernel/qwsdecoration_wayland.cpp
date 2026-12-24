/****************************************************************************
**
** Qt3 on Wayland (prototype): the window frame drawn by the client.
**
** GNOME (mutter) has no server-side decorations, so every top-level is
** framed by QWSManager with this decoration: a title bar with the window
** icon (window menu), the caption and the minimize, maximize/restore and
** close buttons, and a thin border that takes the pointer for resizing
** (QWSManager hands the press to xdg_toplevel.resize).  Maximized, the
** border goes.  Everything is drawn with QPainter primitives in the
** colours of the application palette, so that it follows the Qt style.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qwsconfig_wl_p.h" // first: the QWS configuration of the Wayland back end
#include "qwsdefaultdecoration_qws.h"

#if defined(QT_WAYLAND) && !defined(QT_NO_QWS_MANAGER)

#include "qwindowsystem_wayland_p.h"
#include "qapplication.h"
#include "qwidget.h"
#include "qpainter.h"
#include "qpixmap.h"
#include "qfont.h"

static const int WlBorder = 4;          // resize band, left/right/bottom/top
static const int WlTitle = 24;          // title bar height
static const int WlButton = 18;         // button square
static const int WlCorner = 16;         // corner grab length

class QWSWaylandDecoration : public QWSDefaultDecoration
{
public:
    QRegion region( const QWidget *, const QRect &rect, Region );
    void paint( QPainter *, const QWidget * );
    void paintButton( QPainter *, const QWidget *, Region, int state );

private:
    static bool maximized( const QWidget *w )
	{ return w->isMaximized() || qt_wl_is_maximized( w ); }
    void fillTitle( QPainter *, const QWidget *, const QRect &outer, const QRect &part );
};

QWSDecoration *qt_wl_new_decoration()
{
    return new QWSWaylandDecoration;
}

QRegion QWSWaylandDecoration::region( const QWidget *w, const QRect &rect, Region type )
{
    int bw = maximized( w ) ? 0 : WlBorder;
    QRect outer( rect.left() - bw, rect.top() - WlTitle - bw,
		 rect.width() + 2*bw, rect.height() + WlTitle + 2*bw );
    QRect title( rect.left(), rect.top() - WlTitle, rect.width(), WlTitle );
    int by = title.top() + ( WlTitle - WlButton ) / 2;
    QRegion r;
    switch ( type ) {
    case All:
	r = QRegion( outer ) - QRegion( rect );
	break;
    case Title:
	r = QRect( outer.left(), outer.top(), outer.width(), WlTitle + bw );
	break;
    case Top:
	if ( bw )
	    r = QRect( outer.left() + WlCorner, outer.top(), outer.width() - 2*WlCorner, bw );
	break;
    case Bottom:
	if ( bw )
	    r = QRect( outer.left() + WlCorner, outer.bottom() - bw + 1,
		       outer.width() - 2*WlCorner, bw );
	break;
    case Left:
	if ( bw )
	    r = QRect( outer.left(), outer.top() + WlCorner, bw, outer.height() - 2*WlCorner );
	break;
    case Right:
	if ( bw )
	    r = QRect( outer.right() - bw + 1, outer.top() + WlCorner, bw,
		       outer.height() - 2*WlCorner );
	break;
    case TopLeft:
	if ( bw )
	    r = QRegion( outer.left(), outer.top(), WlCorner, bw ) +
		QRegion( outer.left(), outer.top(), bw, WlCorner );
	break;
    case TopRight:
	if ( bw )
	    r = QRegion( outer.right() - WlCorner + 1, outer.top(), WlCorner, bw ) +
		QRegion( outer.right() - bw + 1, outer.top(), bw, WlCorner );
	break;
    case BottomLeft:
	if ( bw )
	    r = QRegion( outer.left(), outer.bottom() - bw + 1, WlCorner, bw ) +
		QRegion( outer.left(), outer.bottom() - WlCorner + 1, bw, WlCorner );
	break;
    case BottomRight:
	if ( bw )
	    r = QRegion( outer.right() - WlCorner + 1, outer.bottom() - bw + 1, WlCorner, bw ) +
		QRegion( outer.right() - bw + 1, outer.bottom() - WlCorner + 1, bw, WlCorner );
	break;
    case Close:
    case Maximize:
    case Minimize: {
	int i = type == Close ? 1 : type == Maximize ? 2 : 3;
	QRect b( title.right() - 2 - i*( WlButton + 3 ) + 3, by, WlButton, WlButton );
	if ( b.left() > title.left() + WlTitle + 40 )
	    r = b;
	break;
    }
    case Menu:
	r = QRect( title.left() + 3, by, WlButton, WlButton );
	break;
    default:
	break;
    }
    return r;
}

// The title bar gradient, restricted to part
void QWSWaylandDecoration::fillTitle( QPainter *p, const QWidget *w, const QRect &outer,
				      const QRect &part )
{
    const QColorGroup cg = QApplication::palette().active();
    bool active = w == qApp->activeWindow();
    QColor base = active ? cg.highlight() : cg.background();
    QColor top = base.light( active ? 135 : 112 );
    int bw = maximized( w ) ? 0 : WlBorder;
    int y0 = outer.top(), h = WlTitle + bw;
    QRect pr = part & QRect( outer.left(), y0, outer.width(), h );
    for ( int y = pr.top(); y <= pr.bottom(); y++ ) {
	int k = ( y - y0 ) * 256 / h;
	QColor c( top.red() + ( base.red() - top.red() ) * k / 256,
		  top.green() + ( base.green() - top.green() ) * k / 256,
		  top.blue() + ( base.blue() - top.blue() ) * k / 256 );
	p->setPen( c );
	p->drawLine( pr.left(), y, pr.right(), y );
    }
}

void QWSWaylandDecoration::paint( QPainter *p, const QWidget *w )
{
    const QColorGroup cg = QApplication::palette().active();
    bool active = w == qApp->activeWindow();
    bool max = maximized( w );
    int bw = max ? 0 : WlBorder;
    QRect r = w->rect();
    QRect outer( r.left() - bw, r.top() - WlTitle - bw,
		 r.width() + 2*bw, r.height() + WlTitle + 2*bw );

    // border (window background) and the title bar
    p->fillRect( outer, cg.background() );
    fillTitle( p, w, outer, QRect( outer.left(), outer.top(), outer.width(), WlTitle + bw ) );
    if ( bw ) {
	p->setPen( active ? cg.highlight().dark( 160 ) : cg.mid() );
	p->setBrush( Qt::NoBrush );
	p->drawRect( outer );
    }

    // window icon
    int xoff = 0, yoff = 0;
    const QPixmap *pm = pixmapFor( w, Menu, FALSE, xoff, yoff );
    QRect mb = region( w, r, Menu ).boundingRect();
    if ( pm && !pm->isNull() )
	p->drawPixmap( mb.x() + ( mb.width() - pm->width() ) / 2,
		       mb.y() + ( mb.height() - pm->height() ) / 2, *pm );

    // caption, up to the first button
    int right = r.right() - 4;
    QRegion bt = region( w, r, Minimize ) + region( w, r, Maximize ) + region( w, r, Close );
    if ( !bt.isEmpty() )
	right = bt.boundingRect().left() - 6;
    QRect tr( mb.right() + 6, r.top() - WlTitle, right - mb.right() - 6, WlTitle );
    QFont f = w->font();
    f.setBold( TRUE );
    p->setFont( f );
    p->setPen( active ? cg.highlightedText() : cg.text() );
    if ( tr.width() > 0 )
	p->drawText( tr, Qt::AlignVCenter | Qt::AlignLeft | Qt::SingleLine, w->caption() );
}

void QWSWaylandDecoration::paintButton( QPainter *p, const QWidget *w, Region type, int state )
{
    if ( type == Menu )
	return;                 // the icon is painted with the frame
    QRect b = region( w, w->rect(), type ).boundingRect();
    if ( b.isEmpty() )
	return;
    const QColorGroup cg = QApplication::palette().active();
    bool active = w == qApp->activeWindow();
    bool max = maximized( w );
    int bw = max ? 0 : WlBorder;
    QRect r = w->rect();
    QRect outer( r.left() - bw, r.top() - WlTitle - bw,
		 r.width() + 2*bw, r.height() + WlTitle + 2*bw );
    fillTitle( p, w, outer, b );

    bool over = state & QWSButton::MouseOver;
    bool down = over && ( state & QWSButton::Clicked );
    QColor fg = active ? cg.highlightedText() : cg.text();
    if ( over ) {
	QColor bg = type == Close ? QColor( 200, 40, 40 )
			          : ( active ? cg.highlight().light( 150 ) : cg.midlight() );
	if ( down )
	    bg = bg.dark( 130 );
	p->setPen( bg.dark( 140 ) );
	p->setBrush( bg );
	p->drawRect( b );
	if ( type == Close )
	    fg = Qt::white;
    }
    p->setPen( fg );
    p->setBrush( Qt::NoBrush );
    int o = down ? 1 : 0;
    int l = b.left() + 5 + o, t = b.top() + 5 + o, rr = b.right() - 5 + o, bb = b.bottom() - 5 + o;
    switch ( type ) {
    case Close:
	// an X, two pixels wide
	p->drawLine( l, t, rr, bb );
	p->drawLine( l + 1, t, rr, bb - 1 );
	p->drawLine( l, t + 1, rr - 1, bb );
	p->drawLine( l, bb, rr, t );
	p->drawLine( l, bb - 1, rr - 1, t );
	p->drawLine( l + 1, bb, rr, t + 1 );
	break;
    case Maximize:
	if ( max ) {
	    // restore: a window in front of another
	    p->drawRect( l, t + 3, rr - l - 2, bb - t - 2 );
	    p->drawLine( l, t + 4, rr - 3, t + 4 );
	    p->drawLine( l + 3, t, rr, t );
	    p->drawLine( rr, t, rr, bb - 3 );
	    p->drawLine( l + 3, t, l + 3, t + 2 );
	    p->drawLine( rr - 2, bb - 3, rr, bb - 3 );
	} else {
	    p->drawRect( l, t, rr - l + 1, bb - t + 1 );
	    p->drawLine( l, t + 1, rr, t + 1 );
	}
	break;
    case Minimize:
	p->drawLine( l, bb, rr, bb );
	p->drawLine( l, bb - 1, rr, bb - 1 );
	break;
    default:
	break;
    }
}

#endif
