# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline, local 0.14.0 comparison. Never open the user's answer file."""
import argparse
import csv
import secrets
import subprocess
import wave
from pathlib import Path

import numpy as np

RATE = 48_000
SHIFT = 1_440  # 30 ms, buffering plus RNNoise
DEFAULT = 3


def read_audio(path):
    with wave.open(str(path), "rb") as w:
        if (w.getnchannels(), w.getframerate(), w.getsampwidth()) != (1, RATE, 2):
            raise ValueError("Expected a mono 48 kHz 16-bit WAV")
        frames = w.getnframes()
        if frames not in (RATE * 60, RATE * 180):
            raise ValueError("Expected a 60 s or 180 s recorder file")
        audio = np.frombuffer(w.readframes(frames), dtype="<i2")
        if len(audio) != frames:
            raise ValueError("Truncated WAV")
        return audio


def save(path, samples):
    with wave.open(str(path), "wb") as w:
        w.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        w.writeframes(samples.tobytes())


def read_presses(path, length):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = csv.DictReader(stream)
        if rows.fieldnames != ["section", "press_index", "wav_sample", "wav_ms", "section_ms"]:
            raise ValueError("Expected recorder 05 timing CSV")
        stamps = []
        for row in rows:
            stamp = int(row["wav_sample"])
            if not 0 <= stamp < length or (stamps and stamp < stamps[-1]):
                raise ValueError("Invalid or unsorted input timing")
            if len(stamps) >= 100000:
                raise ValueError("Too many events")
            stamps.append(stamp)
    if not stamps:
        raise ValueError("No press times in CSV")
    return np.array(stamps, dtype="<u4")


def process(exe, samples, sensitivity, seed, out, presses=None, extra=False, overlay=None):
    source = np.pad(samples.astype("<f4") / 32768, (0, SHIFT))
    args = [str(exe), str(seed), str(sensitivity)]
    header = b""
    if presses is not None:
        args.append("--overlay-" + overlay if overlay else "--extra" if extra else "--direct")
        header = len(presses).to_bytes(4, "little") + presses.tobytes()
    job = subprocess.run(args, input=header + source.tobytes(), check=True,
                         capture_output=True, timeout=180)
    y = np.frombuffer(job.stdout, dtype="<f4")[SHIFT:]
    if y.shape != samples.shape or not np.isfinite(y).all() or np.abs(y).max() > 1:
        raise ValueError("Unexpected render output")
    status = [list(map(int, line.split())) for line in job.stderr.splitlines()]
    if [row[0] for row in status] != list(range(1, len(samples) // RATE + 1)):
        raise ValueError("Incomplete calibration log")
    suffix = "overlay-" + overlay if overlay else "extra" if extra else str(sensitivity)
    with (out / f"calibration-{suffix}.csv").open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["elapsed_seconds", "stored_taps", "personal_share_percent"] + (["ai_training_frames"] if overlay == "e" else []))
        writer.writerows(status)
    print(f"Profile {suffix}: {status[-1][1]} profiles, "
          f"personal share {status[-1][2]}% at end")
    return np.clip(np.rint(y * 32768), -32768, 32767).astype("<i2")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("audio", type=Path)
    cli.add_argument("build", type=Path, help="0.14.0 build directory containing trial-render.exe")
    cli.add_argument("out", type=Path, help="New local directory outside the Git checkout")
    cli.add_argument("--seed", type=int, help="Repeat a previous rendering, not the clip order")
    cli.add_argument("--timing", type=Path, help="Recorder 05 private timing CSV for direct mode")
    cli.add_argument("--layout", choices=("04", "05"),
                     help="180 s timeline (auto: raw-05*.wav uses 05, otherwise 04)")
    args = cli.parse_args()
    seed = secrets.randbelow(2**32 - 1) + 1 if args.seed is None else args.seed
    if not 0 < seed < 2**32:
        cli.error("Seed must be in [1, 4294967295]")
    out = args.out.resolve()
    if any((parent / ".git").exists() for parent in [out, *out.parents]):
        cli.error("Keep private trials outside Git")
    exe = args.build.resolve() / "trial-render.exe"
    if not exe.is_file():
        cli.error("Run trials/compile.cmd with the build directory first")
    raw = read_audio(args.audio)
    long = len(raw) == RATE * 180
    if not long and args.layout:
        cli.error("--layout is only for 180 s recordings")
    paired = long and (args.layout or ("05" if args.audio.stem.lower().startswith("raw-05") else "04")) == "05"
    if args.timing and not paired:
        cli.error("--timing requires a 180 s recorder 05 WAV")
    presses = read_presses(args.timing, len(raw)) if args.timing else None
    out.mkdir(parents=True, exist_ok=False)
    (out / "seed.txt").write_text(str(seed), encoding="ascii")
    tracks = {"raw": raw}
    for sensitivity in ((DEFAULT,) if presses is not None else (DEFAULT, 5)):
        key = "direct" if presses is not None else f"auto-{sensitivity}"
        tracks[key] = process(exe, raw, sensitivity, seed, out, presses)
        save(out / f"{key}.wav", tracks[key])

    if presses is not None:
        tracks["extra"] = process(exe, raw, DEFAULT, seed, out, presses, extra=True)
        save(out / "extra.wav", tracks["extra"])
        for mix in ("c", "d", "e"):
            key = "overlay-" + mix
            tracks[key] = process(exe, raw, DEFAULT, seed, out, presses, overlay=mix)
            save(out / (key + ".wav"), tracks[key])

    # Record once, render each full session, then cut matching windows.
    if paired:
        starts = [start + 8 * i for start in (5, 95) for i in range(10)]
        duration = 8
        labels = [f"{group}{i:02d}" for group in "AB" for i in range(1, 11)]
    elif long:
        starts = range(47, 177, 13)
        duration = 13
        labels = [f"문장 {i:02d}" for i in range(1, 11)]
    else:
        starts, duration = (0, 20, 40), 20
        labels = ["말하기", "말하며 타이핑", "타이핑"]
    review = out / "review"
    review.mkdir()
    html = ['<!doctype html><html lang="ko"><meta charset="utf-8">',
            '<meta name="viewport" content="width=device-width, initial-scale=1">',
            '<title>TypeForge · 오프라인 비교</title>',
            '<style>body{font:16px/1.6 system-ui;max-width:1050px;margin:2rem auto;'
            'padding:0 16px;color:#183040}section{display:flex;flex-wrap:wrap;gap:1rem;'
            'padding-bottom:16px;border-bottom:1px solid #ced8df}audio{display:block;'
            'height:42px;margin-top:8px}h2{font-size:19px}</style>',
            '<h1>TypeForge 0.14.0</h1><p>평균 레벨은 구간별 RMS입니다. 음량을 맞추지 않았습니다. '
            '개인 녹음이 들어 있는 폴더는 외부에 공유하지 마세요.</p>']
    conditions = [("raw", "원음")]
    conditions += ([("direct", "0.10.0 직접 연동"), ("extra", "0.11.0 추가 위장음"),
                    ("overlay-c", "C · 원음 + 약한 위장음"), ("overlay-d", "D · 원음 + 균형 위장음"), ("overlay-e","E · 개인화 AI + 균형 위장음")]
                   if presses is not None else
                   [("auto-3", "기본 민감도 3"), ("auto-5", "민감도 5")])
    blind = []
    for i, (label, t) in enumerate(zip(labels, starts), start=1):
        html.append(f"<h2>{label}</h2><section>")
        for key, title in conditions:
            segment = tracks[key][t * RATE:(t + duration) * RATE]
            name = f"{i:02d}-{key}.wav"
            save(review / name, segment)
            rms = np.sqrt(np.mean((segment.astype(float) / 32768)**2))
            level = f"{20*np.log10(rms):.1f} dBFS" if rms else "무음"
            html.append(f'<div>{title} · {level}<audio controls preload="none" '
                        f'src="review/{name}"></audio></div>')
            if long and key in ("raw", "extra", "auto-3"):
                blind.append((label if paired else i, key, segment))
        html.append("</section>")
    html.append('<script>const players=document.querySelectorAll("audio");'
                'for(const a of players)a.onplay=()=>{for(const b of players)if(b!==a)b.pause()};'
                '</script></html>')
    (out / "compare.html").write_text("\n".join(html), encoding="utf-8")
    if blind:
        # Only blind/ is for the evaluator. No warmup audio, labels or answers.
        secrets.SystemRandom().shuffle(blind)
        directory = out / "blind"
        directory.mkdir()
        with (out / "private-map.csv").open("w", newline="") as f:
            writer = csv.writer(f)
            writer.writerow(["clip", "trial", "condition"])
            for n, (i, key, segment) in enumerate(blind, start=1):
                name = f"clip-{n:02d}.wav"
                save(directory / name, segment)
                writer.writerow([name, i, key])
    print(out / "compare.html")


if __name__ == "__main__":
    main()
