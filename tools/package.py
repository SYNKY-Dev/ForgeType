# SPDX-License-Identifier: GPL-2.0-or-later
"""Package the OBS-only beta from a fresh src/build.ps1 output directory."""
import argparse
import base64
import hashlib
from pathlib import Path
import zipfile

ROOT = Path(__file__).resolve().parents[1]
VERSION = "0.14.0-beta.1"
INSTALLER = f"ForgeType-Setup-{VERSION}.exe"
ARCHIVE = f"ForgeType-OBS-{VERSION}.zip"
NOTICES = ("COPYING.txt", "KeyVeil-MIT.txt", "RNNoise-LICENSE.txt", "SOUNDS.txt")


def digest(data):
    return hashlib.sha256(data).hexdigest().upper()


def check(ok, message):
    if not ok:
        raise ValueError(message)


def make_guide(build):
    template = (ROOT / "docs/guide.template.html").read_text(encoding="utf-8")
    shots, = build.glob("consent-*")
    for i in range(3):
        data = (shots / f"step-{i}.png").read_bytes()
        check(data.startswith(b"\x89PNG\r\n\x1a\n"), "Invalid setup screenshot")
        template = template.replace(f"@@IMG{i}@@", "data:image/png;base64," +
                                    base64.b64encode(data).decode("ascii"))
    check("@@IMG" not in template and INSTALLER in template, "Stale template")
    return template.encode("utf-8")


def package(build, out):
    pkg = build / "package"
    exe = (pkg / INSTALLER).read_bytes()
    dll = (pkg / "typing-privacy/bin/64bit/typing-privacy.dll").read_bytes()
    hashes = dict(line.split(maxsplit=1)[::-1] for line in
                  (pkg / "EXE-SHA256.txt").read_text(encoding="utf-8-sig").splitlines())
    check(hashes[INSTALLER] == digest(exe), "Unexpected installer hash")
    check((pkg / "SHA256.txt").read_text(encoding="utf-8-sig").strip() == digest(dll),
          "Unexpected DLL hash")
    notice = f"""ForgeType 0.14.0 Beta 1  |  Windows x64 · OBS Studio 32.2.2

압축을 풀고 시작하기.html의 안내에 따라 {INSTALLER}를 실행하세요.
코드 서명이 없는 공개 베타입니다. 실제 타건음과 입력 간격이 남거나 목소리가 변할 수 있습니다.
공식 배포처  https://github.com/SYNKY-Dev/ForgeType/releases

설치기, 플러그인과 개인화 학습 도구에는 GPL-2.0-or-later를 적용합니다.
COPYING.txt와 KeyVeil의 MIT 고지, 음원 출처, RNNoise의 BSD 고지를 함께 배포합니다.
source에는 빌드용 코드, 공용 가중치와 검사 도구가 들어 있습니다. 출처는 source/TRAINING.md와 source/CALIBRATION.md에서 확인하세요.
Windows x64에서 기본 경로에 설치한 OBS Studio 32.2.2와 Visual Studio C++ 빌드 도구를 준비하고 PowerShell 7로 source/build.ps1을 실행합니다.
스크립트는 OBS 헤더, RNNoise와 모델을 다운로드하고 해시를 검증합니다. rnnoise에는 RNNoise 0.2 소스와 모델 C 소스도 들어 있습니다.
source/README.md에 나오는 통화 앱과 테스트 도구는 전체 개발 빌드용입니다. 이 설치기는 해당 앱을 설치하지 않습니다.

설치기 SHA-256  {digest(exe)}
플러그인 SHA-256  {digest(dll)}
"""
    files = {INSTALLER: exe, "시작하기.html": make_guide(build),
             "자료/정보.txt": notice.replace("\n", "\r\n").encode("utf-8-sig")}
    for name in NOTICES:
        data = (pkg / name).read_bytes()
        local = ROOT / "LICENSE" if name == "COPYING.txt" else ROOT / "licenses" / name
        check(data == local.read_bytes(), f"License mismatch: {name}")
        files["자료/" + name] = data
    # Only the files explicitly copied by build.ps1 belong in the source bundle.
    source = pkg / "source"
    paths = sorted(p for p in source.rglob("*") if p.is_file())
    check(len(paths) == 63, "Unexpected source file count for this release")
    for path in paths:
        rel = path.relative_to(source)
        data = path.read_bytes()
        check(data == (ROOT / "src" / rel).read_bytes(), f"Changed source: {rel}")
        files["자료/source/" + rel.as_posix()] = data
    rn = (build / "rn.tar.gz").read_bytes()
    check(digest(rn) == "E4A17EB1493B7551F9F7781D2ACC67B8847D6ED7C4B64DB0FD62C017021AE1EC",
          "Unexpected RNNoise source")
    files["자료/rnnoise/rn.tar.gz"] = rn
    for name in ("rnnoise_data.c", "rnnoise_data.h"):
        files["자료/rnnoise/" + name] = (build / "rnnoise-0.2/src" / name).read_bytes()
    check(len({n.casefold() for n in files}) == len(files), "Duplicate ZIP names")
    check([n for n in files if n.lower().endswith((".exe", ".dll"))] == [INSTALLER],
          "Unexpected executable")
    out.mkdir(parents=True, exist_ok=True)
    archive = out / ARCHIVE
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for name, data in files.items():
            z.writestr(name, data)
    with zipfile.ZipFile(archive) as z:
        check(z.namelist() == list(files) and all(z.read(k) == v for k, v in files.items()),
              "Failed archive verification")
    print(digest(archive.read_bytes()), archive)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    package(args.build.resolve(), args.out.resolve())
