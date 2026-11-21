"""Drive a Wayland client in a headless GNOME Shell / mutter (run-headless.sh).

Input goes through mutter's RemoteDesktop D-Bus API (virtual pointer and
keyboard: what the compositor delivers is real wl_pointer / wl_keyboard
input).  Without a ScreenCast stream there is no absolute motion, so the
pointer is first pushed into the top-left corner and then moved relatively
(virtual devices get no acceleration).  Screenshots come from
org.gnome.Shell.Screenshot, allowed for the owner of
org.gnome.SettingsDaemon.MediaKeys (a name nobody else owns on the private bus).
"""
import dbus, os, re, signal, subprocess, sys, time

RD = 'org.gnome.Mutter.RemoteDesktop'

import ctypes
_xkb = ctypes.CDLL('libxkbcommon.so.0')
_xkb.xkb_utf32_to_keysym.restype = ctypes.c_uint32
_xkb.xkb_utf32_to_keysym.argtypes = [ctypes.c_uint32]

def _keysym(c):
    return _xkb.xkb_utf32_to_keysym(ord(c))

class App:
    """A program under test; its stdout+stderr go to a log we can wait on."""
    def __init__(self, argv, env=None, log='app.log'):
        self.logname = os.path.join(os.environ.get('WLTOP', '.'), log)
        self.logf = open(self.logname, 'wb')
        e = dict(os.environ)
        e.update(env or {})
        self.p = subprocess.Popen(argv, stdout=self.logf, stderr=subprocess.STDOUT, env=e)
        self.pos = 0

    def text(self):
        with open(self.logname, 'rb') as f:
            return f.read().decode('utf-8', 'replace')

    def expect(self, pattern, timeout=5.0, since=None):
        """Wait for a line matching pattern after the last match; returns the match."""
        start = self.pos if since is None else since
        end = time.time() + timeout
        while True:
            t = self.text()
            m = re.compile(pattern, re.M).search(t, start)
            if m:
                self.pos = m.end()
                return m
            if time.time() > end or self.p.poll() is not None:
                raise AssertionError('no %r in the log (exit %s); tail:\n%s'
                                     % (pattern, self.p.poll(), t[start:][-1500:]))
            time.sleep(0.05)

    def mark(self):
        self.pos = len(self.text())
        return self.pos

    def dump(self):
        self.p.send_signal(signal.SIGUSR1)

    def close(self):
        if self.p.poll() is None:
            self.p.terminate()
            try:
                self.p.wait(3)
            except subprocess.TimeoutExpired:
                self.p.kill()
        self.logf.close()


class Driver:
    def __init__(self):
        self.bus = dbus.SessionBus()
        for i in range(100):
            if self.bus.name_has_owner(RD):
                break
            time.sleep(0.1)
        rd = self.bus.get_object(RD, '/org/gnome/Mutter/RemoteDesktop')
        path = rd.CreateSession(dbus_interface=RD)
        self.s = dbus.Interface(self.bus.get_object(RD, path), RD + '.Session')
        self.s.Start()
        self.x = self.y = None
        self.shell = self.bus.name_has_owner('org.gnome.Shell')
        if self.shell:
            self.bus.request_name('org.gnome.SettingsDaemon.MediaKeys')
        time.sleep(0.3)

    # pointer
    def home(self):
        self.s.NotifyPointerMotionRelative(-20000.0, -20000.0)
        self.x = self.y = 0

    def move(self, x, y, steps=1):
        if self.x is None:
            self.home()
        dx, dy = (x - self.x) / steps, (y - self.y) / steps
        for i in range(steps):
            self.s.NotifyPointerMotionRelative(float(dx), float(dy))
            if steps > 1:
                time.sleep(0.01)
        self.x, self.y = x, y
        time.sleep(0.05)

    def button(self, b, down):
        code = {1: 0x110, 2: 0x112, 3: 0x111}[b]   # BTN_LEFT, BTN_MIDDLE, BTN_RIGHT
        self.s.NotifyPointerButton(code, bool(down))

    def click(self, x=None, y=None, b=1, pause=0.15):
        if x is not None:
            self.move(x, y)
        self.button(b, True)
        time.sleep(0.05)
        self.button(b, False)
        time.sleep(pause)

    def drag(self, x0, y0, x1, y1, steps=20, b=1):
        self.move(x0, y0)
        self.button(b, True)
        time.sleep(0.1)
        self.move(x1, y1, steps)
        time.sleep(0.1)
        self.button(b, False)
        time.sleep(0.2)

    def wheel(self, steps, horizontal=False):
        """Discrete wheel notches (positive: down / right)."""
        self.s.NotifyPointerAxisDiscrete(dbus.UInt32(1 if horizontal else 0), dbus.Int32(steps))
        time.sleep(0.1)

    def smooth(self, dy, n=10, dx=0.0):
        """Touchpad-like scrolling: n finger events, then the stop."""
        for i in range(n):
            self.s.NotifyPointerAxis(float(dx) / n, float(dy) / n, dbus.UInt32(4))  # FINGER
            time.sleep(0.016)
        self.s.NotifyPointerAxis(0.0, 0.0, dbus.UInt32(4 | 1))                       # FINISH
        time.sleep(0.1)

    # keyboard
    def keysym(self, sym, down):
        self.s.NotifyKeyboardKeysym(dbus.UInt32(sym), bool(down))

    def keycode(self, code, down):
        self.s.NotifyKeyboardKeycode(dbus.UInt32(code), bool(down))

    SYMS = {'Return': 0xff0d, 'Escape': 0xff1b, 'Tab': 0xff09, 'BackSpace': 0xff08,
            'Down': 0xff54, 'Up': 0xff52, 'Left': 0xff51, 'Right': 0xff53,
            'Home': 0xff50, 'End': 0xff57, 'Delete': 0xffff, 'F1': 0xffbe, 'F10': 0xffc7,
            'ctrl': 0xffe3, 'shift': 0xffe1, 'alt': 0xffe9, 'super': 0xffeb}

    def key(self, combo, hold=0.05):
        """'Return', 'ctrl+q', 'alt+f'..."""
        parts = combo.split('+')
        syms = [self.SYMS.get(p, ord(p) if len(p) == 1 else None) for p in parts]
        for s in syms:
            self.keysym(s, True)
            time.sleep(0.02)
        time.sleep(hold)
        for s in reversed(syms):
            self.keysym(s, False)
            time.sleep(0.02)
        time.sleep(0.1)

    def type(self, text):
        """Type text: each character as its keysym (the legacy keysym where
        the keymaps use one, e.g. abreve for ă).  mutter finds the key and
        the level itself, but not a level that needs Shift with AltGr: for
        upper case letters Shift is pressed here."""
        for c in text:
            sym = _keysym(c)
            shift = c.isupper() and ord(c) >= 0x80 and _keysym(c.lower()) != sym
            if shift:
                sym = _keysym(c.lower())
                self.keysym(0xffe1, True)
            self.keysym(sym, True)
            self.keysym(sym, False)
            if shift:
                self.keysym(0xffe1, False)
            time.sleep(0.03)
        time.sleep(0.1)

    # screen
    def screenshot(self, fn):
        if not self.shell:
            return None
        sh = self.bus.get_object('org.gnome.Shell.Screenshot', '/org/gnome/Shell/Screenshot')
        ok, used = sh.Screenshot(True, False, os.path.abspath(fn),
                                 dbus_interface='org.gnome.Shell.Screenshot')
        return used if ok else None

    def locate(self, app, points=((640, 400), (400, 300), (900, 500), (200, 200))):
        """Find the origin of the window under one of the points through the
        client's wl_pointer.enter trace (QT_WAYLAND_DEBUG=1)."""
        for (x, y) in points:
            self.move(1, 1)         # off our windows (GNOME Shell's top bar)
            time.sleep(0.1)
            since = app.mark()
            self.move(x, y)
            try:
                m = app.expect(r'enter (\d+) at (-?[\d.]+),(-?[\d.]+)', 1.0, since)
            except AssertionError:
                self.move(x + 1, y + 1)
                try:
                    m = app.expect(r'enter (\d+) at (-?[\d.]+),(-?[\d.]+)', 1.0, since)
                except AssertionError:
                    continue
            return (x - int(float(m.group(2))), y - int(float(m.group(3))))
        raise AssertionError('no window found under the pointer')


def check(cond, what):
    print(('PASS ' if cond else 'FAIL ') + what, flush=True)
    return cond
