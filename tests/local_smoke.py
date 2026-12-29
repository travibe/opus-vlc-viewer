"""Windows x64 SDK-host smoke test. Pass a generated video, a second video and a FLAC."""
import ctypes as C
from ctypes import wintypes as W
import mmap
import math
import struct
import wave
import os
from pathlib import Path
import re
import subprocess
import tempfile
import shutil
import sys
import time
import uuid
import winreg

if not __debug__:
    raise RuntimeError("Run this assertion-based test without python -O")
def isolate_desktop():
    # SetThreadDesktop is thread-local. Doing it in a launcher does not
    # reliably put the Python process that creates the controls there.
    ui = C.WinDLL("user32", use_last_error=True)
    ui.CreateDesktopW.argtypes = [W.LPCWSTR, W.LPCWSTR, C.c_void_p, W.DWORD, W.DWORD, C.c_void_p]
    ui.CreateDesktopW.restype = W.HANDLE
    ui.SetThreadDesktop.argtypes = [W.HANDLE]
    ui.GetThreadDesktop.argtypes = [W.DWORD]
    ui.GetThreadDesktop.restype = W.HANDLE
    ui.GetUserObjectInformationW.argtypes = [W.HANDLE, C.c_int, C.c_void_p, W.DWORD, C.POINTER(W.DWORD)]
    name = "OpusSeekTest-" + uuid.uuid4().hex
    desk = ui.CreateDesktopW(name, None, None, 0, 0x10000000, None)
    if not desk or not ui.SetThreadDesktop(desk):
        raise C.WinError(C.get_last_error())
    current = ui.GetThreadDesktop(C.windll.kernel32.GetCurrentThreadId())
    actual, required = C.create_unicode_buffer(128), W.DWORD()
    if not ui.GetUserObjectInformationW(current, 2, actual, C.sizeof(actual), C.byref(required)):
        raise C.WinError(C.get_last_error())
    assert actual.value == name, "test window must use a private desktop"
    print("Private test desktop verified", flush=True)


if any(os.getenv("OPUS_VLC_" + name + "_TEST") for name in
       ("HOVER", "RESIZE", "INTERRUPT", "REPAINT", "VOLUME", "SEEK")):
    isolate_desktop()
elif os.getenv("OPUS_VLC_TEST_SWITCH"):
    isolate_desktop()

import tkinter as tk

ROOT = Path(__file__).resolve().parents[1]
if len(sys.argv) not in (4, 5):
    raise SystemExit("Pass a generated MP4, a second video and a FLAC")
scratch_dir = tempfile.TemporaryDirectory()
def copy_sample(index, source):
    dest = Path(scratch_dir.name) / (str(index) + "-" + source.name)
    shutil.copyfile(source, dest)
    return dest
video, second, audio = [copy_sample(i, Path(arg)) for i, arg in enumerate(sys.argv[1:4])]
restart_check = len(sys.argv) == 5
test_id = uuid.UUID(hex=sys.argv[4]).hex if restart_check else uuid.uuid4().hex
test_key = "Software\\OpusVlcViewerTest-" + test_id
# The pane reads preferences as soon as it is created.
test_hive = winreg.CreateKeyEx(winreg.HKEY_CURRENT_USER, test_key, access=winreg.KEY_ALL_ACCESS)
override = C.windll.advapi32.RegOverridePredefKey
override.argtypes = [W.HKEY, W.HKEY]
error = override(W.HKEY(winreg.HKEY_CURRENT_USER), W.HKEY(int(test_hive)))
if error:
    raise C.WinError(error)
if not restart_check:
    with winreg.CreateKey(winreg.HKEY_CURRENT_USER, "Software\\OpusVlcViewer") as prefs:
        winreg.SetValueEx(prefs, "Volume", 0, winreg.REG_DWORD, 0)
        if os.getenv("OPUS_VLC_TEST_RENDERER"):
            winreg.SetValueEx(prefs, "Renderer", 0, winreg.REG_DWORD, int(os.environ["OPUS_VLC_TEST_RENDERER"]))
root = tk.Tk()
root.title("VLC viewer local playback test")
root.geometry("680x400")
root.update()
user = C.WinDLL("user32", use_last_error=True)
binary_dir = Path(os.environ.get("OPUS_VLC_TEST_BIN", ROOT / "dist"))
dll = C.WinDLL(str(binary_dir / "OpusVlcViewer.dll"))
dll.DVP_CreateViewer.argtypes = [W.HWND, C.POINTER(W.RECT), W.DWORD]
dll.DVP_CreateViewer.restype = W.HWND
user.SendMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
user.SendMessageW.restype = W.LPARAM
user.GetDlgItem.argtypes = [W.HWND, C.c_int]
user.GetDlgItem.restype = W.HWND
user.IsWindowEnabled.argtypes = [W.HWND]
user.DestroyWindow.argtypes = [W.HWND]
pane = dll.DVP_CreateViewer(root.winfo_id(), C.byref(W.RECT(0, 0, 680, 400)), 4)
assert pane, "SDK viewer window creation failed"
send = user.SendMessageW
get = lambda n: user.GetDlgItem(pane, n)
base = 0x8000 + 0xf00
class Tracks(C.Structure):
    _fields_ = [(n, W.LONG) for n in ("count","active","request")] + [("ids", W.LONG * 32)]

class Session(C.Structure):
    _fields_ = [("surface", C.c_uint64), ("path", C.c_wchar * 32768)] + [
        (s, W.LONG) for s in "state position seconds duration seekTo pause volume mute frames lostFrames audioBuffers seekable".split()
    ] + [(s, W.LONG) for s in ("wheelSeconds", "repeatMode")] + [
        ("nextPath", C.c_wchar * 32768), ("ratePercent", W.LONG), ("appliedRate", W.LONG)
    ] + [(s, W.LONG) for s in "vlcVersion rawSeconds lastSeekSeconds seekCount step".split()] + [
        ("tracks", Tracks), ("subs", Tracks)] + [
        (s, W.LONG) for s in "displayAspect directInput abCommand abStart abEnd abLength abWraps autoMode needStandard primeStill".split()]

def wait(check, limit=8):
    end = time.monotonic() + limit
    while time.monotonic() < end:
        root.update()
        if check():
            return
        time.sleep(.012)
    raise RuntimeError("Timed out: " + str(check.__code__.co_firstlineno))

def load(path):
    value = C.create_unicode_buffer(str(path))
    assert send(pane, base + 2, 0, C.addressof(value))

def helper_names():
    query = ("Get-CimInstance Win32_Process -Filter \"Name='OpusVlcPlayer.exe' AND ParentProcessId="
             + str(os.getpid()) + "\" | ForEach-Object CommandLine")
    result = subprocess.check_output(["powershell.exe", "-NoProfile", "-Command", query],
                                     creationflags=subprocess.CREATE_NO_WINDOW)
    return re.findall(rb'Local\\OpusVlcViewer-\{[^}]+\}', result)

def session():
    # Let the plugin's debounce timer fire before querying Windows.
    wait(lambda: False if time.monotonic() < session.after else True)
    names = helper_names()
    assert len(names) == 1, f"expected exactly one helper, got {names}"
    mapping = mmap.mmap(-1, C.sizeof(Session), tagname=names[0].decode())
    return mapping, Session.from_buffer(mapping)

def start(path, expected_state=1):
    t = time.monotonic()
    load(path)
    session.after = t + .27
    mapping, s = session()
    assert s.path == str(path)
    wait(lambda: s.state in (expected_state, 4, 5))
    assert s.state == expected_state, f"playback failed, state {s.state}"
    if os.getenv("OPUS_VLC_INTERRUPT_TEST") or os.getenv("OPUS_VLC_RESIZE_TEST"):
        print(path.suffix, "GPU surface" if s.surface != get(0) else "Standard surface", flush=True)
    return mapping, s

def click(control):
    send(pane, 0x111, control, get(control))

def slide(control, value):
    slider = get(control)
    send(slider, 0x405, 1, value)  # TBM_SETPOS
    send(pane, 0x114, 8, slider)  # TB_ENDTRACK

def check_toolbar_width(width):
    user.MoveWindow.argtypes = [W.HWND, C.c_int, C.c_int, C.c_int, C.c_int, W.BOOL]
    user.GetWindowRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    assert user.MoveWindow(pane, 0, 0, width, 400, True)
    root.update()
    def rect(window):
        bounds = W.RECT()
        assert user.GetWindowRect(window, C.byref(bounds))
        return bounds
    pane_rect = rect(pane)
    play, mute, seek, volume, clock, replay, previous, next_file = [rect(get(i)) for i in range(101, 109)]
    stop = rect(get(110))
    speed, full = rect(get(112)), rect(get(113))
    end = rect(get(173))
    controls = (rect(get(174)), play, stop, mute, seek, volume, clock, end, replay, previous, next_file, speed, full)
    for i, control in enumerate(controls):
        assert pane_rect.left <= control.left < control.right <= pane_rect.right
        assert pane_rect.top <= control.top < control.bottom <= pane_rect.bottom
        for other in controls[:i]:
            assert (control.right <= other.left or control.left >= other.right or
                    control.bottom <= other.top or control.top >= other.bottom)
    assert clock.right <= seek.left and seek.right <= end.left and seek.bottom <= play.top
    assert play.right <= previous.left and previous.right <= stop.left and stop.right <= next_file.left
    assert next_file.right <= full.left and full.right <= replay.left and mute.right <= volume.left

def text_of(control):
    label = C.create_unicode_buffer(256)
    user.GetWindowTextW(control, label, len(label))
    return label.value

def check_renderers():
    # Exercise the actual saved menu and one-shot fallback in the isolated test hive.
    surface = get(0)
    initial, sw = start(video)
    wait(lambda: sw.frames > 0)
    assert sw.surface == surface and not sw.directInput
    send(pane, 0x111, 177, 0)
    session.after = time.monotonic() + .4
    accelerated, gpu = session()
    wait(lambda: gpu.frames > 0 and gpu.seekable)
    assert gpu.surface != surface and not gpu.autoMode
    slide(103, 350)
    wait(lambda: 340 <= gpu.position <= 450 and gpu.seekTo < 0)
    click(101)
    wait(lambda: gpu.state == 2)
    before = gpu.position
    gpu.needStandard = 1
    wait(lambda: send(surface, 0x8000+188, 0, 0) > 0)
    fallback, retry = session()
    wait(lambda: retry.state == 2 and abs(retry.position-before) < 25)
    assert retry.surface == surface
    retry.needStandard = 1
    wait(lambda: time.monotonic() > session.after + 1.5)
    assert retry.state == 2 and send(surface,0x8000+188,0,0)>0
    send(pane,0x111,176,0)
    session.after = time.monotonic() + .4
    automatic, auto = session()
    wait(lambda: auto.state == 2)
    assert auto.autoMode and auto.surface != surface
    send(pane,0x111,175,0)
    wait(lambda: send(surface,0x8000+188,0,0)>0)
    print("Standard, GPU, paused fallback near previous position, Automatic and return to Standard passed",flush=True)

def check_segment():
    button = get(174)
    for sample in (video, audio):
        mapping, s = start(sample)
        wait(lambda: user.IsWindowEnabled(button))
        assert s.abStart == s.abEnd == -1
        click(101)
        wait(lambda: s.state == 2)
        seek_gesture(.20)
        wait(lambda: abs(s.position-200)<10 and s.seekTo<0)
        click(174)
        wait(lambda: s.abStart >= 0 and text_of(button).startswith("A set"))
        assert abs(s.abStart - s.abLength*.2) < s.abLength*.01
        click(174)
        wait(lambda: not s.abCommand)
        assert s.abEnd == -1
        seek_gesture(.30)
        wait(lambda: abs(s.position-300)<10 and s.seekTo<0)
        click(174)
        wait(lambda: s.abEnd > s.abStart and "looping" in text_of(button))
        assert s.state == 2 and s.abWraps == 0
        initial = s.seekCount
        click(101)
        wait(lambda: s.abWraps >= 1 and s.state == 1)
        # Check the decoder clock, not just the helper's wrap counter.
        wait(lambda: s.rawSeconds*1000 < s.abEnd-500 and s.rawSeconds >= s.abStart//1000)
        wait(lambda: s.rawSeconds*1000 >= s.abStart+500)
        wait(lambda: s.abWraps >= 2)
        wait(lambda: s.rawSeconds*1000 < s.abEnd-500)
        assert s.seekCount == initial
        click(174)
        wait(lambda: s.abStart == s.abEnd == -1)
        wait(lambda: s.position>330)
        click(174)
        wait(lambda: s.abStart>=0)
        send(pane, 0x7b, button, 0)
        wait(lambda: s.abStart == -1)
        click(174)
        wait(lambda: s.abStart>=0)
        if sample == video:
            load(audio)
            assert not user.IsWindowEnabled(button) and text_of(button) == "A-B: set start"
        click(110)
        assert not user.IsWindowEnabled(button) and text_of(button) == "A-B: set start"
        print(sample.suffix, "A-B marks, real clock wraps, pause, clear and Stop passed", flush=True)

def check_repeat():
    def toggle(expected):
        send(get(106), 0xF5, 0, 0)
        assert text_of(get(106)) == expected
    def end_and_reopen(current, expected):
        seek_gesture(.97)
        wait(lambda: current.state == 3)
        wait(lambda: text_of(get(105)) == "Opening..." or not user.IsWindowEnabled(get(101)))
        session.after = time.monotonic() + .4
        mapping, reopened = session()
        wait(lambda: reopened.state == 1)
        assert Path(reopened.path) == expected and reopened.seconds < 4
        return mapping, reopened
    with tempfile.TemporaryDirectory() as folder:
        a, b = (Path(folder) / n for n in ("A.mp4", "B.mp4"))
        for dest in (a, b):
            shutil.copyfile(video, dest)
        (Path(folder) / "AA.txt").touch()
        mapping, current = start(a)
        toggle("Repeat folder")
        mapping, current = end_and_reopen(current, b)
        mapping, current = end_and_reopen(current, a)
        toggle("Repeat one")
        for _ in range(2):
            mapping, current = end_and_reopen(current, a)
        toggle("Repeat off")
        seek_gesture(.97)
        wait(lambda: current.state == 3 and text_of(get(105)) == "Finished")
        load(video)
    print("Repeat folder played A, B, A; Repeat one restarted A twice; Repeat off finished", flush=True)

def check_tooltips():
    user.FindWindowExW.argtypes = [W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR]
    user.FindWindowExW.restype = W.HWND
    user.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
    def count():
        tip, total, pid = None, 0, W.DWORD()
        while True:
            tip = user.FindWindowExW(None, tip, "tooltips_class32", None)
            if not tip:
                return total
            user.GetWindowThreadProcessId(tip, C.byref(pid))
            total += pid.value == os.getpid()
    initial = count()
    for _ in range(50):
        other = dll.DVP_CreateViewer(root.winfo_id(), C.byref(W.RECT(0, 0, 680, 400)), 4)
        assert other and count() == initial+1
        assert user.DestroyWindow(other)
    root.update()
    assert count() == initial, "Pane tooltip leaked under the same host window"
    print("50 pane lifetimes left no additional tooltip windows", flush=True)

def check_short_media():
    # A duration in the header doesn't prove that VLC played anything.
    with tempfile.TemporaryDirectory() as folder:
        clip = Path(folder) / "frame.mp4"
        tone = Path(folder) / "short.flac"
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                        "sine=frequency=220:sample_rate=44100", "-t", "0.04", str(tone)], check=True)
        load(tone)
        wait(lambda: text_of(get(105)) == "Finished")
        tone.unlink()
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                        "testsrc2=size=320x180:rate=25", "-frames:v", "1", "-an", "-c:v",
                        "mpeg4", "-movflags", "+faststart", str(clip)], check=True)
        load(clip)
        wait(lambda: text_of(get(105)) == "Finished")
        data = clip.read_bytes()
        assert data.index(b"moov") < data.index(b"mdat")
        damaged = Path(folder) / "header.mp4"
        damaged.write_bytes(data[:data.index(b"mdat")+4])
        clip.unlink()
        for mode in ("Repeat folder", "Repeat one"):
            click(106)
            assert text_of(get(106)) == mode
            load(damaged)
            wait(lambda: text_of(get(105)) == "VLC could not play this file")
            assert not helper_names()
        click(106)
        assert text_of(get(106)) == "Repeat off"
    print("40 ms FLAC and one-frame video finished, header-only MP4 stopped in both repeat modes", flush=True)

def check_asx():
    with tempfile.TemporaryDirectory() as folder:
        shutil.copyfile(video, Path(folder) / "one.mp4")
        child = Path(folder) / "media"
        child.mkdir()
        shutil.copyfile(video, child / "one.mp4")
        playlist = child / "test.asx"
        entry = '<entry><ref href="./one.mp4"/></entry>'
        for xml in ("<other>"+entry+"</other>", "<asx>"+entry,
                    '<asx><entry></entry><ref href="one.mp4"/></asx>',
                    '<asx><entry><ref href="test.asx"/></entry></asx>',
                    '<asx><entry><ref href="../one.mp4"/></entry></asx>',
                    '<asx><entry><ref href=".. /one.mp4"/></entry></asx>'):
            playlist.write_text(xml, encoding="utf-8")
            load(playlist)
            wait(lambda: text_of(get(105)) == "VLC could not play this file")
        playlist.write_text("<asx>"+entry+entry+"</asx>", encoding="utf-8")
        mapping, current = start(playlist)
        wait(lambda: current.frames >= 5)
        seek_gesture(.95)
        wait(lambda: current.position > 800)
        wait(lambda: current.state == 1 and current.position < 200 and current.frames >= 3)
        click(110)
        assert not helper_names()
    print("Malformed ASX rejected and both valid local entries played", flush=True)

def check_navigation():
    # Act as the Opus parent. A real button click must request the host's file action.
    class Header(C.Structure):
        _fields_ = [("sender", W.HWND), ("action", C.c_size_t), ("code", W.UINT)]
    callback_type = C.WINFUNCTYPE(W.LPARAM, W.HWND, W.UINT, W.WPARAM, W.LPARAM, C.c_size_t, C.c_size_t)
    controls = C.WinDLL("comctl32")
    controls.SetWindowSubclass.argtypes = [W.HWND, callback_type, C.c_size_t, C.c_size_t]
    controls.RemoveWindowSubclass.argtypes = [W.HWND, callback_type, C.c_size_t]
    controls.DefSubclassProc.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
    controls.DefSubclassProc.restype = W.LPARAM
    received = []
    @callback_type
    def host(hwnd, msg, wp, lp, subclass_id, data):
        if msg == 0x4E and lp:  # WM_NOTIFY
            note = Header.from_address(lp)
            if note.code == W.UINT(-2024).value:  # DVPN_BUTTONACTION
                received.append((note.sender, wp, note.action))
                return 0
        return controls.DefSubclassProc(hwnd, msg, wp, lp)
    parent = root.winfo_id()
    assert controls.SetWindowSubclass(parent, host, 1, 0)
    try:
        for button in (108, 107):
            send(get(button), 0xF5, 0, 0)  # BM_CLICK
        assert received == [(pane, 1, 1), (pane, 0, 0)], received
    finally:
        controls.RemoveWindowSubclass(parent, host, 1)

def seek_bounds(bar):
    rect = W.RECT()
    user.GetClientRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    user.GetDpiForWindow.argtypes = [W.HWND]
    assert user.GetClientRect(bar, C.byref(rect))
    radius = min(rect.right//2, (6*user.GetDpiForWindow(bar)+48)//96)
    return radius, rect.right-radius


def seek_gesture(fraction, drag_to=None, paused_session=None):
    bar = get(103)
    bounds = W.RECT()
    user.GetClientRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    assert user.GetClientRect(bar, C.byref(bounds))
    left, right = seek_bounds(bar)
    def point(f):
        x = left + f * (right-left)
        return (bounds.bottom // 2 << 16) | round(x)
    send(bar, 0x201, 1, point(fraction))  # WM_LBUTTONDOWN
    if paused_session is not None:
        # Hold across several helper polls. The old handler already sought on
        # mouse-down, then repeated the seek on release.
        before = paused_session.position
        until = time.monotonic() + .18
        wait(lambda: time.monotonic() >= until)
        assert abs(paused_session.position - before) < 10 and paused_session.seekTo == -1
    if drag_to is not None:
        send(bar, 0x200, 1, point(drag_to))  # WM_MOUSEMOVE
    send(bar, 0x202, 0, point(fraction if drag_to is None else drag_to))

def picture_click(s):
    point = (16 << 16) | 16
    send(s.surface, 0x201, 1, point)
    send(s.surface, 0x202, 0, point)

def check_spectrum():
    # Render the actual viewer into a memory bitmap, even when its window is covered.
    gdi = C.WinDLL("gdi32")
    for fn, args, result in (
        (user.GetDC, [W.HWND], W.HDC), (user.ReleaseDC, [W.HWND, W.HDC], C.c_int),
        (gdi.CreateCompatibleDC, [W.HDC], W.HDC),
        (gdi.CreateCompatibleBitmap, [W.HDC, C.c_int, C.c_int], W.HANDLE),
        (gdi.SelectObject, [W.HDC, W.HANDLE], W.HANDLE),
        (gdi.GetPixel, [W.HDC, C.c_int, C.c_int], W.DWORD),
        (gdi.DeleteObject, [W.HANDLE], W.BOOL), (gdi.DeleteDC, [W.HDC], W.BOOL)):
        fn.argtypes, fn.restype = args, result
    def sample(surface):
        size = W.RECT()
        assert user.GetClientRect(surface, C.byref(size))
        dc = user.GetDC(surface)
        mem = gdi.CreateCompatibleDC(dc)
        bitmap = gdi.CreateCompatibleBitmap(dc, size.right, size.bottom)
        old = gdi.SelectObject(mem, bitmap)
        try:
            send(surface, 0x318, mem, 4)  # WM_PRINTCLIENT, PRF_CLIENT
            count = weighted = 0
            for x in range(0, size.right, 2):
                for y in range(0, size.bottom, 4):
                    rgb = gdi.GetPixel(mem, x, y)
                    if max(rgb & 255, rgb >> 8 & 255, rgb >> 16 & 255) > 50:
                        count += 1
                        weighted += x
            return count, weighted/max(count, 1)
        finally:
            gdi.SelectObject(mem, old)
            gdi.DeleteObject(bitmap)
            gdi.DeleteDC(mem)
            user.ReleaseDC(surface, dc)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "spectrum.wav"
        with wave.open(str(path), "wb") as wav:
            wav.setparams((1, 2, 44100, 0, "NONE", ""))
            for hz in (180, 2300, 0):
                tone = b"".join(struct.pack("<h", round(24000*math.sin(2*math.pi*hz*i/44100))) for i in range(44100))
                wav.writeframes(tone*4)
        mapping, s = start(path)
        picture_click(s)
        wait(lambda: s.state == 2)
        picture_click(s)
        wait(lambda: s.state == 1)
        readings = []
        for second in (2, 6, 10):
            wait(lambda: s.seconds >= second)
            readings.append(sample(s.surface))
        low, high, quiet = readings
        assert low[0] and high[0] and high[1] > low[1]+15 and quiet[0] < high[0]*0.5, readings
        assert s.audioBuffers > 0
        send(pane, 0x111, 110, 0)
        wait(lambda: not helper_names())
    print("Audio surface click paused and resumed; painted bars moved from bass to treble and fell in silence", flush=True)

def check_rc_controls(s):
    # Exercise native controls on a live VLC session, including focus outside the pane.
    speed, fullscreen_button, clock, seek = [get(i) for i in (112, 113, 105, 103)]
    user.SetFocus.argtypes = [W.HWND]
    user.GetParent.argtypes = [W.HWND]
    user.GetParent.restype = W.HWND
    user.GetWindowRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    user.FindWindowExW.argtypes = [W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR]
    user.FindWindowExW.restype = W.HWND
    assert speed and fullscreen_button and s.state == 2
    user.SetFocus(root.winfo_id())
    send(pane, 0x100, ord("M"), 0)
    assert not s.mute
    # A focused native control must receive its own keys, even when the host
    # checks viewer accelerators before dispatching the message.
    for control, vk in ((get(102), 0x20), (get(104), 0x27)):
        user.SetFocus(control)
        send(control, 0x100, vk, 0)
        send(control, 0x101, vk, 1 << 30)
    assert s.mute and s.volume == 1 and s.state == 2 and not s.wheelSeconds
    slide(104, 0)
    click(102)
    user.SetFocus(s.surface)
    def key(vk):
        send(s.surface, 0x100, vk, 0)
        send(s.surface, 0x101, vk, 1 << 30)
    key(ord("M"))
    assert s.mute
    key(ord("M"))
    initial_seconds = s.seconds
    key(0x27)
    wait(lambda: s.seconds == initial_seconds + 5)
    key(0x25)
    wait(lambda: s.seconds == initial_seconds)
    seek_gesture(.25)
    wait(lambda: 240 <= s.position <= 260)
    paused_pos = s.position
    assert text_of(get(173)).startswith("-") and not text_of(clock).startswith("-")
    send(clock, 0x201, 1, 0)
    send(clock, 0x202, 0, 0)
    wait(lambda: not text_of(get(173)).startswith("-"))
    send(pane, 0x111, 173, get(173))
    wait(lambda: text_of(get(173)).startswith("-") and not text_of(clock).startswith("-"))
    left, right = seek_bounds(seek)
    x = (left + right)//2
    send(seek, 0x200, 0, (12 << 16) | x)
    tip = user.FindWindowExW(None, None, "tooltips_class32", None)
    # The middle pixel can be just before halfway on an odd-width track.
    pos = (1000*(x-left) + (right-left)//2)//(right-left)
    seconds = s.abLength*pos//1_000_000
    expected = f"{seconds//60}:{seconds%60:02}"
    user.IsWindowVisible.argtypes = [W.HWND]
    while tip and not (user.IsWindowVisible(tip) and text_of(tip) == expected):
        tip = user.FindWindowExW(None, tip, "tooltips_class32", None)
    assert tip, f"seek hover did not show {expected}"
    send(seek, 0x2a3, 0, 0)
    assert not user.IsWindowVisible(tip) and s.position == paused_pos
    for i, rate in enumerate((50, 75, 100, 125, 150, 200)):
        send(pane, 0x111, 114+i, 0)
        wait(lambda: s.appliedRate == rate)
        assert text_of(speed) == f"{rate/100:g}\u00d7", "bad playback speed label"
    send(fullscreen_button, 0xf5, 0, 0)
    full = user.GetParent(s.surface)
    assert full != pane and full == user.GetParent(fullscreen_button)
    rect = W.RECT()
    assert user.GetWindowRect(full, C.byref(rect))
    class Monitor(C.Structure):
        _fields_ = [("size", W.DWORD), ("bounds", W.RECT), ("work", W.RECT), ("flags", W.DWORD)]
    user.MonitorFromWindow.argtypes = [W.HWND, W.DWORD]
    user.MonitorFromWindow.restype = W.HANDLE
    mon = Monitor()
    mon.size = C.sizeof(mon)
    assert user.GetMonitorInfoW(W.HANDLE(user.MonitorFromWindow(pane, 2)), C.byref(mon))
    assert bytes(mon.bounds) == bytes(rect)
    assert abs(s.position-paused_pos) <= 5 and s.state == 2, (s.position, paused_pos, s.state)
    key(0x1b)
    assert user.GetParent(s.surface) == pane and abs(s.position-paused_pos) <= 5
    key(0x20)
    wait(lambda: s.state == 1)
    key(ord("F"))
    assert user.GetParent(s.surface) != pane
    # Let VLC resync after the paused seek before measuring its steady playback rate.
    wait(lambda: s.position > paused_pos+100, limit=3)
    initial, started = s.position, time.monotonic()
    # Compare two VLC clock updates. A fixed sampling deadline can fall just
    # before the next update and mismeasure fast playback on short clips.
    wait(lambda: (s.position-initial)*s.duration >= 3600, limit=3)
    measured = (s.position-initial)*s.duration/(1000*(time.monotonic()-started))
    assert 1.55 < measured < 2.45, (measured, initial, s.position, s.duration, s.state)
    print(f"Fullscreen playback measured {measured:.2f}x", flush=True)
    send(fullscreen_button, 0xf5, 0, 0)
    assert user.GetParent(s.surface) == pane and s.state == 1
    send(speed, 0xf5, 0, 0)
    wait(lambda: s.appliedRate == 100)
    user.SetFocus(s.surface)
    key(0x20)
    wait(lambda: s.state == 2)
    print("Focus-scoped keys, hover time, elapsed/remaining, six rates, 2x clock and same-session fullscreen passed", flush=True)

def check_wheel(s):
    assert send(pane, base + 7, 0, 0) & (1 << 10)
    point = W.POINT(10, 10)
    user.ClientToScreen.argtypes = [W.HWND, C.POINTER(W.POINT)]
    assert user.ClientToScreen(pane, C.byref(point))
    def wheel(delta, x=point.x):
        send(pane, base + 22, (delta & 0xffff) << 16, (x & 0xffff) | ((point.y & 0xffff) << 16))
    seek_gesture(.10)
    wait(lambda: s.state == 2 and 80 <= s.position <= 120)
    origin = s.position * s.duration / 1000
    wheel(120, point.x - 100)
    wheel(60)
    settle = time.monotonic() + .25
    wait(lambda: time.monotonic() >= settle)
    assert abs(s.position * s.duration / 1000 - origin) < .2
    wheel(60)
    wheel(120)
    wait(lambda: abs(s.position * s.duration / 1000 - origin - 10) < .3 and s.state == 2)
    wheel(-120)
    wait(lambda: abs(s.position * s.duration / 1000 - origin - 5) < .3)
    wheel(-1200)
    wait(lambda: s.position < 10 and s.state == 2)
    click(101)
    wait(lambda: s.state == 1)
    wheel(120)
    wait(lambda: 4 <= s.seconds <= 7 and s.state == 1)
    click(101)
    wait(lambda: s.state == 2)
    print("Wheel seek passed while playing and paused, including bursts, partial notches, start clamp and outside-pane input", flush=True)

def check_caption_pixels(s):
    # Use a black video with frequent white cues. A selected VLC track alone
    # does not prove that the overlay reached the shared preview.
    with mmap.mmap(-1,32+3*(32+960*544*4),tagname=helper_names()[0].decode()+"-frames",
                   access=mmap.ACCESS_READ) as pictures:
        def bright():
            slot=struct.unpack_from("<i",pictures)[0]-1
            assert 0<=slot<3
            start=32+slot*(32+960*544*4)
            _,width,height,pitch=struct.unpack_from("<IIII",pictures,start)
            return sum(x>160 for row in range(height)
                       for x in pictures[start+32+row*pitch:start+32+row*pitch+4*width:4])
        send(pane,0x111,233,0)
        wait(lambda: s.subs.active==s.subs.ids[1] and bright()>25,5)
        send(pane,0x111,232,0)
        wait(lambda: s.subs.active==-1 and bright()==0,3)
        time.sleep(.4)
        assert bright()==0
        print("Subtitle text appeared on the black preview and cleared",flush=True)

def check_exit():
    # Use only the disposable helper fixture. Never stop a running user process.
    fixture=ROOT/"build/reports/exit.exe"
    helper=binary_dir/"OpusVlcPlayer.exe"
    assert helper.samefile(fixture) or helper.read_bytes()==fixture.read_bytes()
    load(video)
    wait(lambda:text_of(get(101))=="Retry" and user.IsWindowEnabled(get(101)))
    assert "unexpectedly" in text_of(get(105)) and not helper_names()
    print("Unexpected helper exit offered manual Retry without a popup",flush=True)
    # The test runner replaces the fixture inside its own temporary folder.
    assert (binary_dir/"fixture-only").is_file() and binary_dir.parent==Path(tempfile.gettempdir())
    (binary_dir/"real.exe").replace(helper)
    click(101)
    session.after=time.monotonic()+.3
    m,s=session()
    wait(lambda:s.state==1 and s.frames>0 and text_of(get(101))=="Pause")
    assert "unexpectedly" not in text_of(get(105))
    click(110)
    wait(lambda:text_of(get(105))=="Stopped")
    assert text_of(get(101))=="Play" and not helper_names()
    print("Retry launched the real packaged helper, decoded video and cleared the warning. Stop stayed quiet.",flush=True)

def check_tracks(clip):
    # Optional generated MKV with two audio tracks and one subtitle stream.
    import threading
    scratch=copy_sample(9,Path(clip))
    sidecar=Path(clip).with_suffix(".srt")
    if sidecar.is_file():
        shutil.copyfile(sidecar,scratch.with_suffix(".srt"))
    m, s = start(scratch)
    wait(lambda: s.tracks.count >= 2 and s.subs.count >= 2 and s.frames > 0)
    print("Track counts",s.tracks.count,s.subs.count,flush=True)
    if os.getenv("OPUS_VLC_BLACK_VIDEO"):
        check_caption_pixels(s)
        return
    target = int(s.tracks.active == s.tracks.ids[0])
    send(pane,0x111,200+target,0)
    wait(lambda: s.tracks.active == s.tracks.ids[target])
    send(pane,0x111,233,0)
    wait(lambda: s.subs.active == s.subs.ids[1])
    send(pane,0x111,232,0)
    wait(lambda: s.subs.active == -1)
    send(pane,0x111,171,0)
    wait(lambda: s.state == 2 and s.step == 0)
    # libVLC pauses its aggregate statistics during single-frame stepping.
    # Inspect the shared preview itself, after allowing the pause to settle.
    pictures = mmap.mmap(-1,32+3*(32+960*544*4),tagname=helper_names()[0].decode()+"-frames",access=mmap.ACCESS_READ)
    def frame():
        index = struct.unpack_from("<i",pictures)[0]-1
        assert 0 <= index < 3
        offset=32+index*(32+960*544*4)
        _,w,h,pitch=struct.unpack_from("<IIII",pictures,offset)
        return hash(pictures[offset+32:offset+32+h*pitch])
    time.sleep(.28)
    before=frame()
    send(pane,0x111,171,0)
    wait(lambda: frame()!=before and s.state == 2,2)
    pictures.close()
    seek_gesture(.5)
    wait(lambda: s.seekCount == 1)
    print("After paused seek",s.seekCount,s.duration,s.seconds,s.rawSeconds,s.lastSeekSeconds,flush=True)
    click(101)
    wait(lambda: s.state == 1 and 5 <= s.rawSeconds <= 7,3)
    assert 5 <= s.lastSeekSeconds <= 7
    snapshot = []
    user.FindWindowW.argtypes = [W.LPCWSTR,W.LPCWSTR]
    user.FindWindowW.restype = W.HWND
    user.PostMessageW.argtypes = [W.HWND,W.UINT,W.WPARAM,W.LPARAM]
    def inspect():
        for _ in range(160):
            dialog = user.FindWindowW("#32770","VLC Media Viewer diagnostics")
            if dialog:
                buf = C.create_unicode_buffer(2048)
                send(user.GetDlgItem(dialog,301),13,len(buf),C.addressof(buf))
                snapshot.append(buf.value)
                user.PostMessageW(dialog,0x10,0,0)
                return
            time.sleep(.025)
    reader = threading.Thread(target=inspect)
    reader.start()
    send(pane,0x111,170,0)
    reader.join()
    assert snapshot and "VLC Media Viewer 1.0.2 Dev 3 x64" in snapshot[0] and "VLC 3." in snapshot[0] and "Seek requests 1" in snapshot[0]
    assert "Bar presses " in snapshot[0] and "Volume releases " in snapshot[0]
    assert Path(clip).stem not in snapshot[0] and "\\" not in snapshot[0] and "@" not in snapshot[0]
    print(snapshot[0],flush=True)
    print("Audio switch, subtitle on/off, frame step and diagnostics passed",flush=True)

def hit_details(hit, bar):
    # Report only window classes, geometry and ownership. No titles or paths.
    def describe(w):
        name, r, pid = C.create_unicode_buffer(128), W.RECT(), W.DWORD()
        user.GetClassNameW(W.HWND(w), name, len(name))
        user.GetWindowRect(W.HWND(w), C.byref(r))
        user.GetWindowThreadProcessId(W.HWND(w), C.byref(pid))
        return name.value, (r.left, r.top, r.right, r.bottom), pid.value == os.getpid()
    return describe(hit), describe(bar), describe(pane), describe(root.winfo_id())


def check_hover_hit(bar, point, gesture, session):
    # Use only on an isolated test desktop. Direct SendMessage clicks alone
    # bypass Windows hit testing and miss a tooltip covering the seek bar.
    user.FindWindowExW.argtypes = [W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR]
    user.FindWindowExW.restype = W.HWND
    user.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
    user.WindowFromPoint.argtypes = [W.POINT]
    user.WindowFromPoint.restype = W.HWND
    user.GetWindowRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    user.IsWindowVisible.argtypes = [W.HWND]
    rect, bounds = W.RECT(), W.RECT()
    assert user.GetWindowRect(bar, C.byref(bounds))
    cursor = W.POINT(bounds.left + (point & 65535), bounds.top + (point >> 16))
    hit = user.WindowFromPoint(cursor)
    if hit != bar:
        raise AssertionError(("seek hit test blocked", hit_details(hit, bar), cursor.x, cursor.y))
    send(bar, 0x200, 0, point)
    tip, pid = None, W.DWORD()
    while True:
        tip = user.FindWindowExW(None, tip, "tooltips_class32", None)
        assert tip, "missing tracked tooltip"
        user.GetWindowThreadProcessId(tip, C.byref(pid))
        if pid.value == os.getpid() and user.IsWindowVisible(tip):
            break
    send(bar, 0x2a3, 0, 0)
    gdi = C.WinDLL("gdi32")
    gdi.CreateFontW.restype = W.HANDLE
    font = gdi.CreateFontW(-44, 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 0, 0, "Segoe UI")
    assert font
    old = send(tip, 0x31, 0, 0)
    try:
        send(tip, 0x30, font, 1)
        for _ in range(8):
            send(bar, 0x200, 0, point)
            assert user.IsWindowVisible(tip) and user.GetWindowRect(tip, C.byref(rect))
            assert rect.bottom - rect.top > 28, "enlarged tooltip was not exercised"
            assert user.WindowFromPoint(cursor) == bar, "timestamp stole the click"
            assert rect.bottom <= bounds.top or rect.top >= bounds.bottom, "overlaps seek bar"
        label = text_of(tip)
        gesture(point & 65535, point & 65535)
        target = session.lastSeekSeconds
        assert label == f"{target//60}:{target%60:02}", (label, target, session.abLength)
        send(pane, 0x113, 2, 0)
        elapsed = text_of(get(105)).split()[0]
        assert elapsed == f"{target//60:02}:{target%60:02}", (label, elapsed, target)
        # A timestamp still visible after release must stay transparent to clicks.
        assert user.WindowFromPoint(cursor) == bar
        assert send(tip, 0x84, 0, ((cursor.y & 65535) << 16) | (cursor.x & 65535)) == -1
        gesture((point & 65535)+1, (point & 65535)+1)
        send(bar, 0x2a3, 0, 0)  # A normal hover ends when the pointer leaves.
        wait(lambda: not user.IsWindowVisible(tip), 1)
    finally:
        send(bar, 0x2a3, 0, 0)
        send(tip, 0x30, old, 1)
        gdi.DeleteObject(W.HANDLE(font))

def check_volume(path, mode):
    # Only touch the process-local test hive. Never raise actual output.
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\OpusVlcViewer", 0, winreg.KEY_SET_VALUE) as prefs:
        for key, value in (("Wheel", 2), ("AutoMute", 1), ("Volume", 60)):
            winreg.SetValueEx(prefs, key, 0, winreg.REG_DWORD, value)
    mapping, s = start(path)
    bar = get(104)
    user.GetCapture.restype = W.HWND
    user.GetClientRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    user.ClientToScreen.argtypes = [W.HWND, C.POINTER(W.POINT)]
    user.GetUpdateRect.argtypes = [W.HWND, C.POINTER(W.RECT), W.BOOL]
    user.UpdateWindow.argtypes = [W.HWND]
    user.SetFocus.argtypes = [W.HWND]
    assert s.mute == 1 and s.volume == 60
    for width in (680, 220):
        check_toolbar_width(width)
        rect = W.RECT()
        assert user.GetClientRect(bar, C.byref(rect))
        def pos(percent):
            return ((rect.bottom // 2) << 16) | round((rect.right-1)*percent/100)
        def verify(target):
            actual = send(bar, 0x400, 0, 0)
            assert abs(target-actual) <= 1 and s.volume == actual and s.mute == 1, (target,actual,s.volume)
        if mode == "volumewheel":
            pt = W.POINT(10,10)
            assert user.ClientToScreen(pane,C.byref(pt))
            user.SetFocus(s.surface)
            for delta, target in ((-360,45), (360,60)):
                user.UpdateWindow(bar)
                send(pane,base+22,(delta & 65535)<<16,(pt.x&65535)|((pt.y&65535)<<16))
                verify(target)
                dirty = W.RECT()
                assert user.GetUpdateRect(bar,C.byref(dirty),False), "no full meter redraw queued"
                assert (dirty.left,dirty.top,dirty.right,dirty.bottom)==(0,0,rect.right,rect.bottom)
            print(width,"wheel 60 to 45 to 60 covered the whole meter without hovering",flush=True)
        else:
            user.SetFocus(s.surface)
            for n, target in enumerate((82, 13, 48, 100, 0)):
                send(bar,0x203 if n==2 else 0x201,1,pos(target))
                assert user.GetCapture()==bar
                send(bar,0x202,0,pos(target))
                assert user.GetCapture()!=bar
                verify(target)
            send(bar,0x201,1,pos(25))
            send(bar,0x200,1,pos(70))
            verify(70)
            send(bar,0x202,0,pos(35))
            verify(35)
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER,r"Software\OpusVlcViewer") as prefs:
                assert winreg.QueryValueEx(prefs,"Volume")[0] == s.volume
            send(bar,0x201,1,pos(88))
            send(bar,0x1f,0,0)
            send(bar,0x202,0,pos(60))
            assert user.GetCapture()!=bar
            verify(35)
            send(bar,0x201,1,pos(20))
            user.ReleaseCapture()
            send(bar,0x202,0,pos(85))
            verify(35)
            print(width,"volume clicks, double-click, drag, cancellation and capture loss passed",flush=True)

def check_seek_paint(path):
    # Sample the actual track after pending paint messages. WM_PRINTCLIENT or
    # invalidating the whole control here would hide a stale partial repaint.
    mapping, s = start(path)
    bar = get(103)
    wait(lambda: s.seekable and s.duration >= 10 and user.IsWindowEnabled(bar))
    user.GetDC.argtypes = [W.HWND]
    user.GetDC.restype = W.HDC
    user.ReleaseDC.argtypes = [W.HWND, W.HDC]
    user.GetClientRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    gdi = C.WinDLL("gdi32")
    gdi.GetPixel.argtypes = [W.HDC, C.c_int, C.c_int]
    gdi.GetPixel.restype = W.DWORD
    def check():
        root.update()
        bounds = W.RECT()
        assert user.GetClientRect(bar, C.byref(bounds))
        # Use the logical position, independent of any cached native thumb pixels.
        pos = send(bar, 0x400, 0, 0)
        center = left + round((right-left)*pos/1000)
        dc = user.GetDC(bar)
        assert dc
        try:
            knob = gdi.GetPixel(dc, center, bounds.bottom//2)
            assert knob == 0xf6f3ef, (path.suffix, width, step, center, pos, hex(knob))
            for x in range(8, bounds.right-8, 4):
                if abs(x-center) <= max(12, bounds.bottom//2):
                    continue
                color = gdi.GetPixel(dc, x, bounds.bottom//2)
                expected = 0xe0a44f if x < center else 0x55504d
                assert color == expected, (path.suffix, width, s.state, step, center, x, hex(color), hex(expected))
        finally:
            user.ReleaseDC(bar, dc)
    if os.getenv("OPUS_VLC_RESIZE_TEST"):
        user.WindowFromPoint.argtypes = [W.POINT]
        user.WindowFromPoint.restype = W.HWND
        user.GetWindowRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
        click(101)
        wait(lambda: s.state==2)
        before = s.seekCount
        for step, width in enumerate((220, 680, 266, 680)*20):
            check_toolbar_width(width)
            left, right = seek_bounds(bar)
            rect = W.RECT()
            assert user.GetWindowRect(bar, C.byref(rect))
            for x in (left, right, (left+right)//2):
                point = (12<<16) | x
                send(bar, 0x200, 0, point)
                hit = user.WindowFromPoint(W.POINT(rect.left+x, rect.top+12))
                assert hit == bar, (path.suffix, step, width, x, hit_details(hit,bar))
                send(bar, 0x201, 1, point)
                check()
                if x in (left,right):
                    dc = user.GetDC(bar)
                    try:
                        inside = 1 if x == left else left+right-2
                        color = gdi.GetPixel(dc, inside, (rect.bottom-rect.top)//2)
                        assert color == 0xf6f3ef, (path.suffix, step, width, x, hex(color), hit_details(hit,bar))
                    finally:
                        user.ReleaseDC(bar,dc)
                send(bar, 0x1f, 0, 0)
        assert before == s.seekCount
        print(path.suffix, "80 resizes and 240 seek hit, paint and cancellation checks passed", flush=True)
        return
    for paused in (True, False):
        click(101)
        wait(lambda: s.state == (2 if paused else 1))
        for width in (680, 266, 220):
            check_toolbar_width(width)
            left, right = seek_bounds(bar)
            step = 0
            for x, edge in ((left, 0), (right, left+right-1)):
                send(bar, 0x201, 1, (12 << 16) | x)
                check()
                rect = W.RECT()
                assert user.GetClientRect(bar, C.byref(rect))
                dc = user.GetDC(bar)
                try:
                    # The outermost pixel can be XORed by the native focus rectangle.
                    inside = 1 if edge == 0 else edge-1
                    assert gdi.GetPixel(dc, inside, rect.bottom//2) == 0xf6f3ef, (
                        width, x, edge, root.winfo_width(), root.winfo_height(),
                        [hex(gdi.GetPixel(dc, abs(edge-i), rect.bottom//2)) for i in range(7)])
                finally:
                    user.ReleaseDC(bar, dc)
                send(bar, 0x1f, 0, 0)
            for step, pct in enumerate((20, 80, 15, 70, 25, 60), 1):
                pt = (12 << 16) | (left + (right-left)*pct//100)
                before = s.seekCount
                # A real click enters the track and can paint before release.
                send(bar, 0x200, 0, pt)
                root.update()
                send(bar, 0x201, 1, pt)
                check()
                send(bar, 0x202, 0, pt)
                check()
                wait(lambda: s.seekTo == -1 and s.seekCount > before, 2)
                assert s.seekCount == before+1
                check()
            # Grab the knob, reverse direction twice and verify the actual pixels
            # while held. Only release should send a new request to the helper.
            before = s.seekCount
            start_x = left + round((right-left)*send(bar, 0x400, 0, 0)/1000)
            send(bar, 0x201, 1, (12 << 16) | start_x)
            for pct in (24, 82, 37):
                x = left + (right-left)*pct//100
                send(bar, 0x200, 1, (12 << 16) | x)
                check()
                pos = send(bar, 0x400, 0, 0)
                assert abs(left + round((right-left)*pos/1000) - x) <= 1
                assert s.seekCount == before
            send(bar, 0x202, 0, (12 << 16) | x)
            wait(lambda: s.seekTo == -1 and s.seekCount > before, 2)
            assert s.seekCount == before+1
            check()
            print(path.suffix, width, "paused" if paused else "playing", "seek fill and drag passed", flush=True)


def check_seek_interruptions(path):
    mapping, s = start(path)
    bar = get(103)
    user.GetCapture.restype = W.HWND
    wait(lambda: user.IsWindowEnabled(bar) and s.seekable)
    click(101)
    wait(lambda: s.state == 2)
    failures = []
    for width in (680, 220):
        check_toolbar_width(width)
        left, right = seek_bounds(bar)
        def pt(pct):
            return (12 << 16) | (left + (right-left)*pct//100)
        def thumb():
            return send(bar, 0x400, 0, 0)
        for action in ("cancel", "stolen", "missed up", "escape", "focus", "disabled", "hidden"):
            send(pane, 0x113, 2, 0)
            initial, count = thumb(), s.seekCount
            send(bar, 0x201, 1, pt(80))
            assert user.GetCapture() == bar
            send(bar, 0x200, 1, pt(60))
            send(pane, 0x113, 2, 0)  # A playback tick must not move the drag preview.
            assert abs(thumb()-600) < 12
            if action == "cancel":
                send(bar, 0x1f, 0, 0)
            elif action == "stolen":
                user.SetCapture(W.HWND(get(101)))
            elif action == "missed up":
                send(bar, 0x200, 0, pt(30))
            elif action == "escape":
                send(bar, 0x100, 0x1b, 0)
                send(bar, 0x101, 0x1b, 1 << 30)
            elif action == "focus":
                user.SetFocus(W.HWND(get(101)))
            elif action == "disabled":
                user.EnableWindow(W.HWND(bar), False)
                user.EnableWindow(W.HWND(bar), True)
            else:
                user.ShowWindow(W.HWND(bar), 0)
                user.ShowWindow(W.HWND(bar), 5)
            captured = user.GetCapture()
            if captured == bar or thumb() != initial:
                failures.append((width, action, "held" if captured == bar else "released", initial, thumb()))
            if action == "stolen":
                assert captured == get(101), "viewer stole back capture"
            if captured:
                user.ReleaseCapture()
            send(bar, 0x202, 0, pt(30))
            assert s.seekTo == -1 and s.seekCount == count
            # The next gesture must work without a click to reset the control.
            send(bar, 0x201, 1, pt(25))
            send(bar, 0x202, 0, pt(25))
            wait(lambda: s.seekTo == -1 and s.seekCount > count, 2)
            assert s.seekCount == count+1 and abs(s.position-250) < 12
    # Changing the file with a drag held must not carry the old target over.
    send(bar, 0x201, 1, pt(70))
    assert user.GetCapture() == bar
    load(audio if path == video else video)
    send(bar, 0x202, 0, pt(70))
    assert user.GetCapture() != bar and thumb() == 0 and not user.IsWindowEnabled(bar)
    print(path.suffix, "interrupted gestures and next-click checks", failures or "passed", flush=True)
    assert not failures, failures


def check_seek_releases(path):
    # Use the actual Windows trackbar and the player in the SDK host.
    mapping, s = start(path)
    bar = get(103)
    wait(lambda: s.seekable and s.duration >= 10 and user.IsWindowEnabled(bar))
    user.GetCapture.restype = W.HWND
    click(101)
    wait(lambda: s.state == 2)
    for width in (220, 680):
        check_toolbar_width(width)
        left, right = seek_bounds(bar)
        mid = (left+right)//2
        def point(x):
            return (12 << 16) | (x & 0xffff)
        def gesture(down, up, message=0x201):
            before = s.seekCount
            send(bar, message, 1, point(down))
            assert user.GetCapture() == bar
            # The release itself may be the only update at the final location.
            send(bar, 0x202, 0, point(up))
            assert user.GetCapture() != bar
            expected = round(1000*(min(right,max(left,up))-left)/(right-left))
            # Force the race with the helper's next 50 ms poll.
            send(pane, 0x113, 2, 0)
            assert abs(send(bar, 0x400, 0, 0)-expected) <= 1, (width, expected, s.position)
            wait(lambda: s.seekTo == -1 and s.seekCount > before, 2)
            assert s.seekCount == before+1 and abs(s.position-expected) <= 2
        if os.getenv("OPUS_VLC_HOVER_TEST"):
            check_hover_hit(bar, point(mid), gesture, s)
            # Keep the timestamp through capture and even a trip outside.
            user.FindWindowExW.restype = W.HWND
            initial = s.seekCount
            for cancel in (0x1f, None):
                send(bar, 0x201, 1, point(mid))
                assert user.GetCapture() == bar
                tip = None
                while True:
                    tip = user.FindWindowExW(None, tip, "tooltips_class32", None)
                    assert tip, "missing timestamp on press"
                    if user.IsWindowVisible(tip) and text_of(tip):
                        break
                for x in (left, right, -30, right+40, mid):
                    send(bar, 0x200, 1, point(x))
                    if x < left or x > right:
                        send(bar, 0x2a3, 0, 0)
                    pos = send(bar, 0x400, 0, 0)
                    seconds = min(s.abLength-1, s.abLength*pos//1000)//1000
                    assert user.IsWindowVisible(tip) and text_of(tip) == f"{seconds//60}:{seconds%60:02}", (x, pos, text_of(tip), seconds)
                    assert user.GetCapture() == bar and initial == s.seekCount
                if cancel:
                    send(bar, cancel, 0, 0)
                else:
                    user.ReleaseCapture()
                wait(lambda: not user.IsWindowVisible(tip), 1)
                assert user.GetCapture() != bar and initial == s.seekCount
            gesture(mid, -20)
            wait(lambda: not user.IsWindowVisible(tip), 1)

            # Exercise pixels on both sides of a whole second, including
            # fractions where rounding to the nearest second would be wrong.
            for x in (left+(right-left)*14//100, left+(right-left)*15//100, right-1):
                check_hover_hit(bar, point(x), gesture, s)
            print(f"{path.suffix} width {width}: enlarged tooltip and click passed", flush=True)
        else:
            gesture(mid, mid)
        gesture(mid+3, mid+3)  # Inside the old thumb
        gesture(mid, mid-2, 0x203)  # WM_LBUTTONDBLCLK
        gesture(left, right-6)
        gesture(mid, -10)
        initial = s.seekCount
        for cancel in (0x1f, None):
            send(bar, 0x201, 1, point(mid))
            if cancel is None:
                user.ReleaseCapture()
            else:
                send(bar, cancel, 0, 0)
            send(bar, 0x202, 0, point(mid))
            assert user.GetCapture() != bar and s.seekTo == -1 and s.seekCount == initial
        # Rapid jumps coalesce. The final release must win.
        for x in (right-6, left+3, right-8, mid):
            send(bar, 0x201, 1, point(x))
            send(bar, 0x202, 0, point(x))
        wait(lambda: s.seekTo == -1 and abs(s.position-500) <= 15, 2)
    click(101)
    wait(lambda: s.state == 1 and s.rawSeconds >= s.duration*.4)
    for fraction in (.19, .77, .39, .70, .23, .52):
        previous = s.seekCount
        seek_gesture(fraction)
        wait(lambda: s.seekTo == -1 and s.seekCount > previous, 2)
        # Verify VLC's actual time, not just the displayed target.
        wait(lambda: abs(s.rawSeconds - fraction*s.duration) <= 1.1, 3)
        assert s.seekCount == previous+1 and abs(s.lastSeekSeconds - fraction*s.duration) <= 1.1
    print(path.suffix, "passed both widths, clicks, drags, cancellation, bursts and 6 live VLC clock checks", flush=True)


try:
    if os.getenv("OPUS_VLC_INTERRUPT_TEST"):
        for sample in (video, second, audio):
            check_seek_interruptions(sample)
        sys.exit(0)
    if os.getenv("OPUS_VLC_REPAINT_TEST") or os.getenv("OPUS_VLC_RESIZE_TEST"):
        for sample in (video, second, audio):
            check_seek_paint(sample)
        sys.exit(0)
    if os.getenv("OPUS_VLC_VOLUME_TEST"):
        check_volume(audio, os.environ["OPUS_VLC_VOLUME_TEST"])
        sys.exit(0)
    if os.getenv("OPUS_VLC_DTS_TEST"):
        check_seek_releases(copy_sample(3, Path(os.environ["OPUS_VLC_DTS_TEST"])))
        sys.exit(0)
    if os.getenv("OPUS_VLC_TEST_SWITCH"):
        check_renderers()
        sys.exit(0)
    if os.getenv("OPUS_VLC_AB_TEST"):
        check_segment()
        sys.exit(0)
    if os.getenv("OPUS_VLC_EXIT_TEST"):
        check_exit()
        sys.exit(0)
    if os.getenv("OPUS_VLC_SEEK_TEST"):
        for sample in (video, second, audio):
            check_seek_releases(sample)
        sys.exit(0)
    if os.getenv("OPUS_VLC_TRACK_TEST"):
        check_tracks(os.environ["OPUS_VLC_TRACK_TEST"])
        sys.exit(0)
    if restart_check:
        mapping, s = start(video, 2)
        assert s.volume == 24 and s.mute == 1 and s.seconds == 0
        check_wheel(s)
        mapping2, s2 = start(audio, 2)
        assert s2.seconds == 0
        click(101)
        wait(lambda: s2.state == 1 and s2.seconds >= 1)
        click(113)
        assert user.GetParent(s2.surface) != pane
        print("Fresh host restored playback preferences; closing pane during fullscreen audio", flush=True)
        sys.exit(0)
    check_tooltips()
    check_spectrum()
    mapping, s = start(video)
    picture_click(s)
    wait(lambda: s.state == 2)
    picture_click(s)
    wait(lambda: s.state == 1)
    wait(lambda: s.frames >= 10 and s.audioBuffers > 0)
    # A sibling capturing the mouse represents the host file list, outside the viewer.
    file_list = tk.Frame(root)
    file_list.place(x=0, y=0, width=2, height=2)
    root.update()
    user.SetCapture.argtypes = [W.HWND]
    user.GetCapture.restype = W.HWND
    user.SetCapture(file_list.winfo_id())
    try:
        assert user.GetCapture() == file_list.winfo_id()
        initial_thumb = send(get(103), 0x400, 0, 0)
        initial_frames = s.frames
        wait(lambda: s.frames >= initial_frames + 12)
        assert send(get(103), 0x400, 0, 0) == initial_thumb
        load(second)
        load(video)
        until = time.monotonic() + .45
        wait(lambda: time.monotonic() >= until)
        assert not helper_names(), "decoder started during host selection"
    finally:
        user.ReleaseCapture()
        file_list.destroy()
    session.after = time.monotonic() + .35
    mapping, s = session()
    wait(lambda: s.frames >= 10 and s.audioBuffers > 0)
    assert s.path == str(video)
    print("Host selection: frames advanced, toolbar yielded, only the final selection opened on release", flush=True)
    print(f"MP4: {s.frames} displayed frames, {s.lostFrames} lost, {s.audioBuffers} played audio buffers", flush=True)
    click(101)
    wait(lambda: s.state == 2)
    check_wheel(s)
    check_rc_controls(s)
    check_toolbar_width(220)
    check_navigation()
    print("Next and Previous buttons sent the corresponding Opus viewer actions", flush=True)
    seek_gesture(.75, paused_session=s)
    wait(lambda: s.state == 2 and 720 <= s.position <= 780)
    print(f"Paused click at 75% landed at {s.position / 10:.1f}%", flush=True)
    check_toolbar_width(680)
    seek_gesture(.25)
    wait(lambda: s.state == 2 and 220 <= s.position <= 280)
    print(f"Paused backward click at 25% landed at {s.position / 10:.1f}%", flush=True)
    click(101)
    wait(lambda: s.state == 1)
    seek_gesture(.40, .61)
    wait(lambda: s.state == 1 and 580 <= s.position <= 650)
    seek_gesture(.10)
    wait(lambda: s.state == 1 and 75 <= s.position <= 140)
    print(f"Playing drag to 61% and backward click to 10% passed", flush=True)
    slide(104, 24)
    click(102)
    wait(lambda: s.mute == 1 and s.volume == 24)
    print(f"Pause/resume, seek to {s.seconds}s/{s.duration}s and mute/volume control commands passed", flush=True)
    click(101)
    wait(lambda: s.state == 2)
    send(pane, 0x111, 111, 0)  # Replay from start menu command
    wait(lambda: s.state == 1 and s.position < 75)
    print("Replay from pause and toolbar geometry at 220 and 680 pixels passed", flush=True)
    seek_gesture(.96)
    wait(lambda: s.state == 3)
    wait(lambda: text_of(get(101)) == "Replay")
    send(pane, 0x111, 111, 0)  # Replay from start menu command
    session.after = time.monotonic() + .3
    replay_mapping, restarted = session()
    wait(lambda: restarted.state == 1 and restarted.frames > 0)
    print("Replay after end of clip started a fresh playback session", flush=True)
    for paused in (False, True):
        if paused:
            click(101)
            wait(lambda: restarted.state == 2)
        send(get(110), 0xF5, 0, 0)  # Stop via BM_CLICK.
        assert send(get(103), 0x400, 0, 0) == 0 and not user.IsWindowEnabled(get(110))
        assert not helper_names() and user.IsWindowEnabled(get(101))
        click(101)
        session.after = time.monotonic() + .3
        replay_mapping, restarted = session()
        wait(lambda: restarted.state == 1 and restarted.frames > 0)
        assert restarted.seconds < 4 and restarted.path == str(video)
    load(second)
    send(get(110), 0xF5, 0, 0)
    deadline = time.monotonic() + .3
    wait(lambda: time.monotonic() >= deadline)
    assert not helper_names(), "Stop during loading started a helper"
    print("Stop while playing, paused and opening passed; Play restarted the same file at the beginning", flush=True)
    check_segment()
    check_repeat()
    check_short_media()
    check_asx()
    with tempfile.TemporaryDirectory() as folder:
        bad = Path(folder) / "damaged.mp4"
        bad.write_bytes(b"damaged local test fixture")
        click(106)
        click(106)
        load(bad)
        wait(lambda: text_of(get(105)) == "VLC could not play this file")
        click(106)
        print("Damaged file returned control; checking recovery with valid media", flush=True)
    started = time.monotonic()
    for i in range(30):
        load(video if i % 2 else second)
        root.update()
    print(f"30 rapid SDK file loads in {time.monotonic()-started:.3f}s", flush=True)
    mapping2, s2 = start(second)
    wait(lambda: s2.frames >= 8)
    print(f"Final Unicode MKV: {s2.frames} displayed frames; one helper", flush=True)
    scratch = video.with_name("OpusVlcViewer-rename-test.mp4")
    assert not scratch.exists()
    video.rename(scratch)
    scratch.rename(video)
    print("Previously playing MP4 renamed and restored", flush=True)
    mapping3, s3 = start(audio)
    wait(lambda: s3.audioBuffers > 0)
    print(f"FLAC: {s3.audioBuffers} played audio buffers", flush=True)
    send(pane, 0x111, 109, 0)  # Autoplay menu command
    subprocess.run([sys.executable, __file__, str(video), str(second), str(audio), test_id], check=True)
finally:
    user.DestroyWindow(pane)
    root.destroy()
    dll.DVP_Uninit()
    error = override(W.HKEY(winreg.HKEY_CURRENT_USER), None)
    if error:
        raise C.WinError(error)
    test_hive.Close()
    if not restart_check:
        for suffix in ("\\Software\\OpusVlcViewer", "\\Software", ""):
            try:
                winreg.DeleteKey(winreg.HKEY_CURRENT_USER, test_key + suffix)
            except FileNotFoundError:
                pass
    scratch_dir.cleanup()
assert not helper_names(), "helper still present after closing pane"
print("Helper exited when viewer closed", flush=True)

