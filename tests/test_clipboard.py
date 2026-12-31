"""The clipboard from end to end: Android's helper (this script), the server, the guest's addon and a desktop, which
is a second server, or a stock Xwayland. usage: test_clipboard.py BIN_DIR FOLDER wayland|older|x11"""
import ctypes as C
import os
import select
import signal
import socket
import subprocess
import sys
import time

BIN, FOLDER, KIND = sys.argv[1:4]
MOST = 65536
LONG = "".join(chr(0x4E00 + i % 5000) for i in range(MOST // 3)) + "x"  # three bytes each
assert len(LONG.encode()) == MOST
running, failed = [], False


def expect(ok, what):
    global failed
    if not ok:
        print("FAILED:", what)
        failed = True


def run(name, *command, **env):
    log = open(FOLDER + "/" + name + ".log", "w+")
    keep = {k: v for k, v in os.environ.items() if k.startswith(("PATH", "ASAN", "UBSAN", "LD_"))}
    process = subprocess.Popen(command, stdout=log, stderr=log, env={**keep, **env})
    process.log = log.name
    running.append(process)
    return process


def until(true, seconds=5):
    end = time.time() + seconds
    while not true() and time.time() < end:
        time.sleep(0.02)
    return true()


class Panel:
    """A server with a window on it, and its Android's helper."""

    def __init__(self, name, **env):
        self.folder = FOLDER + "/" + name
        os.mkdir(self.folder)
        self.socket = self.folder + "/wayland-3"
        self.process = run(name, BIN + "/fake-panel", self.socket, "400", "800", "90", self.folder + "/image",
                           CLIPBOARD=self.folder + "/helper", HIDE="1", **env)
        until(lambda: os.path.exists(self.socket))
        self.helper = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.helper.connect(self.folder + "/helper")
        self.window = run(name + "-window", BIN + "/clawd", self.socket, "60")
        expect(self.hears() == b"S", name + ": the helper is told that the guest is shown")

    def hears(self, seconds=5.0):
        if not select.select([self.helper], [], [], seconds)[0]:
            return None
        return self.helper.recv(MOST + 1)

    def says(self, text):
        self.helper.send(b"T" + text.encode())

    def quiet(self, why):
        got = self.hears(0.4)
        expect(got is None, "%s: and yet %r came" % (why, got and got[:20]))

    def turn(self, to):
        self.process.send_signal(signal.SIGUSR2)
        expect(self.hears() == to, "the helper is told %r" % to)

    def said(self, text):
        return until(lambda: text in open(self.process.log).read())


def ends(process, why):
    try:
        code = process.wait(5)
    except subprocess.TimeoutExpired:
        code = "still running"
    expect(code == 0, "%s: %s" % (why, code))


def wayland():
    zygone, desktop = Panel("zygone"), Panel("desktop", **({"WLR": "1"} if KIND == "older" else {}))
    zygone.says("before the addon")
    time.sleep(0.2)
    # A desktop that crashed left this one behind.
    socket.socket(socket.AF_UNIX).bind(desktop.folder + "/wayland-0")
    addon = run("addon", BIN + "/zygone-clipboard", zygone.socket, XDG_RUNTIME_DIR=desktop.folder)
    expect(desktop.hears() == b"Tbefore the addon", "what Android had is there from the start")
    for text in "to the desktop \U0001F5FF", "again", "again", LONG:
        zygone.says(text)
        expect(desktop.hears() == b"T" + text.encode(), "Android's text reaches the desktop: " + text[:20])
    zygone.quiet("what came from Android does not go back")
    for text in "from the desktop \U0001F5FF", "a second", LONG:
        desktop.says(text)
        expect(zygone.hears() == b"T" + text.encode(), "the desktop's text reaches Android: " + text[:20])
    desktop.quiet("what came from the desktop does not go back")

    zygone.turn(b"H")
    desktop.says("while hidden")
    zygone.quiet("a hidden desktop sets nothing")
    expect(zygone.said("the desktop is hidden"), "and the log says why")
    zygone.turn(b"S")
    desktop.says("shown again")
    expect(zygone.hears() == b"Tshown again", "it does once it is shown")

    # A helper that waits for a busy Android reads nothing. It is told all the same, late.
    for i in range(8):
        desktop.says(str(i) + LONG[:-1])
        time.sleep(0.1)
    zygone.process.send_signal(signal.SIGUSR2)
    time.sleep(0.2)
    got = None
    while got != b"H" and (got := zygone.hears(1)):
        pass
    expect(got == b"H", "a helper that was busy hears in the end that the guest is hidden")
    zygone.turn(b"S")
    desktop.says("after that")
    expect(zygone.hears() == b"Tafter that", "and it is still shared")

    zygone.helper.close()
    expect(zygone.said("no longer shared"), "the log tells of a helper that ended")
    desktop.says("to nobody")
    expect(zygone.process.poll() is None, "the server goes on without it")

    desktop.window.kill()
    desktop.process.terminate()
    expect(until(lambda: addon.poll() is not None), "the addon ends with the desktop")
    zygone.window.kill()
    server = zygone.process  # nothing is on it now: two seconds, and it ends
    ends(server, "the server ends without the addon and the window")


class X11:
    """A program on the X server that copies and pastes, with what the ICCCM asks of it."""
    NOTIFY, REQUEST, PROPERTY = 31, 30, 28

    class Event(C.Union):
        class Request(C.Structure):  # XSelectionRequestEvent, and XSelectionEvent less its owner
            _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("sent", C.c_int), ("display", C.c_void_p),
                        ("owner", C.c_ulong), ("requestor", C.c_ulong), ("selection", C.c_ulong),
                        ("target", C.c_ulong), ("property", C.c_ulong), ("time", C.c_ulong)]

        class Notify(C.Structure):
            _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("sent", C.c_int), ("display", C.c_void_p),
                        ("requestor", C.c_ulong), ("selection", C.c_ulong), ("target", C.c_ulong),
                        ("property", C.c_ulong), ("time", C.c_ulong)]

        class Property(C.Structure):
            _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("sent", C.c_int), ("display", C.c_void_p),
                        ("window", C.c_ulong), ("atom", C.c_ulong), ("time", C.c_ulong), ("state", C.c_int)]
        _fields_ = [("type", C.c_int), ("request", Request), ("notify", Notify), ("property", Property),
                    ("pad", C.c_long * 24)]

    def __init__(self, display):
        self.x = X = C.CDLL("libX11.so.6")
        X.XOpenDisplay.restype = C.c_void_p
        for name in "XDefaultRootWindow", "XCreateSimpleWindow", "XInternAtom", "XGetSelectionOwner":
            getattr(X, name).restype = C.c_ulong
        self.d = C.c_void_p(X.XOpenDisplay(display.encode()))
        root = C.c_ulong(X.XDefaultRootWindow(self.d))
        self.window = C.c_ulong(X.XCreateSimpleWindow(self.d, root, 0, 0, 1, 1, 0, C.c_ulong(0), C.c_ulong(0)))
        self.clipboard, self.targets, self.utf8, self.incr, self.mine, self.secret = (
            self.atom(n) for n in ("CLIPBOARD", "TARGETS", "UTF8_STRING", "INCR", "MINE", "x-kde-passwordManagerHint"))
        self.served = 0

    def atom(self, name):
        return self.x.XInternAtom(self.d, name.encode(), 0)

    def next(self, kind, seconds=5):
        """The next event of that kind, and serves what is asked of us meanwhile."""
        end, event = time.time() + seconds, self.Event()
        while time.time() < end:
            if not self.x.XPending(self.d):
                time.sleep(0.005)
                continue
            self.x.XNextEvent(self.d, C.byref(event))
            if event.type == self.REQUEST:
                self.serve(event.request)
            elif event.type == kind:
                return event
        return None

    def put(self, window, name, kind, data, wide=0):
        self.x.XChangeProperty(self.d, C.c_ulong(window), C.c_ulong(name), C.c_ulong(kind), 32 if wide else 8, 0,
                               data, wide or len(data))

    def copy(self, text, piece=0, more=()):
        self.text, self.piece, self.more = text.encode(), piece, more
        self.x.XSetSelectionOwner(self.d, C.c_ulong(self.clipboard), self.window, C.c_ulong(0))
        self.x.XFlush(self.d)

    def serve(self, r):
        self.served += 1
        requestor, name, target = r.requestor, r.property, r.target
        reply = self.Event()
        reply.notify = self.Event.Notify(self.NOTIFY, 0, 1, None, requestor, r.selection, target, name, r.time)
        pieces = []
        if target == self.targets:
            atoms = [self.targets, self.utf8, *self.more]
            self.put(requestor, name, 4, (C.c_ulong * len(atoms))(*atoms), len(atoms))
        elif self.piece:
            pieces = [self.text[i:i + self.piece] for i in range(0, len(self.text), self.piece)] + [b""]
            self.x.XSelectInput(self.d, C.c_ulong(requestor), C.c_long(1 << 22))
            self.put(requestor, name, self.incr, (C.c_ulong * 1)(len(self.text)), 1)
        else:
            self.put(requestor, name, self.utf8, self.text)
        self.x.XSendEvent(self.d, C.c_ulong(requestor), 0, C.c_long(0), C.byref(reply))
        self.x.XFlush(self.d)
        for piece in pieces:  # each once the one before is taken
            while (event := self.next(self.PROPERTY)) and event.property.state != 1:
                pass
            self.put(requestor, name, self.utf8, piece)
            self.x.XFlush(self.d)

    def paste(self, target=None):
        self.x.XConvertSelection(self.d, C.c_ulong(self.clipboard), C.c_ulong(target or self.utf8),
                                 C.c_ulong(self.mine), self.window, C.c_ulong(0))
        self.x.XFlush(self.d)
        event = self.next(self.NOTIFY)
        if not event or not event.notify.property:
            return None
        kind, wide, count, left, data = C.c_ulong(), C.c_int(), C.c_ulong(), C.c_ulong(), C.c_void_p()
        self.x.XGetWindowProperty(self.d, self.window, C.c_ulong(self.mine), C.c_long(0), C.c_long(1 << 20), 1,
                                  C.c_ulong(0), C.byref(kind), C.byref(wide), C.byref(count), C.byref(left),
                                  C.byref(data))
        if wide.value == 32:
            return list((C.c_ulong * count.value).from_address(data.value))
        return C.string_at(data, count.value).decode()

    def owned_by_another(self, than=0):
        return until(lambda: self.x.XGetSelectionOwner(self.d, C.c_ulong(self.clipboard)) not in (0, than))


def x11():
    zygone = Panel("zygone")
    number = next(n for n in range(70, 99) if not os.path.exists("/tmp/.X11-unix/X%d" % n))
    display = ":%d" % number
    xwayland = run("xwayland", "Xwayland", display, "-shm", WAYLAND_DISPLAY=zygone.socket, XDG_RUNTIME_DIR=FOLDER)
    until(lambda: os.path.exists("/tmp/.X11-unix/X%d" % number))
    time.sleep(0.5)
    program = X11(display)
    addon = run("addon", BIN + "/zygone-clipboard", zygone.socket, DISPLAY=display)
    until(lambda: "shared" in open(addon.log).read())

    for text in "to the desktop \U0001F5FF", "again", LONG:
        zygone.says(text)
        got = until(lambda: program.paste() == text, 3)
        expect(got, "Android's text reaches X11: " + text[:20])
    expect(program.utf8 in program.paste(program.targets), "and it is offered as UTF8_STRING")
    expect(program.paste(program.incr) is None, "a paste in a form that is not there is refused, and answered")
    zygone.quiet("what came from Android does not go back")

    for text, piece in ("from X11 \U0001F5FF", 0), ("a second", 0), ("in pieces, " * 900, 4000), (LONG, 0), (LONG, 30000):
        program.copy(text, piece)
        program.next(None, 0.5)
        got = zygone.hears()
        expect(got == b"T" + text.encode(), "X11's text reaches Android, in pieces of %d: %s" % (piece, text[:20]))
    mine = program.x.XGetSelectionOwner(program.d, C.c_ulong(program.clipboard))
    expect(mine == program.window.value, "and the program still owns it: no loop")
    before = program.served
    program.next(None, 0.4)
    expect(program.served == before, "and nobody asks it again")

    for text, piece, more, why in ((LONG + "y", 0, (), "longer than"), (LONG + "y", 30000, (), "longer than"),
                                   ("secret", 0, (program.secret,), "secret")):
        program.copy(text, piece, more)
        program.next(None, 0.5)
        zygone.quiet("X11's copy stays there: " + why)
        expect(until(lambda: why in open(addon.log).read()), "and the addon says why: " + why)
    program.copy("after those")
    program.next(None, 0.5)
    expect(zygone.hears() == b"Tafter those", "a short one goes over after them")

    expect(addon.poll() is None, "the addon still runs")
    zygone.window.kill()
    xwayland.terminate()
    ends(addon, "the addon ends with the X server")
    ends(zygone.process, "the server ends after both")


try:
    x11() if KIND == "x11" else wayland()
finally:
    for p in running:
        if p.poll() is None:
            p.kill()
        p.wait()
if failed:
    for p in running:
        print("---", p.log, "\n" + open(p.log).read())
sys.exit(failed)
