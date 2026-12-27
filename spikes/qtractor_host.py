"""Plays the probe instrument through the room effect in Qtractor and checks the
recorded output, then saves the project and does the same with the saved one.
Run it with spikes/qtractor-host."""
import os, re, shutil, signal, struct, subprocess, sys, time, wave
from xml.sax.saxutils import escape

PLUGINS = os.path.abspath("target/clap-test")
DIR = os.path.abspath("target/qtractor-host")
RATE, TICKS, BEAT = 48000, 960, 24000  # 120 bpm
failures = 0


def check(label, ok):
    global failures
    print("ok  " if ok else "FAIL", label, flush=True)
    failures += not ok


def varlen(n):
    out = [n & 127]
    while n := n >> 7:
        out.insert(0, n & 127 | 128)
    return bytes(out)


def midi(path, fmt, events):
    """events: (beat, bytes), in order."""
    data, last = b"", 0
    for beat, msg in events:
        t = int(beat * TICKS)
        data += varlen(t - last) + msg
        last = t
    data += b"\0\xff\x2f\0"
    with open(path, "wb") as f:
        f.write(b"MThd" + struct.pack(">IHHH", 6, fmt, 1, TICKS) + b"MTrk" + struct.pack(">I", len(data)) + data)


def nrpn(scale):
    v = int(scale * 0x3FFF)
    return [bytes([0xB0, c, x]) for c, x in ((99, 0), (98, 0), (6, v >> 7), (38, v & 127))]


def plugin(name, extra):
    return (f'<plugin type="CLAP"><filename>{escape(PLUGINS)}/{name}.clap</filename><index>0</index>'
            f"<activated>true</activated>{extra}</plugin>")


def write_project():
    midi(f"{DIR}/notes.mid", 0, [
        # Not at beat 0: Qtractor sends note-offs right after the transport starts.
        (1, bytes([0x90, 60, 127])), (3, bytes([0x80, 60, 0])),
        (4, bytes([0x90, 80, 127])), (6, bytes([0x80, 80, 0]))])
    midi(f"{DIR}/level.mid", 1, [(0, m) for m in nrpn(1)] + [(5, m) for m in nrpn(0.5)])
    midi(f"{DIR}/amount.mid", 1, [(0, m) for m in nrpn(0.25)])
    # Automation, since Qtractor 1.6.4 drops values that are only in <params>.
    curve = lambda name: (
        f'<curve-file><filename>{name}.mid</filename><curve-items><curve-item name="{name}" index="0" mode="Hold">'
        "<type>NONREGPARAM</type><channel>0</channel><param>0</param><process>true</process>"
        "<capture>false</capture><locked>false</locked><logarithmic>false</logarithmic><color>#ff0000</color>"
        "</curve-item></curve-items></curve-file>")
    with open(f"{DIR}/first.qtr", "w") as f:
        f.write(f"""<!DOCTYPE qtractorSession>
<session name="first"><properties><directory>{escape(DIR)}</directory><sample-rate>{RATE}</sample-rate>
<tempo>120</tempo><ticks-per-beat>{TICKS}</ticks-per-beat><beats-per-bar>4</beats-per-bar><beat-divisor>2</beat-divisor></properties>
<tracks><track name="probe" type="midi">
<properties><input-bus>Master</input-bus><output-bus>Master</output-bus><midi-omni>false</midi-omni><midi-channel>0</midi-channel></properties>
<state><mute>false</mute><solo>false</solo><record>false</record><monitor>false</monitor><gain>1</gain><panning>0</panning></state>
<clips><clip name="notes"><properties><name>notes</name><start>0</start><offset>0</offset><length>{7 * BEAT}</length><gain>1</gain></properties>
<midi-clip><filename>notes.mid</filename><track-channel>0</track-channel><revision>0</revision></midi-clip></clip></clips>
<plugins>{plugin("probe", curve("level"))}{plugin("room", curve("amount"))}</plugins>
</track></tracks></session>
""")


def transport(*commands):
    subprocess.run(["jack_transport"], input="\n".join(commands) + "\nquit\n", text=True, capture_output=True, timeout=10)


def ports():
    return subprocess.run(["jack_lsp"], text=True, capture_output=True).stdout


def run(project, wav, save=False):
    """Opens the project, plays and records it; returns [left, right]."""
    log = open(f"{DIR}/{wav}.log", "w")
    env = dict(os.environ, HOME=f"{DIR}/home", CLAP_PATH=PLUGINS)
    q = subprocess.Popen(["qtractor", project], cwd=DIR, env=env, stdout=log, stderr=log)
    try:
        for _ in range(100):
            if "Qtractor:Master/out_1" in ports():
                break
            time.sleep(0.2)
        time.sleep(4)
        transport("stop", "locate 0")
        time.sleep(1)
        rec = subprocess.Popen(["jack_rec", "-f", f"{DIR}/{wav}", "-d", "6", "-b", "16", "-B", "1048576",
                                "Qtractor:Master/out_1", "Qtractor:Master/out_2"], stdout=log, stderr=log)
        time.sleep(1)
        transport("play")
        rec.wait(timeout=20)
        transport("stop")
        if save:
            time.sleep(1)
            q.send_signal(signal.SIGUSR1)
            time.sleep(3)
        check(f"{project}: Qtractor is still running", q.poll() is None)
    finally:
        q.kill()
        q.wait()
    check(f"{project}: the recording has no gaps", "overruns" not in open(log.name).read())
    with wave.open(f"{DIR}/{wav}") as w:
        s = struct.unpack(f"<{w.getnframes() * 2}h", w.readframes(w.getnframes()))
    return [[x / 32767 for x in s[c::2]] for c in (0, 1)]


def verify(name, channels):
    left, right = channels
    start = next((i for i, x in enumerate(left) if abs(x) > 0.01), None)
    check(f"{name}: there is sound", start is not None)
    if start is None:
        return
    at = lambda ch, beat: ch[start + int(beat * BEAT)]
    got = [round(at(left, b), 4) for b in (1, 2.5, 3.5, 4.5, 5.5)]
    print("    left ", got, "right", [round(at(right, b), 4) for b in (1, 2.5, 3.5, 4.5, 5.5)])
    near = lambda xs, ys: all(abs(x - y) < 0.002 for x, y in zip(xs, ys))
    check(f"{name}: both notes play, and end", near(got[:3] + got[4:], [0.15, 0, 0.2, 0]))
    check(f"{name}: automation halves the level", near(got[3:4], [0.1]))
    check(f"{name}: the effect's echo is on the right", near([at(right, 1), at(right, 3.5)], [0.25, 0.3333]))
    edge = next((i for i in range(start + int(3.6 * BEAT), start + 5 * BEAT) if left[i] < 0.19), start) - start
    print("    automation heard", edge - 4 * BEAT, "frames after its place")


shutil.rmtree(DIR, ignore_errors=True)
os.makedirs(f"{DIR}/home")
write_project()
jackd = subprocess.Popen(["jackd", "-r", "-d", "dummy", "-r", str(RATE), "-p", "256"],
                         stdout=open(f"{DIR}/jackd.log", "w"), stderr=subprocess.STDOUT)
try:
    time.sleep(2)
    verify("written project", run("first.qtr", "first.wav", save=True))
    saved = open(f"{DIR}/first.qtr").read()
    check("Qtractor saved the project, with both plugins' state",
          "<session" in saved and "version=" in saved and saved.count('key="state"') == 2)
    verify("saved project", run("first.qtr", "second.wav"))
    # Without the host's copy of the values and the automation of the effect,
    # its amount (0.5 by default) can only come from the plugin's saved state.
    head, room = saved.split("room.clap")
    room = re.sub(r"<curve-file>.*?</curve-file>", "", room, count=1, flags=re.S)
    saved = head + "room.clap" + room
    with open(f"{DIR}/state-only.qtr", "w") as f:
        f.write(re.sub(r"<params>.*?</params>", "<params/>", saved, flags=re.S))
    verify("saved plugin state alone", run("state-only.qtr", "third.wav"))
finally:
    jackd.terminate()
    jackd.wait()
print("qtractor-host", "passed" if not failures else f"FAILED: {failures}")
sys.exit(bool(failures))
