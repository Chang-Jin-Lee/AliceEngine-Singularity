#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""개인 애셋이 GitHub 에 올라가는 것을 막는다.

사용자 애셋(D:/Perforce_Art 등)은 로컬 확인용으로만 쓰고 저장소에는 넣지 않는다.
.gitignore 는 이름을 아는 것만 막는다. 이 검사는 반대로 **허락된 것만** 통과시킨다:
추적되는(또는 커밋될) 바이너리 애셋은 같은 폴더나 상위 폴더의 CREDITS.md 에
파일 이름과 출처가 적혀 있어야 한다.

    python Scripts/asset_guard.py            추적 중인 파일 + 스테이지된 파일 검사
    python Scripts/asset_guard.py --staged   스테이지된 파일만 (pre-commit 용)

표준 라이브러리만 쓴다.
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# 바이너리 애셋 확장자. 코드·문서·YAML 은 대상이 아니다.
ASSET_EXT = {
    ".glb", ".gltf", ".vrm", ".vrma", ".fbx", ".obj", ".blend", ".bin",
    ".png", ".jpg", ".jpeg", ".tga", ".dds", ".ktx", ".ktx2", ".hdr", ".exr", ".psd", ".webp",
    ".wav", ".ogg", ".mp3", ".flac",
    ".mp4", ".webm", ".mov", ".gif",
    ".ttf", ".otf",
}
# 문서용 이미지처럼 애셋이 아닌 경로. 여기도 개인 애셋은 넣지 않는다 — 렌더 스크린샷만.
EXEMPT_PREFIX = ("Wiki/public/", "Docs/images/", "Games/_Media/")

# 이 문자열이 경로에 있으면 무조건 실패한다 (로컬 원본 폴더 이름).
FORBIDDEN_MARKERS = ("Perforce_Art", "AstraCharacter", "GooEndfield", "LocalAssets.yaml", ".local/")


def git(*args: str) -> list[str]:
    out = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, encoding="utf-8")
    return [line.strip() for line in out.stdout.splitlines() if line.strip()]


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


def check(paths: list[str]) -> list[str]:
    problems = []
    for p in sorted(set(paths)):
        posix = p.replace("\\", "/")
        if any(m in posix for m in FORBIDDEN_MARKERS):
            problems.append(f"{posix}: 로컬 전용 애셋 경로입니다. 저장소에 넣지 마십시오 (git rm --cached).")
            continue
        if Path(posix).suffix.lower() not in ASSET_EXT:
            continue
        if posix.startswith(EXEMPT_PREFIX):
            continue
        if not (ROOT / posix).exists():
            continue  # 삭제 스테이지
        if Path(posix).name not in credits_for(Path(posix)):
            problems.append(
                f"{posix}: CREDITS.md 에 출처가 없습니다. 같은(또는 상위) 폴더의 CREDITS.md 에 "
                "파일 이름·제작자·원본 URL·라이선스·확인 날짜를 적거나, 개인 애셋이면 저장소에서 빼십시오.")
    return problems


def main(argv: list[str]) -> int:
    staged = git("diff", "--cached", "--name-only", "--diff-filter=ACMR")
    paths = staged if "--staged" in argv else git("ls-files") + staged
    problems = check(paths)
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
