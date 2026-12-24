"""What SSH does on Linux, Windows and Mac, before anything is built on it.

    python tests/remote/trials.py HOST PORT KEY [USER]

Connects to a computer (on GitHub: to itself) with the system's own ssh, and tells whether
bytes arrive unchanged, which programs outlive the connection, and which of them get to the
session of the person at the screen, where the graphics card is.
"""
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HOST, PORT, KEY = sys.argv[1:4]
USER = sys.argv[4] if len(sys.argv) > 4 else os.environ.get("USER") or os.environ.get("USERNAME")
WINDOWS, MAC = sys.platform == "win32", sys.platform == "darwin"
SSH = ["ssh", "-T", "-p", PORT, "-i", KEY, "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=accept-new", "-o", "ServerAliveInterval=15", "--", f"{USER}@{HOST}"]
WORK = Path(tempfile.mkdtemp(prefix="trials"))
PYTHON = sys.executable

# Writes the time into a file, again and again, and says in which session it runs.
BEATS = WORK / "beats.py"
BEATS.write_text('''
import json, os, sys, time
about = {"pid": os.getpid()}
if sys.platform == "win32":
    import ctypes
    session = ctypes.c_ulong()
    ctypes.windll.kernel32.ProcessIdToSessionId(os.getpid(), ctypes.byref(session))
    about["session"] = session.value
elif sys.platform == "darwin":
    import subprocess
    about["manager"] = subprocess.run(["launchctl", "managername"], capture_output=True, text=True).stdout.strip()
    metal = "import Metal; print(MTLCreateSystemDefaultDevice()?.name ?? \\"none\\")"
    try:
        about["metal"] = subprocess.run(["swift", "-e", metal], capture_output=True, text=True, timeout=100).stdout.strip()
    except Exception as why:
        about["metal"] = repr(why)[:80]
else:
    about["session"] = os.getsid(0)
for beat in range(240):
    about["beat"] = beat
    with open(sys.argv[1] + ".new", "w") as file:
        json.dump(about, file)
    os.replace(sys.argv[1] + ".new", sys.argv[1])
    time.sleep(0.5)
''', encoding="utf-8")


def say(text):
    print(text, flush=True)


def run(command, **more):
    started = time.time()
    done = subprocess.run([*SSH, command], capture_output=True, timeout=180, **more)
    return done, time.time() - started


def text(done):
    return (done.stdout + done.stderr).decode("utf-8", "replace").strip().replace("\r", "")


def shells():
    for command in ("uname -sm", "echo %OS% %PROCESSOR_ARCHITECTURE%", "echo $env:OS", "echo hello"):
        done, seconds = run(command)
        say(f"  {command!r}: {done.returncode}, {seconds:.1f} s, {text(done)[:150]!r}")
    done, _ = run("exit 7")
    say(f"  the exit code comes back: {done.returncode == 7}")
    unknown = subprocess.run([*SSH[:7], "-o", "BatchMode=yes", "-o", "UserKnownHostsFile=" + str(WORK / "nobody"), "--", f"{USER}@{HOST}", "echo hello"], capture_output=True, timeout=60)
    say(f"  an unknown computer: {unknown.returncode}, {text(unknown)[-160:]!r}")


def bytes_unchanged():
    sent = os.urandom(4 << 20) + bytes(range(256)) * 64 + b"\r\n\n\r\x1a\x00\x04" * 1000 + os.urandom(12 << 20)
    echo = WORK / "echo.py"
    echo.write_text("import shutil, sys\nshutil.copyfileobj(sys.stdin.buffer, sys.stdout.buffer, 1 << 16)\n", encoding="utf-8")
    done, seconds = run(f'"{PYTHON}" "{echo}"', input=sent)
    if WINDOWS and done.stdout != sent:
        say("  first way: " + text(done)[-150:])
    say(f"  {len(sent) >> 20} MB there and back unchanged: {done.stdout == sent}, {2 * len(sent) / seconds / 1e6:.0f} MB/s")


def tar_through():
    import io
    import tarfile

    content = os.urandom(3 << 20)
    packed = io.BytesIO()
    with tarfile.open(fileobj=packed, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        about = tarfile.TarInfo("some folder/ein Bild.bin")
        about.size, about.mode = len(content), 0o755
        tar.addfile(about, io.BytesIO(content))
    target = WORK / "unpacked"
    target.mkdir()
    done, _ = run(f'tar -xf - -C "{target}"', input=packed.getvalue())
    there = target / "some folder" / "ein Bild.bin"
    same = there.exists() and hashlib.sha256(there.read_bytes()).digest() == hashlib.sha256(content).digest()
    say(f"  tar through the connection: {same} {text(done)[:200]}")


def survivors():
    quoted = f'"{PYTHON}" "{BEATS}"'
    ways = {}
    if WINDOWS:
        def start(flags):
            helper = WORK / f"start{flags:x}.py"
            helper.write_text(f"import subprocess, sys\nsubprocess.Popen([{PYTHON!r}, {str(BEATS)!r}, sys.argv[1]], creationflags={flags}, stdin=-3, stdout=-3, stderr=-3, close_fds=True)\n", encoding="utf-8")
            return f'"{PYTHON}" "{helper}" "{{0}}"'

        ways["detached"] = start(0x8 | 0x200)
        ways["out of the job"] = start(0x8 | 0x200 | 0x01000000)
        task = WORK / "task.cmd"
        ways["a task of the person at the screen"] = 'schtasks /Create /F /TN PicAnnotateTrial /SC ONCE /ST 00:00 /SD 01/01/2035 /IT /TR "{1}" && schtasks /Run /TN PicAnnotateTrial'
        ways["a task without a person"] = 'schtasks /Create /F /TN PicAnnotateTrial2 /SC ONCE /ST 00:00 /SD 01/01/2035 /TR "{1}" && schtasks /Run /TN PicAnnotateTrial2'
        # As the program does it: without a limit of time, and also when a laptop runs on its battery.
        ways["a task described in a file"] = 'schtasks /Create /F /TN PicAnnotateTrial3 /XML "{2}" && schtasks /Run /TN PicAnnotateTrial3'
        ways["the same, while the file is open"] = 'schtasks /Create /F /TN PicAnnotateTrial4 /XML "{3}" && schtasks /Run /TN PicAnnotateTrial4'
        ways["through WMI"] = 'powershell -NoProfile -Command "Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{{CommandLine=\'{1}\'}} | Select-Object -ExpandProperty ReturnValue"'
    else:
        ways["nohup"] = f"nohup {quoted} '{{0}}' > /dev/null 2>&1 < /dev/null &"
        ways["setsid"] = f"setsid {quoted} '{{0}}' > /dev/null 2>&1 < /dev/null &"
        if MAC:
            del ways["setsid"]
            ways["launchctl, the session at the screen"] = "launchctl bootstrap gui/$(id -u) '{2}' && launchctl kickstart gui/$(id -u)/picannotate.trial"
            ways["launchctl, without a screen"] = "launchctl bootstrap user/$(id -u) '{3}' && launchctl kickstart user/$(id -u)/picannotate.trial2"
    if not MAC:
        ways["not detached at all"] = f"{quoted} \"{{0}}\""
    started = {}
    for number, (name, command) in enumerate(ways.items()):
        file = WORK / f"beat{number}.json"
        filled = command
        if WINDOWS:
            batch = WORK / f"run{number}.cmd"
            batch.write_text(f'@"{PYTHON}" "{BEATS}" "{file}"\n', encoding="utf-8")
            described = []
            who = subprocess.run(["whoami"], capture_output=True, text=True).stdout.strip()
            for index in range(2):
                task = WORK / f"task{number}-{index}.xml"
                task.write_bytes(b"\xff\xfe" + (
                    '<?xml version="1.0" encoding="UTF-16"?>\r\n<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">'
                    f'<Principals><Principal id="Author"><UserId>{who}</UserId><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>'
                    '<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>'
                    '<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><AllowStartOnDemand>true</AllowStartOnDemand><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>'
                    f'<Actions Context="Author"><Exec><Command>{PYTHON}</Command><Arguments>"{BEATS}" "{file}"</Arguments></Exec></Actions></Task>\r\n').encode("utf-16-le"))
                described.append(task)
            filled = command.format(file, batch, *described)
            held_open = open(described[1], "r+b") if "{3}" in command else None
        elif MAC:
            for index, label in ((2, "picannotate.trial"), (3, "picannotate.trial2")):
                plist = WORK / f"{label}.plist"
                if "{%d}" % index in command:
                    plist.write_text(f'''<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd"><plist version="1.0"><dict><key>Label</key><string>{label}</string><key>ProgramArguments</key><array><string>{PYTHON}</string><string>{BEATS}</string><string>{file}</string></array></dict></plist>''', encoding="utf-8")
            filled = command.replace("{0}", str(file)).replace("{2}", str(WORK / "picannotate.trial.plist")).replace("{3}", str(WORK / "picannotate.trial2.plist"))
        else:
            filled = command.replace("{0}", str(file))
        if name == "not detached at all":
            held = subprocess.Popen([*SSH, filled], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(6)
            held.kill()
            answer = "(the connection was cut)"
        else:
            try:
                done, seconds = run(filled, stdin=subprocess.DEVNULL)
                answer = f"{done.returncode} after {seconds:.1f} s {text(done)[-140:]!r}"
            except subprocess.TimeoutExpired:
                answer = "the connection stayed open"
        started[name] = (file, answer)
    time.sleep(12 if not MAC else 45)

    def beat(file):
        try:
            return json.loads(file.read_text())
        except (OSError, ValueError):
            return None

    before = {name: beat(file) for name, (file, _) in started.items()}
    time.sleep(4)
    for name, (file, answer) in started.items():
        now, was = beat(file), before[name]
        lives = bool(now and was and now["beat"] > was["beat"])
        say(f"  {name:38} {'LIVES ON' if lives else 'is gone' if now else 'never ran'}  {({k: v for k, v in (now or {}).items() if k not in ('pid', 'beat')})}  {answer}")


say(f"== {sys.platform}, as {USER} at {HOST}:{PORT}; {subprocess.run(['ssh', '-V'], capture_output=True, text=True).stderr.strip()}")
mine = subprocess.Popen([PYTHON, str(BEATS), str(WORK / "mine.json")])
for title, trial in (("the shell there", shells), ("bytes", bytes_unchanged), ("a packed folder", tar_through), ("programs that outlive the connection", survivors)):
    say(f"-- {title}")
    try:
        trial()
    except Exception as why:
        say(f"  FAILED: {why!r}"[:400])
try:
    say("-- this script itself, for comparison: " + (WORK / "mine.json").read_text())
except OSError as why:
    say(f"-- nothing for comparison: {why}")
if WINDOWS:
    say("-- who is at the screen\n" + subprocess.run("query user", shell=True, capture_output=True, text=True).stdout)
mine.kill()
