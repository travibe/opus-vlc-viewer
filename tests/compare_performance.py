"""Summarize matched runs without treating two run-level counters as distributions."""
from pathlib import Path
from collections import defaultdict
import argparse
import csv
import json
from statistics import median
from run_performance import summarise


def pool(paths):
    result = defaultdict(list)
    for p in paths:
        with p.open(newline="") as stream:
            for row in csv.DictReader(stream):
                result[row["metric"]].append(float(row["value"]))
    return result


def report(folder):
    runs=json.loads((folder/"summary.json").read_text(encoding="utf8"))
    groups=[pool(sorted(folder.glob(f"*-{v}.csv"))) for v in runs]
    if len(groups)!=2 or any(len(g["rapid_load_ms"])!=2000 or g["burst_helpers"]!=[1,1] or
                             len(g["delete_release_ms"])!=24 for g in groups):
        raise ValueError("Missing or incomplete matched runs")
    lines=["# SDK host timing comparison","", "All times in milliseconds. Each cell shows median / 95th percentile / maximum across two runs per build. The 95th percentile uses nearest rank. N is the number of observations per build.", "",
           "| Test | N | "+" | ".join(runs)+" |", "|---|---:|---:|---:|"]
    for metric,name in [
        ("rapid_load","Selection callback in a burst"),("mp4_start","MP4 selection to rendered marker"),
        ("mkv_start","MKV selection to rendered marker"),("normal_clear","Clear"),
        ("delete_release","Release for deletion"),("empty_layout","Empty pane layout"),
        ("playing_layout","Playing layout"),("playing_paint","Playing redraw"),
        ("paused_layout","Paused layout"),("paused_paint","Paused redraw"),
        ("meta_cancel","Already canceled metadata query"),
        *((f"meta_{n}","Metadata, one repeated file" if n==1 else f"Metadata, rotating {n} files") for n in (1,16,32,33,64))]:
        stats=[summarise(g[metric+"_ms"]) for g in groups]
        if stats[0]["n"]!=stats[1]["n"]:
            raise ValueError("Mismatched samples")
        cols=[" / ".join(f"{row[k]:.4f}" for k in ("median","p95","maximum")) for row in stats]
        lines.append(f"| {name} | {stats[0]['n']} | "+" | ".join(cols)+" |")
    lines+=["","## Per-run counters","","Values are listed in run order for each build. CPU is the combined test host and player use as a percentage of one logical core during repeated resizing. Process read bytes include cached reads. Memory and handles measure the host after the player has exited.", "",
            "| Metric | "+" | ".join(runs)+" |","|---|---:|---:|"]
    for key in ("burst_helpers","first_start_ms","after_capture_ms","playing_cpu_core_pct","paused_cpu_core_pct",
                "meta_32_read_bytes","meta_33_read_bytes","meta_64_read_bytes",
                "before_private_mib","batch4_private_mib","before_handles","batch4_handles","before_gdi","batch4_gdi"):
        lines.append("| "+key+" | "+" | ".join(", ".join(f"{v:.3f}" for v in g[key]) for g in groups)+" |")
    if any("immediate_exclusive_open" in g for g in groups):
        if any(len(g["immediate_exclusive_open"])!=24 for g in groups):
            raise ValueError("Incomplete immediate file release checks")
        lines.append("| Immediate exclusive opens | "+" | ".join(f"{sum(g['immediate_exclusive_open']):.0f}/24" for g in groups)+" |")
    lines+=["","## SHA-256",""]+[f"- {v} "+data["zip"] for v,data in runs.items()]
    return "\n".join(lines)+"\n"


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    print(report(parser.parse_args().folder),end="")
