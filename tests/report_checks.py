"""Run from a private desktop against an extracted candidate, never the installed viewer."""
from pathlib import Path
import os, tempfile, shutil, subprocess, sys, uuid, ctypes as c
root=Path(__file__).resolve().parents[1]
bin=root/'build/reports'
candidate=Path(sys.argv[1]).resolve()
api=c.WinDLL('user32',use_last_error=True)
api.CreateDesktopW.restype=c.c_void_p
desk=api.CreateDesktopW('TestReports'+uuid.uuid4().hex,None,None,0,0x10000000,None)
if not desk or not api.SetThreadDesktop(c.c_void_p(desk)):
    raise c.WinError(c.get_last_error())
clips=Path(os.environ['LOCALAPPDATA'])/'OpusVlcViewer-build/clips'
args=[sys.executable,'-B',root/'tests/local_smoke.py',clips/'Sample A.mp4',clips/'Sample B – café.mkv',clips/'Sample C.flac']
with tempfile.TemporaryDirectory(prefix='ViewerExit-') as scratch:
    tmp=Path(scratch)
    subprocess.run([bin/'dialog.exe',tmp/'edited.txt'],check=True,timeout=12)
    shutil.copy2(candidate/'OpusVlcViewer.dll',tmp)
    shutil.copy2(candidate/'OpusVlcPlayer.exe',tmp/'real.exe')
    shutil.copy2(bin/'exit.exe',tmp/'OpusVlcPlayer.exe')
    (tmp/'fixture-only').touch()
    subprocess.run(args,env=dict(os.environ,OPUS_VLC_TEST_BIN=scratch,OPUS_VLC_EXIT_TEST='1'),check=True,timeout=35)
    caption=tmp/'captions.srt'
    caption.write_text('1\n00:00:01,000 --> 00:00:10,000\nTest\n',encoding='ascii')
    track=tmp/'private-check.mkv'
    subprocess.run(['ffmpeg','-nostdin','-v','error','-f','lavfi','-i','testsrc2=size=640x360:rate=25:duration=12',
        '-f','lavfi','-i','sine=frequency=440:duration=12','-i',caption,'-map','0:v','-map','1:a','-map','1:a','-map','2:s',
        '-c:v','mpeg4','-c:a','aac','-c:s','srt',track],check=True,timeout=30)
    subprocess.run(args,env=dict(os.environ,OPUS_VLC_TEST_BIN=str(candidate),OPUS_VLC_TRACK_TEST=str(track)),check=True,timeout=45)
