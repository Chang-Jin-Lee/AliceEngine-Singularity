#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Forge — 허브 PC(두뇌)와 노트북 w1(팔다리)이 엔진·게임 작업을 주고받는 도구.

표준 라이브러리만 쓴다. 엔진 빌드와 무관하고, 이 파일 하나만 있으면 된다.

  python Tools/Forge/forge.py status
  python Tools/Forge/forge.py ask "질문"                      # 비어 있는 Qwen 에게 (허브가 바쁘면 w1)
  python Tools/Forge/forge.py ask --to=hub --image=a.png "이 화면에서 이상한 점?"
  python Tools/Forge/forge.py w1 sync                         # w1 에 지금 커밋(push 된 것)을 받는다
  python Tools/Forge/forge.py w1 build
  python Tools/Forge/forge.py w1 verify
  python Tools/Forge/forge.py w1 shot Games/PuddingBrake --replay="Drive*70" --out=shot.png

규칙 (Docs/superpowers/specs/2026-12-14-games-forge-design.md 5장):
- 허브 Qwen 은 /api/chat/active 가 비어 있을 때만 직접 부른다. 영상·게임 공장 턴을 끊지 않기 위해서다.
- w1 Qwen 은 허브 앱의 원격 모델 연결로 부른다. w1 의 API 키는 w1·앱 밖으로 나오지 않는다.
- 모델을 내리거나 올리거나 바꾸지 않는다. 그런 엔드포인트는 이 파일에 없다.
- w1 작업 폴더는 C:\\AliceForge\\AliceEngine-Singularity. 공개 저장소를 받으므로 개인 애셋은 w1 에 가지 않는다.
"""
from __future__ import annotations

import argparse
import base64
import json
import os
import re
import secrets
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from urllib.parse import urlparse

# 기기별 설정은 저장소 밖(~/.alice-forge.json)에 둔다. 공개 저장소에 내부 연결 ID·호스트를 적지 않는다.
#   {"hub": "http://127.0.0.1:47831", "hub_model": "...", "w1_host": "<ssh 별칭>",
#    "w1_connection": "<허브 앱의 원격 모델 연결 ID>", "w1_model": "<그 연결의 모델 ID>"}
# 환경 변수 ALICE_FORGE_<대문자 키> 가 있으면 그것이 이긴다.
def _config() -> dict:
    f = Path.home() / ".alice-forge.json"
    try:
        return json.loads(f.read_text(encoding="utf-8")) if f.exists() else {}
    except ValueError:
        raise SystemExit(f"forge.config.invalid: {f} 가 JSON 이 아니다")


_CFG = _config()


def setting(key: str, default: str = "") -> str:
    return os.environ.get("ALICE_FORGE_" + key.upper(), _CFG.get(key, default))


HUB = setting("hub", "http://127.0.0.1:47831")
HUB_MODEL = setting("hub_model", "qwen4-35b-a3b-ud-q5_k_xl")
W1_HOST = setting("w1_host", "w1")
W1_REMOTE = {"connectionId": setting("w1_connection"), "modelId": setting("w1_model")}
W1_ROOT = r"C:\AliceForge"
W1_MAX_CHARS = 16000
W1_REPO = W1_ROOT + r"\AliceEngine-Singularity"
REPO_URL = "https://github.com/Chang-Jin-Lee/AliceEngine-Singularity.git"
ROOT = Path(__file__).resolve().parents[2]

SYSTEM = ("You are a senior game-engine engineer reviewing work on AliceEngine-Singularity, a zero-dependency "
          "C++20 engine whose games are YAML documents. Answer in Korean, concretely and briefly. "
          "If you are unsure, say so instead of guessing.")


def say(*a) -> None:
    print(*a, flush=True)


# ── 허브 ────────────────────────────────────────────────────────────────

def _hub(method: str, path: str, body=None, timeout: float = 30, auth: bool = False):
    headers = {"content-type": "application/json"}
    host = urlparse(HUB).hostname or ""
    if host not in ("127.0.0.1", "localhost", "::1"):
        # 허브 앱 API 는 이 PC 안에서만 쓴다. 설정 실수로 키·대화가 다른 기기로 평문 전송되지 않게 막는다.
        raise SystemExit(f"forge.hub.not_local: 허브 주소 '{HUB}' 가 이 PC(127.0.0.1)가 아니다 — 보내지 않는다")
    if auth:
        key = os.environ.get("STRATA_API_KEY")
        if not key:
            raise SystemExit("forge.hub.no_key: STRATA_API_KEY 가 없다 — 허브 Strata 앱 설정의 API 키를 환경 변수로 넣어라")
        headers["authorization"] = "Bearer " + key
    data = json.dumps(body, ensure_ascii=False).encode() if body is not None else None
    return urllib.request.urlopen(urllib.request.Request(HUB + path, data=data, method=method, headers=headers),
                                  timeout=timeout)


def hub_active_turns() -> list[str] | None:
    """허브 앱에서 지금 돌고 있는 턴 id. 앱이 꺼져 있으면 None."""
    try:
        with _hub("GET", "/api/chat/active", timeout=5) as r:
            d = json.loads(r.read() or b"{}")
        return [str(t.get("chatId") or "") for t in d.get("turns") or []]
    except (OSError, urllib.error.URLError, ValueError):
        return None


def ask_hub(prompt: str, image: Path | None, max_tokens: int) -> str:
    content: list | str = prompt
    if image:
        b64 = base64.b64encode(image.read_bytes()).decode()
        mime = "image/png" if image.suffix.lower() == ".png" else "image/jpeg"
        content = [{"type": "text", "text": prompt},
                   {"type": "image_url", "image_url": {"url": f"data:{mime};base64,{b64}"}}]
    body = {"model": HUB_MODEL, "max_tokens": max_tokens, "temperature": 0.3,
            "messages": [{"role": "system", "content": SYSTEM}, {"role": "user", "content": content}]}
    with _hub("POST", "/v1/chat/completions", body, timeout=900, auth=True) as r:
        d = json.loads(r.read())
    return d["choices"][0]["message"]["content"]


def ask_w1(prompt: str, timeout_s: float = 900) -> str:
    """허브 앱의 원격 모델 연결(w1 Qwen)로 한 턴. 도구는 전부 거절하고 질문은 건너뛴다 — 답만 받는다."""
    if not W1_REMOTE["connectionId"] or not W1_REMOTE["modelId"]:
        raise SystemExit("forge.w1.no_connection: ~/.alice-forge.json 에 w1_connection·w1_model 을 적어라 "
                         "(허브 Strata 앱 설정 → 모델 연결에서 확인)")
    chat_id = "s_aliceforge_" + secrets.token_hex(4)
    # 앱 에이전트는 도구로 파일을 찾으려 든다(전부 거절된다). 코드는 본문에 있다고 못 박는다.
    # 또 w1 모델은 맥락이 작아 긴 본문을 요약해 버린다(2026-12-14: 40KB 를 보냈더니 "파일을 못 찾았다").
    if len(prompt) > W1_MAX_CHARS:
        raise SystemExit(f"forge.w1.too_long: 질문이 {len(prompt)}자다. w1 은 {W1_MAX_CHARS}자 이하로 나눠 묻거나, "
                         "허브가 비었을 때 --to=hub 로 물어라")
    note = "도구를 쓰지 마라. 필요한 코드와 자료는 전부 이 메시지 안에 있다.\n\n"
    body = {"sessionId": chat_id, "message": SYSTEM + "\n" + note + prompt, "mode": "manual",
            "thinking": "Low", "history": [], "remoteModel": W1_REMOTE}
    text, error = [], None
    t0 = time.time()
    with _hub("POST", "/api/chat/stream", body, timeout=timeout_s) as resp:
        for raw in resp:
            line = raw.strip()
            if not line:
                continue
            try:
                f = json.loads(line)
            except ValueError:
                continue
            kind = f.get("type")
            if kind in ("text-delta", "delta", "text") and isinstance(f.get("text") or f.get("delta"), str):
                text.append(f.get("text") or f.get("delta"))
            elif kind == "agent-question" and f.get("callId"):
                _hub("POST", "/api/chat/answer", {"sessionId": chat_id, "callId": f["callId"], "skip": True}).close()
            elif kind == "agent-tool" and (f.get("tool") or {}).get("state") == "proposed":
                _hub("POST", "/api/chat/approval",
                     {"sessionId": chat_id, "toolId": f["tool"]["id"], "decision": "deny"}).close()
            elif kind == "error":
                error = str(f.get("message") or f.get("code") or "error")
            elif kind == "done":
                break
            if time.time() - t0 > timeout_s:
                _hub("POST", "/api/chat/stop", {"sessionId": chat_id}).close()
                error = error or "timeout"
                break
    if error and not text:
        raise SystemExit(f"forge.w1.error: {error}")
    return "".join(text)


def cmd_ask(a) -> int:
    # stdin 은 바이트로 받아 UTF-8 로 푼다. Windows 의 sys.stdin 은 로캘 코드 페이지(cp949)로 풀어
    # 한글이 서로게이트로 깨지고 json.dumps(...).encode() 에서 죽었다.
    prompt = a.prompt if a.prompt != "-" else sys.stdin.buffer.read().decode("utf-8", errors="replace")
    if a.file:
        for f in a.file:
            p = Path(f)
            prompt += f"\n\n--- {p.as_posix()} ---\n" + p.read_text(encoding="utf-8", errors="replace")
    to = a.to
    if to == "auto":
        active = hub_active_turns()
        to = "hub" if active == [] else "w1"
        if a.image and to == "w1":
            say("forge.ask.vision_busy: 허브가 바쁘다(공장 턴 진행 중). 그림 검수는 허브만 된다 — 나중에 다시 하거나 --to=hub 로 강제")
            return 2
    if to == "hub":
        active = hub_active_turns()
        if active and not a.force:
            say(f"forge.ask.hub_busy: 허브에서 공장 턴 {len(active)}개가 돈다. 끊지 않으려면 --to=w1, 꼭 필요하면 --force")
            return 2
        out = ask_hub(prompt, Path(a.image) if a.image else None, a.max_tokens)
    else:
        out = ask_w1(prompt)
    say(f"[{to}]")
    say(out.strip())
    return 0


# ── w1 ─────────────────────────────────────────────────────────────────

def w1_ps(script: str, timeout: float = 1800) -> tuple[int, str]:
    """w1 에서 PowerShell 스크립트를 stdin 으로 돌린다(인자 따옴표 문제를 피한다)."""
    p = subprocess.run(["ssh", W1_HOST, "pwsh -NoProfile -NonInteractive -Command -"], input=script.encode("utf-8"),
                       capture_output=True, timeout=timeout)
    out = (p.stdout + p.stderr).decode("utf-8", errors="replace")
    noise = ("post-quantum", "store now", "upgraded", "pq.html")
    out = "\n".join(l for l in out.splitlines() if not any(n in l.lower() for n in noise))
    return p.returncode, out


def local_head() -> str:
    head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    pushed = subprocess.run(["git", "branch", "-r", "--contains", head], cwd=ROOT, capture_output=True,
                            text=True).stdout.strip()
    if not pushed:
        raise SystemExit(f"forge.w1.unpushed: {head[:8]} 이 아직 push 되지 않았다. w1 은 GitHub 에서 받으므로 먼저 push 하라")
    return head


PS_PRELUDE = r"""
$ErrorActionPreference = 'Stop'
$OutputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
"""


def ps_quote(text: str) -> str:
    """PowerShell 작은따옴표 문자열. 안의 ' 는 '' 로."""
    return "'" + text.replace("'", "''") + "'"


SAFE_REF = re.compile(r"[0-9A-Za-z][0-9A-Za-z._/-]{0,99}")
SAFE_GAME = re.compile(r"Games/[0-9A-Za-z._-]+")


def resolve_ref(ref: str | None) -> str:
    """허브에서 커밋 SHA 로 바꾼다. w1 에는 같은 이름의 로컬 브랜치가 없을 수 있다
    (예전엔 'git checkout --detach monday/…' 가 w1 에서 실패했는데도 다음 줄이 성공해 옛 코드로 검증했다)."""
    if ref is None:
        return local_head()
    if not SAFE_REF.fullmatch(ref):
        raise SystemExit(f"forge.w1.bad_ref: '{ref}' 는 커밋·브랜치 이름이 아니다")
    for cand in (f"origin/{ref}", ref):
        p = subprocess.run(["git", "rev-parse", "--verify", "--quiet", cand + "^{commit}"], cwd=ROOT,
                           capture_output=True, text=True)
        if p.returncode == 0:
            sha = p.stdout.strip()
            pushed = subprocess.run(["git", "branch", "-r", "--contains", sha], cwd=ROOT, capture_output=True,
                                    text=True).stdout.strip()
            if not pushed:
                raise SystemExit(f"forge.w1.unpushed: {sha[:8]} 이 아직 push 되지 않았다. 먼저 push 하라")
            return sha
    raise SystemExit(f"forge.w1.unknown_ref: '{ref}' 를 허브 저장소에서 찾지 못했다 (git fetch 했는가?)")


def w1_sync(ref: str | None) -> int:
    sha = resolve_ref(ref)
    # 네이티브 명령 실패는 pwsh 의 ErrorActionPreference 로 멈추지 않는다 → $LASTEXITCODE 를 매번 본다.
    code, out = w1_ps(PS_PRELUDE + rf"""
New-Item -ItemType Directory -Force '{W1_ROOT}' | Out-Null
if (-not (Test-Path '{W1_REPO}\.git')) {{ git clone --quiet '{REPO_URL}' '{W1_REPO}'; if ($LASTEXITCODE) {{ exit 1 }} }}
Set-Location '{W1_REPO}'
git fetch --quiet origin
if ($LASTEXITCODE) {{ Write-Output 'forge.w1.fetch_failed'; exit 1 }}
git checkout --quiet --detach {sha}
if ($LASTEXITCODE) {{ Write-Output 'forge.w1.checkout_failed: 작업 폴더에 고친 파일이 있는지 보라 (git status)'; exit 1 }}
$head = (git rev-parse HEAD).Trim()
if ($head -ne '{sha}') {{ Write-Output "forge.w1.wrong_head: $head"; exit 1 }}
git log --oneline -1
""", timeout=600)
    say(out.strip())
    return code


def w1_build() -> int:
    t0 = time.time()
    code, out = w1_ps(PS_PRELUDE + rf"""
Set-Location '{W1_REPO}'
& ./Scripts/build.ps1 *>&1 | Select-Object -Last 15
exit $LASTEXITCODE
""", timeout=3600)
    say(out.strip())
    say(f"w1 build: exit {code}, {time.time() - t0:.0f}s")
    return code


def w1_verify() -> int:
    code, out = w1_ps(PS_PRELUDE + rf"""
Set-Location '{W1_REPO}'
& ./Scripts/verify.ps1 -SkipBuild *>&1 | Select-Object -Last 20
exit $LASTEXITCODE
""", timeout=3600)
    say(out.strip())
    return code


def w1_shot(game: str, replay: str, until: str, out_path: Path) -> int:
    game = game.replace("\\", "/").rstrip("/")
    if not SAFE_GAME.fullmatch(game):
        raise SystemExit(f"forge.w1.bad_game: '{game}' — Games/<이름> 형식이어야 한다")
    remote = rf"{W1_ROOT}\shot-{secrets.token_hex(3)}.png"
    args = [ps_quote(game), ps_quote(f"--shot={remote}")]
    if replay:
        args.append(ps_quote("--replay=" + replay))
    if until:
        args.append(ps_quote("--until=" + until))
    code, out = w1_ps(PS_PRELUDE + rf"""
Set-Location '{W1_REPO}'
& ./build/bin/AlicePlayer.exe {' '.join(args)} | Out-Host
exit $LASTEXITCODE
""", timeout=600)
    say(out.strip())
    if code != 0:
        return code
    p = subprocess.run(["scp", "-q", f"{W1_HOST}:{remote.replace(chr(92), '/')}", str(out_path)], capture_output=True)
    w1_ps(f"Remove-Item -Force '{remote}'", timeout=60)
    if p.returncode != 0:
        say(p.stderr.decode(errors="replace"))
        return p.returncode
    say(f"w1 shot -> {out_path}")
    return 0


def cmd_w1(a) -> int:
    if a.action == "sync":
        return w1_sync(a.ref)
    if a.action == "build":
        return w1_build()
    if a.action == "verify":
        return w1_verify()
    if a.action == "shot":
        if not a.game:
            raise SystemExit("forge.w1.shot: 게임 폴더를 주라. 예) w1 shot Games/PuddingBrake --out=a.png")
        return w1_shot(a.game, a.replay or "", a.until or "", Path(a.out or "w1-shot.png"))
    if a.action == "all":
        for step in (lambda: w1_sync(a.ref), w1_build, w1_verify):
            if (rc := step()) != 0:
                return rc
        return 0
    raise SystemExit(f"알 수 없는 w1 동작: {a.action}")


def cmd_status(_a) -> int:
    active = hub_active_turns()
    say("hub app:", "꺼짐/응답 없음" if active is None else f"응답함, 진행 중 턴 {len(active)}개 {active}")
    code, out = w1_ps(rf"""
$c = Test-Path '{W1_REPO}\.git'
"w1 reachable; repo cloned: $c"
if ($c) {{ Set-Location '{W1_REPO}'; git log --oneline -1 }}
""", timeout=60)
    say(out.strip() if code == 0 else f"w1: ssh 실패 ({code}) {out.strip()[-200:]}")
    return 0


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(prog="forge", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status")
    ask = sub.add_parser("ask")
    ask.add_argument("prompt", help="질문. '-' 면 stdin")
    ask.add_argument("--to", choices=["auto", "hub", "w1"], default="auto")
    ask.add_argument("--image")
    ask.add_argument("--file", action="append", help="질문 뒤에 붙일 파일(여러 번)")
    ask.add_argument("--max-tokens", type=int, default=2048)
    ask.add_argument("--force", action="store_true", help="허브가 바빠도 허브에 묻는다(공장 턴과 칸을 나눈다)")
    w1 = sub.add_parser("w1")
    w1.add_argument("action", choices=["sync", "build", "verify", "shot", "all"])
    w1.add_argument("game", nargs="?")
    w1.add_argument("--ref")
    w1.add_argument("--replay")
    w1.add_argument("--until")
    w1.add_argument("--out")
    a = ap.parse_args()
    return {"status": cmd_status, "ask": cmd_ask, "w1": cmd_w1}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
