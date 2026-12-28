"""Runs the Windows app and plays the phone. Usage: windows.py PhonePen.exe folder-for-pictures
Needs: pip install cryptography pillow zxing-cpp zeroconf"""
import ctypes, json, os, subprocess, sys, time
from ctypes import wintypes
from pathlib import Path
from PIL import ImageGrab
import zeroconf, zxingcpp

app, out = str(Path(sys.argv[1]).resolve()), Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
notes = Path(os.environ["LOCALAPPDATA"]) / "PhonePen" / "notes.json"
os.environ["PHONEPEN_PORT"] = "45999"
user = ctypes.windll.user32
user.WindowFromPoint.argtypes = [wintypes.POINT]
user.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))

def picture(name):
    p = ImageGrab.grab(include_layered_windows=True)
    p.save(out / f"{name}.png")
    return p

def phone(*a, wait=True):
    p = subprocess.Popen([sys.executable, str(Path(__file__).with_name("phone.py")), *a])
    if wait: assert p.wait() == 0
    return p

def front():
    b = ctypes.create_unicode_buffer(200)
    user.GetWindowTextW(user.GetForegroundWindow(), b, 200)
    return b.value

def ink(p, box=None):
    """How many pixels have the green pen's colour."""
    p = p.crop(box) if box else p
    return sum(n for n, (r, g, b) in p.convert("RGB").getcolors(1 << 24) if abs(r - 0x2E) + abs(g - 0x9E) + abs(b - 0x44) < 30)

print("update check:", subprocess.run([app, "--updates"], capture_output=True, text=True).stdout)  # no assert: the website may be down
editor = subprocess.Popen(["notepad.exe"])
time.sleep(3)
green = ink(picture("0-before"))
me = subprocess.Popen([app])
time.sleep(4)
code = zxingcpp.read_barcodes(picture("1-pairing"))
assert code, "the code on screen can't be read"
with zeroconf.Zeroconf() as z:  # the phone looks for the computer by name
    found = []
    zeroconf.ServiceBrowser(z, "_phonepen._tcp.local.", handlers=[lambda zeroconf, service_type, name, state_change: found.append(name)])
    time.sleep(3)
    assert found, "not announced on the network"
    info = z.get_service_info("_phonepen._tcp.local.", found[0])
    assert info and info.port == 45999 and info.parsed_addresses(), info
    announced = [a for a in info.parsed_addresses() if "." in a]
    print(announced, code[0].text.split("|")[3])
    assert code[0].text.split("|")[3].split(",")[0] in announced, "the real network's address"
phone("pair", code[0].text)
p = phone("run", "p 1 30", "sleep 3", wait=False)  # with signal bars
time.sleep(1.5)
assert ink(picture("2-page")) > 1000
assert p.wait() == 0

p = phone("run", "c mode screen d1", "sleep 1", "wave 400 300 1500 300", "h 1300 900", "state mode=screen", "sleep 2", "print", wait=False)
time.sleep(4)
assert ink(picture("3-screen")) > 1000
assert p.wait() == 0

p = phone("run", "c targets", "app screen Notepad", "sleep 1", "wave 400 300 1500 300", "sleep 3", "print", wait=False)
time.sleep(4.5)
shot = picture("4-window")
assert "Notepad" in front(), front()
r = wintypes.RECT()
user.GetWindowRect(user.GetForegroundWindow(), ctypes.byref(r))
inside = ink(shot, (max(r.left, 0), max(r.top, 0), r.right, r.bottom))
assert inside > 300 and ink(shot) - inside <= green, "ink belongs inside the window"
p.wait()

# The ink follows its window, and hides behind another one. A click on it reaches the window below.
p = phone("run", "c targets", "app screen Notepad", "sleep 0.5", "wave 400 300 1500 300", "sleep 6", wait=False)
time.sleep(2.5)
note = user.GetForegroundWindow()
user.SetWindowPos(note, 0, r.left + 60, r.top + 40, 0, 0, 1)
time.sleep(1)
moved = picture("5-moved")
assert ink(moved, (r.left + 60, r.top + 40, r.right, r.bottom)) > 300 and ink(moved, (r.left, r.top, r.left + 55, r.bottom)) == 0
x, y = (r.left + r.right) // 2, (r.top + r.bottom) // 2
root = lambda: user.GetAncestor(user.WindowFromPoint(wintypes.POINT(x, y)), 2)
assert root() == note, "clicks go to the overlay"
user.ShowWindow(note, 6)  # minimize
time.sleep(1)
assert ink(picture("6-hidden")) <= green
user.ShowWindow(note, 9)
assert p.wait() == 0

phone("run", "c mode mouse d1", "sleep 0.5", "h 1300 600", "sleep 0.5")
at = wintypes.POINT()
user.GetCursorPos(ctypes.byref(at))
w, h = user.GetSystemMetrics(0), user.GetSystemMetrics(1)
assert abs(at.x - w / 2) < 3 and abs(at.y - h / 2) < 3, (at.x, at.y, w, h)

phone("run", "c mode page", "c next", "sleep 2", "state prev=true")
picture("7-second-page")
window = user.FindWindowW("PhonePen", None)
user.PostMessageW(window, 0x100, 0x70, 0)  # F1
time.sleep(1)
picture("8-guide")
user.PostMessageW(window, 0x10, 0, 0)  # close
assert me.wait(10) == 0
book = json.loads(notes.read_text())
assert len(book["pages"]) == 2 and len(book["pages"][0]["strokes"]) == 5
editor.kill()
print("windows ok")
