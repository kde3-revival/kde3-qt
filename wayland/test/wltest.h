#include <qmainwindow.h>

class QLineEdit;
class QListBox;
class QListBoxItem;
class QPushButton;

class Window : public QMainWindow
{
    Q_OBJECT
public:
    Window();
protected:
    void resizeEvent( QResizeEvent * );
    void moveEvent( QMoveEvent * );
    void windowActivationChange( bool );
    bool eventFilter( QObject *, QEvent * );
private slots:
    void addItem();
    void clearList();
    void showPopup();
    void contextMenu( QListBoxItem *, const QPoint & );
    void menuItem( int );
    void textChanged( const QString & );
    void listSelected( const QString & );
    void comboActivated( const QString & );
    void sliderMoved( int );
    void open();
    void listScrolledV( int );
    void listScrolledH( int );
    void clipboardChanged();
    void printGeometry();
    void about();
    void delayedMove();
    void orphanDialog();
private:
    QLineEdit *edit_;
    QListBox *list;
    QPushButton *popupButton;
};
