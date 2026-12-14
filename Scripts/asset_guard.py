#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""개인 애셋이 GitHub 에 올라가는 것을 막는다.

사용자 애셋(개인 아트 폴더)은 로컬 확인용으로만 쓰고 저장소에는 넣지 않는다.
.gitignore 는 이름을 아는 것만 막는다. 이 검사는 반대로 **허락된 것만** 통과시킨다:
추적되는(또는 커밋될) 바이너리 애셋은 같은 폴더나 상위 폴더의 CREDITS.md 에
파일 이름과 출처가 적혀 있어야 한다.

    python Scripts/asset_guard.py            추적 중인 파일 + 스테이지된 파일 검사
    python Scripts/asset_guard.py --staged   스테이지된 파일만 (pre-commit 훅: .githooks/pre-commit)

개인 폴더·파일 이름은 이 파일에 적지 않는다(공개 저장소다). 그 PC 의 Games/LocalAssets.yaml
(.gitignore 대상)에 적힌 경로의 폴더·파일 이름을 읽어 금지 표식으로 더한다.

표준 라이브러리만 쓴다.
"""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# 바이너리 애셋 확장자. 코드·문서·YAML 은 대상이 아니다.
ASSET_EXT = {
    # 3D·씬
    ".glb", ".gltf", ".vrm", ".vrma", ".fbx", ".obj", ".blend", ".bin", ".pmx", ".pmd", ".vmd", ".usd", ".usdz",
    ".abc", ".dae", ".3ds", ".max", ".ma", ".mb", ".uasset", ".umap", ".unitypackage", ".prefab", ".moc3",
    # 그림
    ".png", ".jpg", ".jpeg", ".tga", ".dds", ".ktx", ".ktx2", ".hdr", ".exr", ".psd", ".webp", ".gif", ".bmp",
    ".tif", ".tiff", ".svg", ".kra", ".clip", ".ai", ".avif", ".heic",
    # 소리·영상
    ".wav", ".ogg", ".mp3", ".flac", ".m4a", ".aac", ".opus", ".mp4", ".webm", ".mov", ".mkv", ".avi",
    # 글꼴
    ".ttf", ".otf", ".woff", ".woff2",
    # 묶음 — 안을 볼 수 없으니 출처가 있어야 한다
    ".zip", ".7z", ".rar", ".tar", ".gz",
}
# 문서용 이미지 경로. 여기는 CREDITS 없이 되지만 **엔진이 그린 스크린샷 형식만**, 크기도 제한한다.
SCREENSHOT_PREFIX = ("Wiki/public/", "Docs/images/", "Games/_Media/")
SCREENSHOT_EXT = {".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg"}
SCREENSHOT_MAX_BYTES = 3 * 1024 * 1024

# 경로에 있으면 무조건 실패하는 표식. 개인 이름은 LocalAssets.yaml 에서 더한다.
BASE_MARKERS = ("Perforce_Art", "LocalAssets.yaml", ".local/")


def git(*args: str) -> list[str]:
    """NUL 로 나눈 경로 목록. quotepath 를 끄지 않으면 한글 경로가 "\\354..." 로 따옴표 쳐져 확장자를 놓친다."""
    out = subprocess.run(["git", "-c", "core.quotepath=off", *args, "-z"], cwd=ROOT, capture_output=True)
    if out.returncode != 0:
        raise SystemExit(f"asset_guard: git {' '.join(args)} 실패 — 검사할 수 없으니 실패로 본다\n"
                         + out.stderr.decode("utf-8", errors="replace"))
    return [p for p in out.stdout.decode("utf-8", errors="surrogateescape").split("\0") if p]


def local_markers() -> tuple[str, ...]:
    """Games/LocalAssets.yaml(로컬 전용)에 적힌 개인 경로의 폴더·파일 이름."""
    f = ROOT / "Games" / "LocalAssets.yaml"
    if not f.exists():
        return ()
    names: set[str] = set()
    # 경로처럼 생긴 값만: 드라이브 경로(D:/...) 또는 루트 별칭 경로({art}/...). schema 같은 다른 값은 무시.
    path_token = re.compile(r"[A-Za-z]:[\\/][^\s,'\"}]+|\{\w+\}[\\/][^\s,'\"]+")
    for line in f.read_text(encoding="utf-8", errors="replace").splitlines():
        for value in path_token.findall(line.split("#", 1)[0]):
            for part in re.split(r"[\\/]", value):
                part = part.strip().strip("'\"{}")
                # 드라이브 문자·루트 별칭·너무 흔한 이름은 빼고, 구체적인 이름만 표식으로 쓴다.
                if len(part) >= 6 and not re.fullmatch(r"[A-Za-z]:?|assets|characters|textures", part, re.I):
                    names.add(part)
    return tuple(sorted(names))


def credits_for(path: Path) -> str:
    """path 를 포함하는 폴더부터 위로 올라가며 CREDITS.md 를 모두 이어 붙인다."""
    text = []
    d = (ROOT / path).parent
    while d == ROOT or ROOT in d.parents:
        c = d / "CREDITS.md"
        if c.exists():
            text.append(c.read_text(encoding="utf-8", errors="replace"))
        if d == ROOT:
            break
        d = d.parent
    return "\n".join(text)


def named_in(name: str, text: str) -> bool:
    """파일 이름이 단어로 적혀 있는가. 부분 문자열이면 '1.png' 가 '21.png' 로 통과해 버린다."""
    return re.search(r"(?<![\w.-])" + re.escape(name) + r"(?![\w.-])", text) is not None


def check(paths: list[str], markers: tuple[str, ...]) -> list[str]:
    problems = []
    for p in sorted(set(paths)):
        posix = p.replace("\\", "/")
        if any(m in posix for m in markers):
            problems.append(f"{posix}: 로컬 전용 애셋 경로입니다. 저장소에 넣지 마십시오 (git rm --cached).")
            continue
        suffix = Path(posix).suffix.lower()
        if suffix not in ASSET_EXT:
            continue
        full = ROOT / posix
        if not full.exists():
            continue  # 삭제 스테이지
        if posix.startswith(SCREENSHOT_PREFIX):
            if suffix in SCREENSHOT_EXT and full.stat().st_size <= SCREENSHOT_MAX_BYTES:
                continue
            problems.append(f"{posix}: 문서 이미지 폴더에는 {SCREENSHOT_MAX_BYTES // 1024 // 1024}MB 이하의 "
                            "스크린샷 형식(png/jpg/gif/webp/svg)만 둡니다. 애셋이면 게임 폴더에 CREDITS.md 와 함께 두십시오.")
            continue
        if not named_in(Path(posix).name, credits_for(Path(posix))):
            problems.append(
                f"{posix}: CREDITS.md 에 출처가 없습니다. 같은(또는 상위) 폴더의 CREDITS.md 에 "
                "파일 이름·제작자·원본 URL·라이선스·확인 날짜를 적거나, 개인 애셋이면 저장소에서 빼십시오.")
    return problems


def main(argv: list[str]) -> int:
    staged = git("diff", "--cached", "--name-only", "--diff-filter=ACMR")
    paths = staged if "--staged" in argv else git("ls-files") + staged
    problems = check(paths, BASE_MARKERS + local_markers())
    if problems:
        print("asset_guard: 허락되지 않은 애셋이 있습니다.")
        for line in problems:
            print("  " + line)
        return 1
    print(f"asset_guard: ok ({len(set(paths))} 파일 확인)")
    return 0


if __name__ == "__main__":
    if hasattr(sys.stdout, "reconfigure"):
        # CI 의 Windows 파이썬은 cp1252 로 출력한다 — 한글 메시지가 UnicodeEncodeError 로 죽는다.
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    sys.exit(main(sys.argv[1:]))
