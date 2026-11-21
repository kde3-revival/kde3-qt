// Qt3 on Wayland prototype: a small program with the usual widgets.
// It prints what happens on stdout (for the harness), e.g.
//   TEXT: <line edit text>   MENU: <item>   RESIZE: wxh   CLICK: <button>
#include <qapplication.h>
#include <qmainwindow.h>
#include <qmenubar.h>
#include <qpopupmenu.h>
#include <qstatusbar.h>
#include <qvbox.h>
#include <qhbox.h>
#include <qlabel.h>
#include <qpushbutton.h>
#include <qlineedit.h>
#include <qlistbox.h>
#include <qcombobox.h>
#include <qcheckbox.h>
#include <qslider.h>
#include <qmessagebox.h>
#include <qtimer.h>
#include <qscrollbar.h>
#include <qclipboard.h>
#include <qtooltip.h>
#include <stdio.h>
#include <stdlib.h>
#include "wltest.h"

static void say( const QString &s )
{
    printf( "%s\n", s.utf8().data() );
    fflush( stdout );
}

Window::Window() : QMainWindow( 0, "wltest" )
{
    setCaption( QString::fromUtf8( "Qt 3 pe Wayland — ăâîșț" ) );

    QPopupMenu *file = new QPopupMenu( this );
    file->insertItem( "&Open...", this, SLOT(open()) );
    file->insertItem( "&About", this, SLOT(about()) );
    file->insertSeparator();
    file->insertItem( "&Quit", qApp, SLOT(quit()), CTRL+Key_Q );
    QPopupMenu *more = new QPopupMenu( this );
    more->insertItem( "Alpha" );
    more->insertItem( "Beta" );
    more->insertItem( QString::fromUtf8( "Gamă și țintă" ) );
    QPopupMenu *edit = new QPopupMenu( this );
    edit->insertItem( "Clear list", this, SLOT(clearList()) );
    edit->insertItem( "More", more );
    connect( file, SIGNAL(activated(int)), this, SLOT(menuItem(int)) );
    connect( edit, SIGNAL(activated(int)), this, SLOT(menuItem(int)) );
    connect( more, SIGNAL(activated(int)), this, SLOT(menuItem(int)) );
    menuBar()->insertItem( "&File", file );
    menuBar()->insertItem( "&Edit", edit );

    QVBox *box = new QVBox( this );
    box->setMargin( 8 );
    box->setSpacing( 6 );
    new QLabel( QString::fromUtf8( "<b>Qt 3.3.8</b> nativ pe Wayland (platformă derivată din QWS) — "
				   "fără X11" ), box );
    QHBox *buttons = new QHBox( box );
    buttons->setSpacing( 6 );
    QPushButton *add = new QPushButton( "&Add", buttons, "add" );
    QPushButton *clear = new QPushButton( "C&lear", buttons, "clear" );
    popupButton = new QPushButton( "&Popup", buttons, "popup" );
    connect( add, SIGNAL(clicked()), this, SLOT(addItem()) );
    add->installEventFilter( this );
    QToolTip::add( add, QString::fromUtf8( "Adaugă textul în listă" ) );
    connect( QApplication::clipboard(), SIGNAL(dataChanged()), this, SLOT(clipboardChanged()) );
    connect( clear, SIGNAL(clicked()), this, SLOT(clearList()) );
    connect( popupButton, SIGNAL(clicked()), this, SLOT(showPopup()) );
    edit_ = new QLineEdit( box, "edit" );
    connect( edit_, SIGNAL(textChanged(const QString&)), this, SLOT(textChanged(const QString&)) );
    connect( edit_, SIGNAL(returnPressed()), this, SLOT(addItem()) );
    list = new QListBox( box, "list" );
    const char *items[] = { "Mercur", "Venus", "Pământ", "Marte", "Jupiter", "Saturn",
			    "Uranus", "Neptun", 0 };
    for ( int i = 0; items[i]; i++ )
	list->insertItem( QString::fromUtf8( items[i] ) );
    // enough to scroll both ways
    for ( int i = 1; i <= 40; i++ )
	list->insertItem( QString( "Satelit %1" ).arg( i ) );
    list->insertItem( QString::fromUtf8( "Planeta pitică Pluto, dincolo de Neptun, în centura Kuiper — "
					 "un rând destul de lung ca să derulăm și pe orizontală" ) );
    connect( list->verticalScrollBar(), SIGNAL(valueChanged(int)), this, SLOT(listScrolledV(int)) );
    connect( list->horizontalScrollBar(), SIGNAL(valueChanged(int)), this, SLOT(listScrolledH(int)) );
    connect( list, SIGNAL(selected(const QString&)), this, SLOT(listSelected(const QString&)) );
    connect( list, SIGNAL(contextMenuRequested(QListBoxItem*,const QPoint&)),
	     this, SLOT(contextMenu(QListBoxItem*,const QPoint&)) );
    QHBox *row = new QHBox( box );
    row->setSpacing( 6 );
    QComboBox *combo = new QComboBox( row, "combo" );
    combo->insertItem( "Windows" );
    combo->insertItem( "Platinum" );
    combo->insertItem( QString::fromUtf8( "Ștampilă" ) );
    connect( combo, SIGNAL(activated(const QString&)), this, SLOT(comboActivated(const QString&)) );
    new QCheckBox( "Check me", row, "check" );
    QSlider *slider = new QSlider( 0, 100, 10, 30, Qt::Horizontal, row, "slider" );
    connect( slider, SIGNAL(valueChanged(int)), this, SLOT(sliderMoved(int)) );
    setCentralWidget( box );
    statusBar()->message( "Ready" );
    edit_->setFocus();
}

void Window::addItem()
{
    if ( !edit_->text().isEmpty() )
	list->insertItem( edit_->text() );
    say( "CLICK: add " + edit_->text() );
    edit_->clear();
}

void Window::clearList() { list->clear(); say( "CLICK: clear" ); }

void Window::showPopup()
{
    QPopupMenu m( this );
    m.insertItem( "First" );
    m.insertItem( "Second" );
    m.insertItem( QString::fromUtf8( "Al treilea — ăîș" ) );
    int id = m.exec( popupButton->mapToGlobal( QPoint( 0, popupButton->height() ) ) );
    say( "POPUP: " + ( id == -1 ? QString( "(none)" ) : m.text( id ) ) );
}

void Window::contextMenu( QListBoxItem *item, const QPoint &pos )
{
    QPopupMenu m( this );
    m.insertItem( "Remove" );
    m.insertItem( "Rename" );
    int id = m.exec( pos );
    say( "CONTEXT: " + ( item ? item->text() : QString( "-" ) ) + " -> " +
	 ( id == -1 ? QString( "(none)" ) : m.text( id ) ) );
}

void Window::menuItem( int id )
{
    QPopupMenu *m = (QPopupMenu*)sender();
    say( "MENU: " + m->text( id ) );
    statusBar()->message( "Menu: " + m->text( id ) );
}

void Window::textChanged( const QString &t )
{
    say( "TEXT: " + t );
    statusBar()->message( "Text: " + t );
}

void Window::listSelected( const QString &t ) { say( "LIST: " + t ); }
void Window::comboActivated( const QString &t ) { say( "COMBO: " + t ); }
void Window::sliderMoved( int v )
{
    statusBar()->message( QString( "Slider %1" ).arg( v ) );
    say( QString( "SLIDER: %1" ).arg( v ) );
}

void Window::listScrolledV( int v ) { say( QString( "SCROLL: v %1" ).arg( v ) ); }
void Window::listScrolledH( int v ) { say( QString( "SCROLL: h %1" ).arg( v ) ); }

void Window::clipboardChanged()
{
    say( "CLIPBOARD: " + QApplication::clipboard()->text() );
}

// Where the widgets are, for the test scripts: GEOM: name x y w h, in the
// coordinates of the window's client area (frame: where it is in the surface)
void Window::printGeometry()
{
    QRect f = frameGeometry(), g = geometry();
    say( QString( "GEOM: frame %1 %2 %3 %4" ).arg( g.x() - f.x() ).arg( g.y() - f.y() )
	 .arg( f.width() ).arg( f.height() ) );
    const char *names[] = { "add", "clear", "popup", "edit", "list", "combo", "check", "slider", 0 };
    for ( int i = 0; names[i]; i++ ) {
	QWidget *w = (QWidget*)child( names[i], "QWidget" );
	if ( !w ) continue;
	QPoint p = w->mapTo( this, QPoint( 0, 0 ) );
	say( QString( "GEOM: %1 %2 %3 %4 %5" ).arg( names[i] ).arg( p.x() ).arg( p.y() )
	     .arg( w->width() ).arg( w->height() ) );
    }
    QPoint p = menuBar()->mapTo( this, QPoint( 0, 0 ) );
    say( QString( "GEOM: menubar %1 %2 %3 %4" ).arg( p.x() ).arg( p.y() )
	 .arg( menuBar()->width() ).arg( menuBar()->height() ) );
}

void Window::windowActivationChange( bool old )
{
    QMainWindow::windowActivationChange( old );
    say( QString( "ACTIVE: %1" ).arg( isActiveWindow() ? 1 : 0 ) );
}

bool Window::eventFilter( QObject *o, QEvent *e )
{
    if ( o->inherits( "QPushButton" ) && e->type() == QEvent::Enter )
	say( QString( "HOVER: %1 in" ).arg( o->name() ) );
    else if ( o->inherits( "QPushButton" ) && e->type() == QEvent::Leave )
	say( QString( "HOVER: %1 out" ).arg( o->name() ) );
    return QMainWindow::eventFilter( o, e );
}

void Window::open()
{
    QMessageBox::information( this, "Open", QString::fromUtf8( "Un dialog modal — închide-l." ) );
    say( "DIALOG: closed" );
}

void Window::about()
{
    QMessageBox::about( this, "About", "Qt 3.3.8b, QWS-derived Wayland platform (prototype)" );
}

void Window::resizeEvent( QResizeEvent *e )
{
    QMainWindow::resizeEvent( e );
    say( QString( "RESIZE: %1x%2" ).arg( width() ).arg( height() ) );
    QTimer::singleShot( 0, this, SLOT(printGeometry()) );
}

int main( int argc, char **argv )
{
    QApplication app( argc, argv );
    Window w;
    w.resize( 560, 420 );
    app.setMainWidget( &w );
    w.show();
    say( "STARTED" );
    if ( getenv( "WLTEST_QUIT_AFTER" ) )
	QTimer::singleShot( atoi( getenv( "WLTEST_QUIT_AFTER" ) ), &app, SLOT(quit()) );
    return app.exec();
}
