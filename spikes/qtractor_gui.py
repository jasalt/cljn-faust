"""Checks the windows of exported plugins in Qtractor. Run it with spikes/qtractor-gui."""
import ctypes, os, re, signal, subprocess, sys, time

PLUGINS = os.path.abspath("target/clap-test")
DIR = os.path.abspath("target/qtractor-gui")
failures = 0


def check(label, ok):
    global failures
    print("ok  " if ok else "FAIL", label, flush=True)
    failures += not ok


def x(*args):
    return subprocess.run(["xdotool", *map(str, args)], capture_output=True, text=True).stdout


def windows(prefix):
    return x("search", "--onlyvisible", "--name", f"^{prefix}").split()


def size(w):
    g = dict(line.split("=") for line in x("getwindowgeometry", "--shell", w).split())
    return int(g["X"]), int(g["Y"]), int(g["WIDTH"]), int(g["HEIGHT"])


def picture(name):
    subprocess.run(["import", "-window", "root", f"{DIR}/{name}.png"])


def colours(w):
    out = subprocess.run(["import", "-window", w, "-format", "%k", "info:"], capture_output=True, text=True).stdout
    return int(out or 0)


def open_editor(row):
    left, top, _, _ = size(windows(".*gui.qtr")[0])
    x("mousemove", left + 192, top + 184 + 16 * row)  # the plugin in the track's list
    time.sleep(0.3)
    x("click", "--repeat", 2, "--delay", 80, 1)
    time.sleep(2)


def drag(w, by):
    left, top, _, _ = size(w)
    x("mousemove", left + 50, top + 31)
    time.sleep(0.4)
    x("mousedown", 1)
    time.sleep(0.3)
    for _ in range(5):
        x("mousemove_relative", "--", 0, by // 5)
        time.sleep(0.15)
    x("mouseup", 1)
    time.sleep(0.7)


class ClientMessage(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int), ("display", ctypes.c_void_p),
                ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong), ("format", ctypes.c_int),
                ("data", ctypes.c_long * 5), ("room", ctypes.c_long * 24)]  # as large as an XEvent


def close_window(w):
    """What a window manager does for the close button; there is none here."""
    lib = ctypes.CDLL(os.environ["X11_LIB"] + "/lib/libX11.so.6")
    lib.XOpenDisplay.restype = ctypes.c_void_p
    lib.XInternAtom.restype = ctypes.c_ulong
    d = ctypes.c_void_p(lib.XOpenDisplay(None))
    atom = lambda name: lib.XInternAtom(d, name, 0)
    e = ClientMessage(type=33, window=int(w), message_type=atom(b"WM_PROTOCOLS"), format=32)
    e.data[0] = atom(b"WM_DELETE_WINDOW")
    lib.XSendEvent(d, ctypes.c_ulong(int(w)), 0, ctypes.c_long(0), ctypes.byref(e))
    lib.XCloseDisplay(d)


def saved():
    q.send_signal(signal.SIGUSR1)  # save
    time.sleep(1.5)
    return {n: float(v) for n, v in re.findall(r'<param [^>]*name="(\w+)"[^>]*>([^<]*)', open(f"{DIR}/gui.qtr").read())}


open(f"{DIR}/pipewire.conf", "w").write("""
context.properties = { core.daemon = true core.name = pipewire-0 default.clock.rate = 48000 default.clock.quantum = 256 }
context.spa-libs = { support.* = support/libspa-support }
context.modules = [
  { name = libpipewire-module-protocol-native } { name = libpipewire-module-metadata }
  { name = libpipewire-module-spa-node-factory } { name = libpipewire-module-client-node }
  { name = libpipewire-module-access } { name = libpipewire-module-adapter } { name = libpipewire-module-link-factory }
]
context.objects = [
  { factory = metadata args = { metadata.name = default } }
  { factory = spa-node-factory args = { factory.name = support.node.driver node.name = Dummy-Driver priority.driver = 20000 } }
]
""")
plugins = "".join(f'<plugin type="CLAP"><filename>{PLUGINS}/{n}-gui.clap</filename><index>0</index>'
                  "<activated>true</activated></plugin>" for n in ("probe", "room"))
open(f"{DIR}/gui.qtr", "w").write(f"""<!DOCTYPE qtractorSession>
<session name="gui"><properties><directory>{DIR}</directory><sample-rate>48000</sample-rate></properties>
<tracks><track name="probe" type="midi">
<properties><input-bus>Master</input-bus><output-bus>Master</output-bus></properties>
<plugins>{plugins}</plugins></track></tracks></session>
""")
env = dict(os.environ, HOME=f"{DIR}/home", XDG_RUNTIME_DIR=f"{DIR}/run", PIPEWIRE_RUNTIME_DIR=f"{DIR}/run",
           QT_QPA_PLATFORM="xcb", CLAP_PATH=PLUGINS)
log = open(f"{DIR}/log", "w")
pipewire = subprocess.Popen(["pipewire", "-c", f"{DIR}/pipewire.conf"], env=env, stdout=log, stderr=log)
time.sleep(1.5)
q = subprocess.Popen(["pw-jack", "qtractor", "gui.qtr"], cwd=DIR, stdout=log, stderr=log,
                     env=dict(env, LD_PRELOAD=f"{DIR}/fake_alsa_seq.so"))
try:
    time.sleep(8)
    before = saved()
    print("    before", before)
    editors = []
    for row, name in enumerate(("probe", "room")):
        open_editor(row)
        found = windows(f"{name}-gui - ")  # Qtractor's window; ours in it has no " - "
        check(f"{name}: its window opens inside Qtractor's", bool(found) and len(windows(f"{name}-gui$")) == 1)
        if not found:
            picture("failed")
            sys.exit(1)
        x("windowmove", found[0], 300, 330 + 230 * row)
        time.sleep(0.7)
        check(f"{name}: and draws", colours(found[0]) > 10)
        editors.append(found[0])
    picture("open")
    drag(editors[0], 40)
    drag(editors[1], -40)
    picture("dragged")
    after = saved()
    print("    after ", after)
    check("dragging down lowers the value in Qtractor", after["level"] < before["level"])
    check("dragging up raises it", after["amount"] > before["amount"])
    x("windowsize", editors[0], 520, 200)
    time.sleep(1)
    check("the window follows a resize", size(windows("probe-gui$")[0])[2:] == (520, 200))
    picture("resized")
    closed = reopened = 0
    for _ in range(3):
        close_window(editors[0])
        time.sleep(1)
        closed += not windows("probe-gui")
        open_editor(0)
        found = windows("probe-gui - ")
        if not found:
            break
        editors[0] = found[0]
        reopened += len(windows("probe-gui$")) == 1 and colours(found[0]) > 10
    print("    closed", closed, "reopened", reopened)
    check("closes and opens again, three times", closed == reopened == 3)
    check("the other window still draws", colours(editors[1]) > 10)
    picture("reopened")
    check("Qtractor is still running", q.poll() is None)
finally:
    q.kill()
    pipewire.kill()
print("qtractor-gui", "passed" if not failures else f"FAILED: {failures}")
sys.exit(bool(failures))
