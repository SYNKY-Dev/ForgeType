# SPDX-License-Identifier: GPL-2.0-or-later
"""Developer-only download of pinned FSD50K recordings for training and evaluation. No OBS dependency."""
import argparse
import csv
import hashlib
from pathlib import Path
import subprocess

REVISION = "ccf1acaff12f3f4a4c10052dddafbb6d22152c9b"
BASE = f"https://huggingface.co/datasets/Fhrozen/FSD50k/resolve/{REVISION}/clips"

def main():
    p = argparse.ArgumentParser()
    counts = {"clips.csv":302, "snacks.csv":40, "holdout.csv":392, "blind.csv":320}
    p.add_argument("manifest", choices=counts, nargs="?", default="clips.csv")
    args = p.parse_args()
    root = Path({"blind.csv":"blind", "holdout.csv":"holdout"}.get(args.manifest,"data"))
    root.mkdir(exist_ok=True)
    with open(args.manifest, encoding="utf-8-sig") as manifest:
        rows = list(csv.DictReader(manifest))
    if len(rows) != counts[args.manifest] or any(len({r[key] for r in rows}) != len(rows) for key in ("id", "sha256")):
        raise ValueError("Unexpected manifest size or duplicate recording")
    for row in rows:
        part, fid = row["part"], row["id"]
        if part not in ("dev", "eval") or not fid.isdecimal():
            raise ValueError(f"Invalid source {part}/{fid}")
        path = root / f"{fid}.wav"
        cached = path.exists()
        if cached:
            audio = path.read_bytes()
        else:
            print("Fetching", path, flush=True)
            audio = subprocess.check_output([
                "curl.exe", "--fail", "--silent", "--show-error", "--location",
                "--proto", "=https", "--retry", "3", "--max-time", "120",
                f"{BASE}/{part}/{path.name}"])
        if hashlib.sha256(audio).hexdigest() != row["sha256"]:
            raise ValueError(f"Recording digest mismatch: {path}")
        if not cached:
            with path.open("xb") as f:
                f.write(audio)
    print("Verified", len(rows), "recordings")

if __name__ == "__main__":
    main()
