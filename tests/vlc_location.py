"""Exercise the helper using a temporary copy of the local desktop VLC install."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

source = Path(os.environ['ProgramFiles']) / 'VideoLAN/VLC'
binary = Path(__file__).resolve().parents[1] / 'build/vlc_location.exe'
with tempfile.TemporaryDirectory(prefix="ViewerTest-") as scratch:
    alt = Path(scratch) / 'My players' / 'VLC – café'
    alt.mkdir(parents=True)
    for name in ('vlc.exe','libvlc.dll','libvlccore.dll'):
        shutil.copyfile(source/name,alt/name)
    shutil.copytree(source/'plugins',alt/'plugins')
    clip = Path(scratch) / 'anamorphic.mp4'
    subprocess.run(['ffmpeg','-nostdin','-v','error','-f','lavfi','-i',
                    'testsrc2=size=720x576:rate=25:duration=3','-vf','setsar=64/45',
                    '-an','-c:v','mpeg4',clip],check=True,timeout=30)
    partial = alt.parent / 'Partial'
    partial.mkdir()
    shutil.copyfile(source/'vlc.exe',partial/'vlc.exe')
    for mode in ('installer','app','location','fallback'):
        print('Testing',mode,flush=True)
        subprocess.run([binary,alt,clip,mode,source],check=True,timeout=30)
