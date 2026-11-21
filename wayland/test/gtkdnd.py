"""A GTK 4 client for the drag and drop tests (scenario.py): a drag source
(a URI list and text, like a file manager) and a drop target that prints
what it gets.  Prints, for the harness:
  GTK-ENTER x y        pointer entered the window at x,y (window coordinates)
  GTK-GEOM name x y w h
  GTK-DRAG: prepare | end delete=0|1
  GTK-DROP: <type> <value>"""
import sys
import gi
gi.require_version('Gtk', '4.0')
gi.require_version('Gdk', '4.0')
from gi.repository import Gtk, Gdk, GLib, GObject, Gio

def say(s):
    print(s, flush=True)

def on_activate(app):
    win = Gtk.ApplicationWindow(application=app, title='gtkdnd')
    win.set_default_size(420, 160)
    box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
    box.set_margin_top(12); box.set_margin_bottom(12)
    box.set_margin_start(12); box.set_margin_end(12)
    src = Gtk.Label(label='GTK source')
    src.set_size_request(190, 130)
    dst = Gtk.Label(label='GTK target')
    dst.set_size_request(190, 130)
    box.append(src); box.append(dst)
    win.set_child(box)

    motion = Gtk.EventControllerMotion()
    motion.connect('enter', lambda c, x, y: say('GTK-ENTER %d %d' % (x, y)))
    win.add_controller(motion)

    ds = Gtk.DragSource()
    ds.set_actions(Gdk.DragAction.COPY | Gdk.DragAction.MOVE)
    def prepare(source, x, y):
        say('GTK-DRAG: prepare')
        f = Gio.File.new_for_path('/tmp/gtk-dnd-file.txt')
        return Gdk.ContentProvider.new_union([
            Gdk.ContentProvider.new_for_value(Gdk.FileList.new_from_list([f])),
            Gdk.ContentProvider.new_for_value('din GTK ăâ')])
    ds.connect('prepare', prepare)
    ds.connect('drag-end', lambda s, d, delete: say('GTK-DRAG: end delete=%d' % delete))
    src.add_controller(ds)

    dt = Gtk.DropTarget.new(GObject.TYPE_NONE, Gdk.DragAction.COPY | Gdk.DragAction.MOVE)
    dt.set_gtypes([Gdk.FileList, GObject.TYPE_STRING])
    def drop(target, value, x, y):
        if isinstance(value, Gdk.FileList):
            say('GTK-DROP: files %s' % ' '.join(f.get_uri() for f in value.get_files()))
        else:
            say('GTK-DROP: string %s' % value)
        return True
    dt.connect('drop', drop)
    dt.connect('enter', lambda t, x, y: (say('GTK-DROP-ENTER'), Gdk.DragAction.COPY)[1])
    dst.add_controller(dt)

    def geom():
        for name, w in (('src', src), ('dst', dst)):
            ok, r = w.compute_bounds(win)
            say('GTK-GEOM %s %d %d %d %d' % (name, r.get_x(), r.get_y(), r.get_width(),
                                            r.get_height()))
        return False
    win.connect('map', lambda w: GLib.timeout_add(300, geom))
    win.present()

app = Gtk.Application(application_id='org.kde3.gtkdnd')
app.connect('activate', on_activate)
app.run([])
