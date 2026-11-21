// Runtime platform, step 4b/6: a top-level widget without text (fonts are
// step 5) on X11 and on Wayland: painting with QPainter in paintEvent,
// child widgets with their own backgrounds and cursors, mouse and key
// events, the override cursor.  Driven by rt-widget.py; prints:
//   STARTED at x y          first paint done (the global position)
//   PAINT name x y w h      a paint event (the region's bounding rect)
//   MOVE x y                pointer motion over the top-level (local coordinates)
//   PRESS name x y button   a button press (local coordinates)
//   RELEASE name x y button
//   DBLCLICK name x y button
//   ENTER name / LEAVE name
//   KEY code text           a key press; 'w' sets the wait override cursor,
//                           'r' restores, 'q' quits
#include <qapplication.h>
#include <qwidget.h>
#include <qpainter.h>
#include <qpixmap.h>
#include <qbitmap.h>
#include <qcursor.h>
#include <qpointarray.h>
#include <qvaluelist.h>
#include <stdio.h>

class Child : public QWidget
{
public:
    Child( QWidget *parent, const char *name, const QColor &c )
	: QWidget( parent, name ), color( c ), pressed( FALSE )
    {
	setBackgroundColor( c );
    }
protected:
    void paintEvent( QPaintEvent *e )
    {
	QRect r = e->rect();
	printf( "PAINT %s %d %d %d %d\n", name(), r.x(), r.y(), r.width(), r.height() );
	QPainter p( this );
	p.setPen( Qt::black );
	p.drawRect( rect() );
	if ( pressed ) {
	    p.setPen( QPen( Qt::white, 3 ) );
	    p.drawLine( 4, 4, width() - 5, height() - 5 );
	    p.drawLine( 4, height() - 5, width() - 5, 4 );
	}
	fflush( stdout );
    }
    void mousePressEvent( QMouseEvent *e )
    {
	printf( "PRESS %s %d %d %d\n", name(), e->x(), e->y(), e->button() );
	fflush( stdout );
	pressed = !pressed;
	update();
    }
    void mouseReleaseEvent( QMouseEvent *e )
    {
	printf( "RELEASE %s %d %d %d\n", name(), e->x(), e->y(), e->button() );
	fflush( stdout );
    }
    void enterEvent( QEvent * ) { printf( "ENTER %s\n", name() ); fflush( stdout ); }
    void leaveEvent( QEvent * ) { printf( "LEAVE %s\n", name() ); fflush( stdout ); }
private:
    QColor color;
    bool pressed;
};

class Top : public QWidget
{
public:
    Top() : QWidget( 0, "top" ), started( FALSE )
    {
	setBackgroundColor( QColor( 230, 230, 220 ) );
	setMouseTracking( TRUE );
	setFocusPolicy( StrongFocus );
	Child *a = new Child( this, "red", QColor( 200, 40, 40 ) );
	a->setGeometry( 20, 150, 80, 60 );
	a->setCursor( Qt::pointingHandCursor );
	Child *b = new Child( this, "green", QColor( 40, 160, 60 ) );
	b->setGeometry( 120, 150, 80, 60 );
	b->setCursor( Qt::ibeamCursor );
	Child *c = new Child( this, "blue", QColor( 40, 60, 200 ) );
	c->setGeometry( 220, 150, 80, 60 );
	// a bitmap cursor: a hollow square with a dot in the middle
	QBitmap bm( 16, 16, TRUE ), mask( 16, 16, TRUE );
	QPainter pb( &bm );
	pb.setPen( Qt::color1 );
	pb.drawRect( 0, 0, 16, 16 );
	pb.fillRect( 6, 6, 4, 4, Qt::color1 );
	pb.end();
	QPainter pm( &mask );
	pm.setPen( Qt::color1 );
	pm.drawRect( 0, 0, 16, 16 );
	pm.drawRect( 1, 1, 14, 14 );
	pm.fillRect( 5, 5, 6, 6, Qt::color1 );
	pm.end();
	c->setCursor( QCursor( bm, mask, 8, 8 ) );
	resize( 320, 230 );
    }
protected:
    void paintEvent( QPaintEvent *e )
    {
	QRect r = e->rect();
	printf( "PAINT %s %d %d %d %d\n", name(), r.x(), r.y(), r.width(), r.height() );
	QPainter p( this );
	// a frame and a few shapes
	p.setPen( QPen( Qt::darkGray, 2 ) );
	p.drawRect( 1, 1, width() - 2, height() - 2 );
	p.setPen( Qt::black );
	p.setBrush( QColor( 250, 210, 80 ) );
	p.drawEllipse( 20, 20, 90, 60 );
	p.setBrush( QBrush( QColor( 60, 120, 200 ), Qt::DiagCrossPattern ) );
	p.drawRect( 130, 20, 80, 60 );
	p.setBrush( QColor( 120, 200, 120 ) );
	QPointArray tri( 3 );
	tri.setPoint( 0, 230, 80 );
	tri.setPoint( 1, 270, 20 );
	tri.setPoint( 2, 300, 80 );
	p.drawPolygon( tri );
	for ( int i = 0; i < 16; i++ ) {
	    p.setPen( QColor( i * 16, 0, 255 - i * 16 ) );
	    p.drawLine( 20 + i * 18, 100, 30 + i * 18, 130 );
	}
	// the clicks so far
	p.setPen( Qt::NoPen );
	p.setBrush( Qt::red );
	for ( QValueList<QPoint>::Iterator it = clicks.begin(); it != clicks.end(); ++it )
	    p.drawEllipse( (*it).x() - 4, (*it).y() - 4, 9, 9 );
	p.end();
	if ( !started ) {
	    started = TRUE;
	    QPoint g = mapToGlobal( QPoint( 0, 0 ) );
	    printf( "STARTED at %d %d\n", g.x(), g.y() );
	}
	fflush( stdout );
    }
    void mouseMoveEvent( QMouseEvent *e )
    {
	printf( "MOVE %d %d\n", e->x(), e->y() );
	fflush( stdout );
    }
    void mousePressEvent( QMouseEvent *e )
    {
	printf( "PRESS %s %d %d %d\n", name(), e->x(), e->y(), e->button() );
	fflush( stdout );
	clicks.append( e->pos() );
	update( e->x() - 5, e->y() - 5, 11, 11 );
    }
    void mouseReleaseEvent( QMouseEvent *e )
    {
	printf( "RELEASE %s %d %d %d\n", name(), e->x(), e->y(), e->button() );
	fflush( stdout );
    }
    void mouseDoubleClickEvent( QMouseEvent *e )
    {
	printf( "DBLCLICK %s %d %d %d\n", name(), e->x(), e->y(), e->button() );
	fflush( stdout );
    }
    void keyPressEvent( QKeyEvent *e )
    {
	printf( "KEY %d %s\n", e->key(), e->text().utf8().data() );
	fflush( stdout );
	if ( e->text() == "w" )
	    QApplication::setOverrideCursor( Qt::waitCursor );
	else if ( e->text() == "r" )
	    QApplication::restoreOverrideCursor();
	else if ( e->text() == "q" )
	    qApp->quit();
    }
    void enterEvent( QEvent * ) { printf( "ENTER %s\n", name() ); fflush( stdout ); }
    void leaveEvent( QEvent * ) { printf( "LEAVE %s\n", name() ); fflush( stdout ); }
private:
    bool started;
    QValueList<QPoint> clicks;
};

int main( int argc, char **argv )
{
    QApplication app( argc, argv );
    Top top;
    app.setMainWidget( &top );
    top.show();
    return app.exec();
}
