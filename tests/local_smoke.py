"""Windows x64 SDK-host smoke test. Pass a generated video, a second video and a FLAC."""
import ctypes as C
from ctypes import wintypes as W
import mmap
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import tkinter as tk

ROOT = Path(__file__).resolve().parents[1]
video, second, audio = [Path(arg).resolve() for arg in sys.argv[1:]]
root = tk.Tk()
root.title("VLC viewer local playback test")
root.geometry("680x400")
root.update()
user = C.WinDLL("user32", use_last_error=True)
dll = C.WinDLL(str(ROOT / "dist" / "OpusVlcViewer.dll"))
dll.DVP_CreateViewer.argtypes = [W.HWND, C.POINTER(W.RECT), W.DWORD]
dll.DVP_CreateViewer.restype = W.HWND
user.SendMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
user.SendMessageW.restype = W.LPARAM
user.GetDlgItem.argtypes = [W.HWND, C.c_int]
user.GetDlgItem.restype = W.HWND
user.DestroyWindow.argtypes = [W.HWND]
pane = dll.DVP_CreateViewer(root.winfo_id(), C.byref(W.RECT(0, 0, 680, 400)), 4)
assert pane, "SDK viewer window creation failed"
send = user.SendMessageW
get = lambda n: user.GetDlgItem(pane, n)
base = 0x8000 + 0xf00
class Session(C.Structure):
    _fields_ = [("surface", C.c_uint64), ("path", C.c_wchar * 32768)] + [
        (s, W.LONG) for s in "state position seconds duration seekTo pause volume mute frames lostFrames audioBuffers seekable".split()
    ]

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

def start(path):
    t = time.monotonic()
    load(path)
    session.after = t + .27
    mapping, s = session()
    assert s.path == str(path)
    wait(lambda: s.state in (1, 4, 5))
    assert s.state == 1, f"playback failed, state {s.state}"
    return mapping, s

def click(control):
    send(pane, 0x111, control, get(control))

def slide(control, value):
    slider = get(control)
    send(slider, 0x405, 1, value)  # TBM_SETPOS
    send(pane, 0x114, 8, slider)  # TB_ENDTRACK

def seek_gesture(fraction, drag_to=None):
    bar = get(103)
    bounds = W.RECT()
    user.GetClientRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
    assert user.GetClientRect(bar, C.byref(bounds))
    def point(f):
        return (bounds.bottom // 2 << 16) | round((bounds.right - 1) * f)
    send(bar, 0x201, 1, point(fraction))  # WM_LBUTTONDOWN
    if drag_to is not None:
        send(bar, 0x200, 1, point(drag_to))  # WM_MOUSEMOVE
    send(bar, 0x202, 0, point(fraction if drag_to is None else drag_to))

try:
    mapping, s = start(video)
    wait(lambda: s.frames >= 10 and s.audioBuffers > 0)
    print(f"MP4: {s.frames} displayed frames, {s.lostFrames} lost, {s.audioBuffers} played audio buffers", flush=True)
    click(101)
    wait(lambda: s.state == 2)
    seek_gesture(.75)
    wait(lambda: s.state == 2 and 720 <= s.position <= 780)
    print(f"Paused click at 75% landed at {s.position / 10:.1f}%", flush=True)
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
finally:
    user.DestroyWindow(pane)
    root.destroy()
    dll.DVP_Uninit()
assert not helper_names(), "helper still present after closing pane"
print("Helper exited when viewer closed", flush=True)

