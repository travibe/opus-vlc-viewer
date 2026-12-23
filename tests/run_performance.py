"""Run a balanced local comparison of packaged x64 builds. No network or Opus required."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
from statistics import median
import shutil
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
CONTENTS = {"INSTALL.txt","OpusVlcViewer.dll","OpusVlcPlayer.exe",
            "OpusVlc/MediaInfo.dll","OpusVlc/MediaInfo-License.html"}


def unpack(release, dest):
    folder = ROOT / "release" / release
    (archive,) = folder.glob("*.zip")
    hashes = {}
    for line in (folder / "SHA256SUMS.txt").read_text(encoding="utf-8-sig").splitlines():
        digest, name = line.split(maxsplit=1)
        hashes[name] = digest.lower()
    actual = hashlib.sha256(archive.read_bytes()).hexdigest()
    if actual != hashes[archive.name]:
        raise ValueError("Archive checksum mismatch")
    with zipfile.ZipFile(archive) as z:
        if set(z.namelist()) != CONTENTS or len(z.namelist()) != len(CONTENTS):
            raise ValueError("Unexpected ZIP contents")
        for name in CONTENTS:
            data = z.read(name)
            if hashlib.sha256(data).hexdigest() != hashes[name]:
                raise ValueError("File checksum mismatch")
            (dest/name).parent.mkdir(parents=True, exist_ok=True)
            (dest/name).write_bytes(data)
    return actual


def fixtures(folder):
    def ffmpeg(*args):
        subprocess.run(["ffmpeg","-nostdin","-v","error",*args],cwd=folder,check=True,timeout=60)
    ffmpeg("-f","lavfi","-i","testsrc2=size=640x360:rate=30:duration=14",
           "-vf","drawbox=x=280:y=140:w=80:h=80:color=red:t=fill",
           "-c:v","mpeg4","-q:v","6","-an","-movflags","+faststart","video.mp4")
    ffmpeg("-i","video.mp4","-c","copy","other.mkv")
    ffmpeg("-f","lavfi","-i","testsrc2=size=320x180:rate=25:duration=2",
           "-an","-c:v","mpeg4","-q:v","8","0.mp4")
    for n in range(1,64):
        shutil.copyfile(folder/"0.mp4",folder/f"{n}.mp4")


def summarise(values):
    data = sorted(values)
    return dict(n=len(data),median=median(data),p95=data[math.ceil(len(data)*.95)-1],maximum=data[-1])


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out",type=Path,help="New output folder")
    ap.add_argument("--versions",nargs=2,default=["v1.0.0-rc.5","v1.0.0-rc.6"])
    args=ap.parse_args()
    import re
    if any(not re.fullmatch(r"v[0-9][0-9a-z.-]+",v) for v in args.versions) or len(set(args.versions))!=2:
        ap.error("Choose two distinct local release names")
    exe=ROOT/"build/performance.exe"
    if not exe.exists():
        ap.error("Run tools/build-performance.cmd first")
    args.out.mkdir(parents=True,exist_ok=False)
    results={}
    with tempfile.TemporaryDirectory(prefix="OpusVlcBench-") as tmp:
        folder=Path(tmp)
        fixtures(folder)
        for ver in args.versions:
            results[ver]={"zip":unpack(ver,folder/ver),"runs":[]}
        for i,ver in enumerate(args.versions + args.versions[::-1],1):
            print(f"{i}/4 {ver}",flush=True)
            path=args.out/f"{i}-{ver}.csv"
            with path.open("wb") as output:
                subprocess.run([exe,folder/ver/"OpusVlcViewer.dll",folder],
                               stdout=output,check=True,timeout=150,cwd=folder)
            data={}
            with path.open(newline="") as stream:
                for row in csv.DictReader(stream):
                    data.setdefault(row["metric"],[]).append(float(row["value"]))
            if len(data.get("delete_release_ms",[]))!=12 or len(data.get("immediate_exclusive_open",[]))!=12 or data.get("burst_helpers")!=[1.0]:
                raise ValueError("Incomplete benchmark")
            results[ver]["runs"].append({k:summarise(v) for k,v in data.items()})
            print("MP4 median / delete p95 (ms)",median(data["mp4_start_ms"]),
                  summarise(data["delete_release_ms"])["p95"],flush=True)
    (args.out/"summary.json").write_text(json.dumps(results,indent=2)+"\n",encoding="utf8")


if __name__ == "__main__":
    main()
