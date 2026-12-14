"""Autopilot — 백로그 작업을 로컬 Qwen 이 단계별로 구현하고, 막히면 Claude Opus → Fable → 사람 순으로 올린다.

    python Tools/Forge/autopilot.py run MON-09          # 계속 돈다 (STOP 파일로 멈춤)
    python Tools/Forge/autopilot.py once MON-09         # 한 단계만
    python Tools/Forge/autopilot.py accounts            # 지금 쓸 수 있는 Claude 계정

원칙 (사용자 2026-12-14):
- 일은 Qwen(허브·노트북 w1)이 한다. 허브 Qwen 은 Strata 공장 턴이 없을 때만 쓴다.
- 합격 판정은 기계가 한다: 빌드 · 테스트 필터 · verify. Qwen 의 리뷰는 참고일 뿐 합격을 정하지 않는다.
- 막히면(반복 상한) Claude Opus 가 같은 작업 트리에서 고친다 → 그래도 안 되면 Fable → 그래도 안 되면 사람에게 알림.
- Claude 계정은 하모니 사용량(usage-cache.json)으로 고르고 계정별 주간 상한을 넘기지 않는다. 상한에 걸리면 기다린다(우회 없음).
- 계정·알림 주소는 ~/.alice-forge.json 의 "autopilot" 에만 둔다(공개 저장소에 넣지 않는다).
- main 에 직접 푸시하지 않는다. 작업 브랜치의 별도 worktree 에서만 커밋·푸시한다.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import forge  # noqa: E402  (같은 폴더)

for _s in (sys.stdout, sys.stderr):   # 예약 작업·cp949 콘솔에서 로그 출력이 죽지 않게
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError):
        pass

STATE = Path(os.environ.get("ALICE_AUTOPILOT_HOME", r"C:\AliceForge\autopilot"))
STRIP = ("ANTHROPIC_BASE_URL", "ANTHROPIC_AUTH_TOKEN", "ANTHROPIC_API_KEY")
LIMIT_RE = re.compile(r"(usage|weekly|daily|session|rate) limit|limit reached|hit your \w* ?limit|\b429\b|overloaded", re.I)
QWEN_ITERS = 4          # 단계마다 Qwen 이 고칠 기회
CLAUDE_DAY_CAP = 16     # 하루 Claude 호출 상한(전 계정 합)
MARGIN = 2              # 상한보다 이만큼 아래에서 멈춘다(사용량 파일이 몇 분 늦을 수 있다)
STALE_MIN = 90          # 사용량 파일이 이보다 오래면 Claude 를 부르지 않는다
PROMPT_MAX = 15000      # w1 Qwen 은 이보다 길면 요약하다 망가진다(MON-08 경험)


# ── 기록 ────────────────────────────────────────────────────────────────
def now_iso() -> str:
    return datetime.now(timezone.utc).astimezone().isoformat(timespec="seconds")


def log(event: str, **kw) -> None:
    STATE.mkdir(parents=True, exist_ok=True)
    rec = {"at": now_iso(), "event": event, **kw}
    with (STATE / "log.jsonl").open("a", encoding="utf-8") as f:
        f.write(json.dumps(rec, ensure_ascii=False) + "\n")
    print(f"[{rec['at'][11:19]}] {event} " + " ".join(f"{k}={str(v)[:120]}" for k, v in kw.items()), flush=True)


def load_state() -> dict:
    try:
        return json.loads((STATE / "state.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def save_state(s: dict) -> None:
    STATE.mkdir(parents=True, exist_ok=True)
    (STATE / "state.json").write_text(json.dumps(s, ensure_ascii=False, indent=1), encoding="utf-8")


def cfg() -> dict:
    return forge._config().get("autopilot", {})


# ── Claude 계정 (strata-factory/factory/advisor.py 의 규칙을 옮김) ────────────────
def usage() -> dict:
    path = cfg().get("usage_cache", str(Path.home() / ".claude-harmony" / "usage-cache.json"))
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))["accounts"]
    except (OSError, ValueError, KeyError):
        return {}


def _age_min(iso: str | None) -> float:
    try:
        return (time.time() - datetime.fromisoformat(iso).timestamp()) / 60 if iso else 1e9
    except ValueError:
        return 1e9


RESET_RELEASE_MIN = 120


def _reset_release(account: dict, u: dict) -> bool:
    """주간 리셋 2시간 전이면 상한을 푼다 — 어차피 리셋되면 사라질 몫이라서(사용자 규칙 2026-12-14).
    단 계정 설정에 "reset_release": false 가 있으면(ckdwls525) 리셋 직전에도 상한을 지킨다."""
    if account.get("reset_release", True) is False:
        return False
    try:
        left = (datetime.fromisoformat(u["sevenDayResetsAt"]).timestamp() - time.time()) / 60
    except (KeyError, TypeError, ValueError):
        return False
    return 0 < left <= RESET_RELEASE_MIN


def account_status() -> list[dict]:
    """[{label, config_dir, week, cap, five, ok, why}] — 쓸 수 있는 계정이 앞에, 남은 여유가 큰 순."""
    use, out = usage(), []
    for a in cfg().get("accounts", []):
        u = use.get(a["label"], {})
        week, five, cap = u.get("sevenDayPercent"), u.get("fiveHourPercent"), a.get("week_cap", 30)
        why = ""
        if week is None:
            why = "사용량 모름"
        elif _age_min(u.get("fetchedAtUtc")) > STALE_MIN:
            why = f"사용량이 {int(_age_min(u.get('fetchedAtUtc')))}분 묵음"
        elif week >= cap - MARGIN and not _reset_release(a, u):
            why = f"주간 {week}% ≥ 상한 {cap}%-{MARGIN} (리셋 {str(u.get('sevenDayResetsAt'))[:16]})"
        elif five is not None and five >= 90:
            why = f"5시간 {five}% (리셋 {str(u.get('fiveHourResetsAt'))[:16]})"
        released = not why and week is not None and _reset_release(a, u)
        out.append({**a, "week": week, "cap": 100 if released else cap, "five": five,
                    "ok": not why, "why": why, "released": released,
                    "room": ((100 if released else cap) - (week or 0)) if not why else -1})
    return sorted(out, key=lambda a: -a["room"])


def claude_calls_today(state: dict) -> int:
    today = datetime.now().strftime("%Y-%m-%d")
    return sum(1 for c in state.get("claude_calls", []) if c.startswith(today))


def ask_claude(prompt: str, cwd: Path, model: str, fable: bool = False) -> tuple[bool, str]:
    """claude -p 를 상한 아래 계정으로 부른다. (성공, 마지막 응답 글) — 쓸 계정이 없으면 (False, 이유)."""
    state = load_state()
    if claude_calls_today(state) >= CLAUDE_DAY_CAP:
        return False, f"오늘 Claude 호출 상한 {CLAUDE_DAY_CAP} 도달"
    pool = account_status()
    if fable:
        fl = cfg().get("fable", {}).get("label")
        pool = [a for a in pool if a["label"] == fl]
    usable = [a for a in pool if a["ok"]]
    if not usable:
        return False, "쓸 수 있는 계정 없음: " + "; ".join(f"{a['label']} {a['why']}" for a in pool)
    acct = usable[0]
    env = {k: v for k, v in os.environ.items() if k not in STRIP}
    env["CLAUDE_CONFIG_DIR"] = acct["config_dir"]
    cmd = ["claude", "-p", prompt, "--output-format", "json", "--model", model,
           "--permission-mode", "acceptEdits",
           "--allowedTools", "Read", "Edit", "Write", "Grep", "Glob",
           "Bash(pwsh -NoProfile -ExecutionPolicy Bypass -File ./Scripts/build.ps1)",
           "Bash(./build/bin/Alice.Tests.exe:*)", "Bash(git diff:*)", "Bash(git status:*)"]
    log("claude.call", account=acct["label"], model=model, week=acct["week"], cap=acct["cap"])
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, timeout=3600)
    except subprocess.TimeoutExpired:
        return False, "claude 시간 초과(60분)"
    state = load_state()
    state.setdefault("claude_calls", []).append(datetime.now().strftime("%Y-%m-%d %H:%M ") + acct["label"])
    state["claude_calls"] = state["claude_calls"][-200:]
    save_state(state)
    out = (p.stdout or b"").decode("utf-8", "replace")
    try:
        j = json.loads(out)
    except ValueError:
        err = (p.stderr or b"").decode("utf-8", "replace")
        return False, ("한도: " if LIMIT_RE.search(out + err) else "응답 형식 오류: ") + (out + err)[-400:]
    # 순환 방지: 실제로 상용 Claude 가 답했는지 (factory/advisor.py 와 같은 검사)
    models = json.dumps(j.get("modelUsage", {}))
    if "claude-" not in models:
        return False, "응답에 claude 모델 사용 기록이 없다(다른 모델로 새었을 수 있음)"
    return not j.get("is_error", False), str(j.get("result", ""))[-3000:]


# ── Qwen ────────────────────────────────────────────────────────────────
def ask_qwen(prompt: str) -> tuple[str, str]:
    """허브가 비어 있으면 허브, 아니면 w1. (누가, 답)."""
    prompt = prompt[:PROMPT_MAX]
    active = forge.hub_active_turns()
    if active == []:
        try:
            return "hub", forge.ask_hub(prompt, None, 8000)
        except Exception as e:  # 허브가 막 바빠졌거나 키가 없으면 w1 로
            log("qwen.hub_failed", err=type(e).__name__)
    return "w1", forge.ask_w1(prompt, timeout_s=1800)


EDIT_RE = re.compile(r"<<<FILE (?P<path>[^\n]+)\n(?P<body>.*?)\n>>>END", re.S)
BLOCK_RE = re.compile(r"<<<SEARCH\n(?P<old>.*?)\n===\n(?P<new>.*?)\n>>>REPLACE", re.S)


def apply_edits(wt: Path, text: str, allowed: list[str]) -> tuple[int, list[str]]:
    """Qwen 답의 편집 블록을 적용한다. (적용 수, 오류들). 허용 목록 밖 파일은 건드리지 않는다."""
    applied, errors = 0, []
    for m in EDIT_RE.finditer(text):
        rel = m["path"].strip().replace("\\", "/")
        if ".." in rel or not any(rel == a or rel.startswith(a.rstrip("*")) for a in allowed):
            errors.append(f"{rel}: 이 단계에서 고칠 수 있는 파일이 아니다 (허용: {', '.join(allowed)})")
            continue
        path = wt / rel
        body = m["body"]
        blocks = list(BLOCK_RE.finditer(body))
        if not blocks:   # 블록이 없으면 파일 전체(새 파일)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(body + "\n", encoding="utf-8", newline="\n")
            applied += 1
            continue
        try:
            src = path.read_text(encoding="utf-8")
        except OSError:
            errors.append(f"{rel}: 파일이 없다 — 새 파일이면 SEARCH 블록 없이 전체를 써라")
            continue
        for b in blocks:
            n = src.count(b["old"])
            if n != 1:
                errors.append(f"{rel}: SEARCH 가 {n}번 나온다(정확히 1번이어야). 앞뒤 줄을 더 넣어라:\n{b['old'][:300]}")
                continue
            src = src.replace(b["old"], b["new"], 1)
            applied += 1
        path.write_text(src, encoding="utf-8", newline="\n")
    if applied == 0 and not errors:
        errors.append("편집 블록을 찾지 못했다. 형식: <<<FILE 경로 / <<<SEARCH / 옛 줄 / === / 새 줄 / >>>REPLACE / >>>END")
    return applied, errors


# ── 작업 트리와 관문 ──────────────────────────────────────────────────────
def worktree(task: str, branch: str) -> Path:
    wt = Path(cfg().get("worktree_root", r"D:\AliceForge-wt")) / task
    if not (wt / ".git").exists():
        wt.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["git", "fetch", "-q", "origin"], cwd=forge.ROOT)
        r = subprocess.run(["git", "worktree", "add", str(wt), branch], cwd=forge.ROOT, capture_output=True, text=True)
        if r.returncode:
            raise SystemExit(f"autopilot.worktree: {r.stderr.strip()}")
    return wt


def sh(cmd: list[str], cwd: Path, timeout: int = 3600) -> tuple[int, str]:
    p = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout)
    raw = (p.stdout or b"") + (p.stderr or b"")
    try:
        return p.returncode, raw.decode("utf-8")
    except UnicodeDecodeError:   # MSVC 진단은 cp949 로 나온다
        return p.returncode, raw.decode("cp949", "replace")


def gates(wt: Path, test_filter: str) -> tuple[bool, str]:
    """빌드 → 테스트(필터, 그다음 전체). 실패면 (False, 잘라낸 로그)."""
    code, out = sh(["pwsh", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "./Scripts/build.ps1"], wt)
    if code:
        errs = [l for l in out.splitlines() if re.search(r"error|오류|warning C", l, re.I)]
        return False, "빌드 실패:\n" + "\n".join(errs[:30])[-4000:]
    exe = str(wt / "build" / "bin" / "Alice.Tests.exe")
    for args in ([f"--filter={test_filter}"] if test_filter else []) + [[]]:
        args = [args] if isinstance(args, str) else args
        code, out = sh([exe, *args], wt, timeout=900)
        m = re.search(r"(\d+) passed, (\d+) failed", out)
        if not code and args and (not m or int(m[1]) == 0):
            # 필터에 걸린 테스트가 0개면 통과가 아니다 — 새 테스트 파일이 빌드에 안 들어간 것(S1 첫 시도에서 실제로 났다)
            return False, (f"테스트 필터 '{test_filter}' 에 걸린 테스트가 0개다. 새 .cpp 를 Engine/CMakeLists.txt(소스)와 "
                           "Engine/Tests/CMakeLists.txt(테스트)에 등록했는지 확인하라")
        if code:
            fails = re.findall(r"  FAIL .*?(?=\n  (?:ok|FAIL) |\Z)", out, re.S)
            return False, f"테스트 실패 ({' '.join(args) or '전체'}):\n" + "\n".join(fails)[-4000:]
    return True, "빌드·테스트 통과"


# ── 단계 ────────────────────────────────────────────────────────────────
def load_steps(task: str) -> list[dict]:
    path = forge.ROOT / "Agents" / "Autopilot" / f"{task}.steps.json"
    return json.loads(path.read_text(encoding="utf-8"))["steps"]


def file_context(wt: Path, files: list[str], budget: int = 9000) -> str:
    parts, left = [], budget
    for rel in files:
        p = wt / rel.rstrip("*")
        if not p.is_file():
            parts.append(f"--- {rel} (새 파일)\n")
            continue
        text = p.read_text(encoding="utf-8")
        if len(text) > left:
            text = text[:left] + "\n…(잘림 — 필요한 부분은 SEARCH 로 정확히 인용하라)"
        parts.append(f"--- {rel}\n{text}")
        left -= len(text)
        if left <= 0:
            break
    return "\n".join(parts)


QWEN_RULES = """도구를 쓰지 마라. 아래 붙인 내용만 보고 답하라.
너는 C++20 게임 엔진(서드파티 0, 표준 라이브러리만) 개발자다. 규약:
- 행렬은 행 우선·행벡터: 점 변환 p' = p × M, 월드 = 지역 × 부모. glTF 열 우선 배열을 그대로 읽은 것이 곧 이 행렬이다.
- 진단은 코드·메시지·힌트를 갖는다. 경고 0 빌드(MSVC /W4 /WX). 재귀 대신 반복문.
- 테스트는 Engine/Tests 의 ALICE_TEST / ALICE_CHECK / ALICE_REQUIRE 매크로.
답은 편집 블록만. 형식(여러 개 가능):
<<<FILE 상대경로
<<<SEARCH
(파일에 정확히 한 번 나오는 기존 줄들)
===
(바꿀 줄들)
>>>REPLACE
>>>END
새 파일은 SEARCH 없이 <<<FILE 경로 다음 줄부터 전체 내용, 마지막에 >>>END."""


def run_step(task: str, step: dict, wt: Path, state: dict) -> str:
    """'done' | 'hold' | 'wait' — wait 은 계정 상한 등으로 지금은 못 함(나중에 다시)."""
    sid = step["id"]
    feedback = ""
    for it in range(1, QWEN_ITERS + 1):
        if (STATE / "STOP").exists():
            return "wait"
        prompt = (f"{QWEN_RULES}\n\n## 작업 {task} · 단계 {sid}: {step['title']}\n{step['goal']}\n\n"
                  f"고칠 수 있는 파일: {', '.join(step['files'])}\n"
                  + (f"\n## 직전 시도의 결과 (고쳐라)\n{feedback}\n" if feedback else "")
                  + f"\n## 현재 파일\n{file_context(wt, step['files'] + step.get('read', []))}")
        who, answer = ask_qwen(prompt)
        n, errors = apply_edits(wt, answer, step["files"])
        log("qwen.try", step=sid, iter=it, by=who, applied=n, errors=len(errors))
        if errors and not n:
            feedback = "\n".join(errors)
            continue
        ok, why = gates(wt, step.get("test", ""))
        log("gates", step=sid, iter=it, ok=ok, why=why[:200])
        if ok:
            return commit(task, step, wt, f"qwen({who})")
        feedback = ("\n".join(errors) + "\n" if errors else "") + why
    # Qwen 이 못 했다 → Opus → Fable
    for model, fable in ((cfg().get("opus_model", "claude-opus-5-5"), False),
                         (cfg().get("fable", {}).get("model", "claude-fable-5-2"), True)):
        prompt = (f"너는 이 저장소(AliceEngine)의 감독관이다. AGENTS.md 와 Agents/Backlog/monday/{task}.md 의 설계를 따르라.\n"
                  f"로컬 Qwen 이 단계 '{sid}: {step['title']}' 를 {QWEN_ITERS}번 시도했지만 관문을 못 넘었다.\n"
                  f"목표: {step['goal']}\n고칠 파일: {', '.join(step['files'])}\n마지막 실패:\n{feedback[-3000:]}\n\n"
                  "작업 트리에서 직접 고쳐 빌드·테스트(필터: " + step.get("test", "") + ")가 통과하게 하라. 커밋·푸시는 하지 마라. "
                  "끝에 Qwen 이 다음에 같은 실수를 안 하도록 한 문단 교훈을 써라.")
        ok, text = ask_claude(prompt, wt, model, fable=fable)
        log("claude.done", step=sid, model=model, ok=ok, text=text[:300])
        if not ok and ("계정 없음" in text or "상한" in text):
            if fable:
                break          # Fable 계정이 닫혀 있다 → 사람에게
            return "wait"      # Opus 를 부를 계정이 없다 → 리셋까지 기다린다(사용자: 우회 금지)
        g_ok, why = gates(wt, step.get("test", ""))
        if g_ok:
            lessons = state.setdefault("lessons", [])
            lessons.append(f"{sid}: {text[-600:]}")
            return commit(task, step, wt, model)
        feedback = why
    hold(task, step, feedback)
    return "hold"


def commit(task: str, step: dict, wt: Path, by: str) -> str:
    sh(["git", "add", "-A"], wt)
    msg = (f"{step.get('type', 'feat')}({step.get('area', 'asset')}): {step['title']}\n\n"
           f"Autopilot 단계 {step['id']} — 구현: {by}. 관문: 빌드·테스트 통과.\n\nAgent: Monday\nTask: {task}\n")
    p = subprocess.run(["git", "commit", "-q", "-F", "-"], cwd=wt, input=msg.encode("utf-8"), capture_output=True)
    if p.returncode:
        log("commit.failed", step=step["id"], err=(p.stdout + p.stderr).decode("utf-8", "replace")[-300:])
        return "hold"
    code, out = sh(["git", "push", "-q", "origin", "HEAD"], wt)
    log("commit", step=step["id"], by=by, pushed=code == 0)
    return "done"


# ── 사람에게 ────────────────────────────────────────────────────────────
def hold(task: str, step: dict, why: str) -> None:
    STATE.mkdir(parents=True, exist_ok=True)
    text = (f"# 사람 확인 필요 — {task} 단계 {step['id']}\n\n{now_iso()}\n\n"
            f"Qwen {QWEN_ITERS}번, Opus, Fable 모두 관문을 넘지 못했다(또는 계정 상한으로 부를 수 없었다).\n\n"
            f"## 목표\n{step['goal']}\n\n## 마지막 실패\n```\n{why[-3000:]}\n```\n\n"
            f"재개: 고친 뒤 이 파일을 지우면 다음 주기에 이어간다.\n")
    (STATE / "HOLD.md").write_text(text, encoding="utf-8")
    log("hold", task=task, step=step["id"])
    notify(f"Alice autopilot: {task} {step['id']} 막힘 — 확인 필요 ({STATE / 'HOLD.md'})")


def notify(message: str) -> None:
    """허브 PC 데스크톱 알림 + 설정된 채널. 알림이 실패해도 HOLD.md 는 남는다(조용히 멈추지 않게)."""
    log("notify", message=message)
    ps = ("[Windows.UI.Notifications.ToastNotificationManager,Windows.UI.Notifications,ContentType=WindowsRuntime]|Out-Null;"
          "$t=[Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent(1);"
          f"$t.GetElementsByTagName('text')[0].AppendChild($t.CreateTextNode({forge.ps_quote(message)}))|Out-Null;"
          "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier('Alice Autopilot')"
          ".Show([Windows.UI.Notifications.ToastNotification]::new($t))")
    subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True)
    (STATE / "notify-outbox.jsonl").open("a", encoding="utf-8").write(
        json.dumps({"at": now_iso(), "to": cfg().get("notify_to", ""), "message": message, "sent": False},
                   ensure_ascii=False) + "\n")


# ── 진입 ────────────────────────────────────────────────────────────────
def cycle(task: str) -> str:
    if (STATE / "HOLD.md").exists():
        return "hold"
    state = load_state()
    steps = load_steps(task)
    done = set(state.get("done", {}).get(task, []))
    todo = [s for s in steps if s["id"] not in done]
    if not todo:
        log("task.complete", task=task)
        return "complete"
    step = todo[0]
    wt = worktree(task, cfg().get("branches", {}).get(task, f"monday/{task}-animation"))
    log("step.start", task=task, step=step["id"], title=step["title"])
    r = run_step(task, step, wt, state)
    state = load_state()
    if r == "done":
        state.setdefault("done", {}).setdefault(task, []).append(step["id"])
    save_state(state)
    return r


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for c in ("run", "once"):
        s = sub.add_parser(c)
        s.add_argument("task")
    sub.add_parser("accounts")
    a = ap.parse_args()
    if a.cmd == "accounts":
        for x in account_status():
            print(f"{'OK ' if x['ok'] else '-- '} {x['label']:<16} 주간 {x['week']}% / 상한 {x['cap']}%  5시간 {x['five']}%  {x['why']}")
        return 0
    if a.cmd == "once":
        print(cycle(a.task))
        return 0
    while not (STATE / "STOP").exists():
        r = cycle(a.task)
        if r == "complete":
            notify(f"Alice autopilot: {a.task} 모든 단계 완료 — PR 검토 차례")
            return 0
        time.sleep({"done": 30, "wait": 1800, "hold": 600}.get(r, 300))
    log("stopped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
