#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: MIT
"""백로그 상태를 집계한다.

여러 컴퓨터에서 동시에 작업하는 구조에서, 어느 작업이 잡혀 있는지를 아는 것이
충돌을 막는 유일한 장치다. 손으로 갱신하는 표는 반드시 틀린다.

    python Scripts/backlog.py            # 작업 목록과 요약
    python Scripts/backlog.py --json     # 기계용
    python Scripts/backlog.py --write    # Agents/README.md 의 표를 다시 쓴다
    python Scripts/backlog.py --check    # 표가 최신인지 (CI 용). 어긋나면 1

`진행중` 이 오래된 작업은 경고만 한다. 버려진 것인지는 사람이 커밋 로그를 보고 판단한다.
"""
import argparse
import datetime
import json
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BACKLOG = ROOT / "Agents" / "Backlog"
README = ROOT / "Agents" / "README.md"
AGENTS = ["alice", "sidney", "monday", "chrono", "seeho"]
STATES = ["대기", "진행중", "리뷰", "완료"]

# 표는 이 두 표지 사이에만 쓴다. 표지 밖의 손글씨(병합 기록 같은 것)는 건드리지 않는다.
TABLE_BEGIN = "<!-- backlog:begin: python Scripts/backlog.py --write 가 만든다. 손으로 고치지 마십시오 -->"
TABLE_END = "<!-- backlog:end -->"
BEGIN_RE = re.compile(r"^<!-- backlog:begin\b.*-->$", re.MULTILINE)
END_RE = re.compile(r"^<!-- backlog:end -->$", re.MULTILINE)

STALE_DAYS = 7


def use_safe_stdout():
    # 한국어 Windows 에서 파이프로 받으면 stdout 이 cp949 다. 제목의 '—' 하나로
    # UnicodeEncodeError 가 나 집계 전체가 죽었다. 인코딩은 그대로 두고(받는 쪽도
    # cp949 로 읽는다) 표현 못 하는 글자만 '?' 로 바꾼다.
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(errors="replace")
        except (AttributeError, ValueError):
            pass


def parse_task(path):
    text = path.read_text(encoding="utf-8")

    def field(name, default=""):
        m = re.search(r"^{}:\s*(.+)$".format(name), text, re.MULTILINE)
        return m.group(1).strip() if m else default

    title = ""
    m = re.search(r"^#\s+(\S+)\s+·\s+(.+)$", text, re.MULTILINE)
    if m:
        title = m.group(2).strip()
    return {
        "id": path.stem,
        "agent": path.parent.name,
        "title": title,
        "status": field("상태", "대기"),
        "size": field("크기", "?"),
        "deps": field("선행", "없음"),
        "owner": field("담당", "-"),
        "path": str(path.relative_to(ROOT)).replace("\\", "/"),
    }


def collect():
    tasks = []
    for agent in AGENTS:
        directory = BACKLOG / agent
        if not directory.is_dir():
            continue
        for path in sorted(directory.glob("*.md")):
            tasks.append(parse_task(path))
    return tasks


def summarize(tasks):
    table = {a: {s: 0 for s in STATES} for a in AGENTS}
    for t in tasks:
        if t["agent"] in table and t["status"] in table[t["agent"]]:
            table[t["agent"]][t["status"]] += 1
    return table


def render_table(table):
    lines = [TABLE_BEGIN,
             "| 에이전트 | " + " | ".join(STATES) + " |",
             "|---|" + "---|" * len(STATES)]
    for agent in AGENTS:
        counts = " | ".join(str(table[agent][s]) for s in STATES)
        lines.append("| [{}](Backlog/{}) | {} |".format(agent.capitalize(), agent, counts))
    lines.append(TABLE_END)
    return "\n".join(lines)


def find_table(readme):
    """README 안의 표 구간 (시작, 끝) 을 돌려준다. 표지가 없으면 None."""
    begin = BEGIN_RE.search(readme)
    if not begin:
        return None
    end = END_RE.search(readme, begin.end())
    if not end:
        return None
    return begin.start(), end.end()


# ── 진행중 기간 ──────────────────────────────────────────────────────────────

def git(*args):
    try:
        out = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if out.returncode != 0:
        return None
    return out.stdout.decode("utf-8", errors="replace").strip()


def claimed_since(path):
    """`상태:` 줄이 마지막으로 바뀐 커밋의 작성 시각.

    작성 시각(author date)을 쓰는 이유: 리베이스나 병합을 거쳐도 남는 것은 그것이고,
    '언제 잡았나'에 가까운 것도 그것이다. 커밋하지 않은 상태 변경은 지금 잡은 것으로 본다.
    """
    rel = str(path.relative_to(ROOT)).replace("\\", "/")
    # --quiet 는 판 git 에 따라 -G 를 무시하고 아무 변경에나 1 을 낸다. 이름 출력으로 본다.
    if git("diff", "HEAD", "--name-only", "-G", "^상태:", "--", rel):
        return datetime.datetime.now(datetime.timezone.utc)
    stamp = git("log", "-1", "--format=%aI", "-G", "^상태:", "--", rel)
    if not stamp:
        return None
    return datetime.datetime.fromisoformat(stamp)


def stale_tasks(tasks, days, now=None):
    """(경고 목록, 기간을 못 잰 이유 또는 None)."""
    active = [t for t in tasks if t["status"] == "진행중"]
    if not active:
        return [], None
    if git("rev-parse", "--git-dir") is None:
        return [], "git 저장소가 아니라 진행중 기간을 잴 수 없다"
    if git("rev-parse", "--is-shallow-repository") == "true":
        # 얕은 클론에서는 경계 커밋이 파일 전체를 '추가'한 것으로 보여 날짜가 틀린다.
        # 틀린 날짜로 조용히 통과시키느니 못 잰다고 말한다.
        return [], "얕은 클론이라 진행중 기간을 잴 수 없다 (CI 는 fetch-depth: 0 이 필요하다)"
    now = now or datetime.datetime.now(datetime.timezone.utc)
    stale = []
    for t in active:
        since = claimed_since(ROOT / t["path"])
        if since is None:
            continue
        t["since"] = since.isoformat()
        age = (now - since).days
        if age >= days:
            stale.append((t, age))
    return stale, None


def report_stale(stale, reason, days):
    ci = os.environ.get("GITHUB_ACTIONS") == "true"
    if reason:
        print(("::warning::" if ci else "경고: ") + reason)
    for t, age in stale:
        msg = "{} 가 {}일째 진행중이다 (담당: {}). 버려진 것일 수 있다. " \
              "git log -- {} 로 확인하라".format(t["id"], age, t["owner"], t["path"])
        if ci:
            print("::warning file={},title=진행중 {}일 이상::{}".format(t["path"], days, msg))
        else:
            print("경고: " + msg)


# ── 명령 ────────────────────────────────────────────────────────────────────

def unknown_states(tasks):
    return [t for t in tasks if t["status"] not in STATES]


def cmd_write(table):
    readme = README.read_text(encoding="utf-8")
    span = find_table(readme)
    if span is None:
        print("Agents/README.md 에 표지가 없다: '{}' ... '{}'".format(TABLE_BEGIN, TABLE_END),
              file=sys.stderr)
        print("힌트: 표를 둘 자리에 두 줄을 넣고 다시 돌려라.", file=sys.stderr)
        return 1
    updated = readme[:span[0]] + render_table(table) + readme[span[1]:]
    if updated != readme:
        README.write_text(updated, encoding="utf-8", newline="\n")
        print("Agents/README.md 의 표를 갱신했다.")
    else:
        print("Agents/README.md 의 표는 이미 최신이다.")
    return 0


def cmd_check(tasks, table):
    failed = False
    bad = unknown_states(tasks)
    if bad:
        failed = True
        print("알 수 없는 상태가 있다 (집계에서 빠진다):", file=sys.stderr)
        for t in bad:
            print("  {}: '상태: {}'. {} 중 하나여야 한다".format(
                t["path"], t["status"], " | ".join(STATES)), file=sys.stderr)

    readme = README.read_text(encoding="utf-8")
    span = find_table(readme)
    expected = render_table(table)
    if span is None:
        failed = True
        print("Agents/README.md 에 백로그 표지가 없다.", file=sys.stderr)
        print("힌트: '{}' 와 '{}' 두 줄을 넣고 python Scripts/backlog.py --write".format(
            TABLE_BEGIN, TABLE_END), file=sys.stderr)
    else:
        actual = readme[span[0]:span[1]].replace("\r\n", "\n")
        if actual != expected:
            failed = True
            print("Agents/README.md 의 백로그 표가 실제와 다르다:", file=sys.stderr)
            have = actual.split("\n")
            for line in expected.split("\n"):
                if line not in have:
                    print("  기대: " + line, file=sys.stderr)
            want = expected.split("\n")
            for line in have:
                if line not in want:
                    print("  실제: " + line, file=sys.stderr)
            print("힌트: python Scripts/backlog.py --write 를 돌리고 커밋하라.", file=sys.stderr)

    stale, reason = stale_tasks(tasks, STALE_DAYS)
    report_stale(stale, reason, STALE_DAYS)

    if failed:
        return 1
    print("백로그 표가 최신이다.")
    return 0


def cmd_list(tasks, table):
    width = max(len(t["id"]) for t in tasks) if tasks else 8
    for agent in AGENTS:
        rows = [t for t in tasks if t["agent"] == agent]
        if not rows:
            continue
        print("\n{}".format(agent.capitalize()))
        for t in rows:
            print("  {:<{}}  {:<4}  {:<3}  {}".format(
                t["id"], width, t["status"], t["size"], t["title"]))

    print("\n요약")
    for agent in AGENTS:
        counts = table[agent]
        print("  {:<8} ".format(agent.capitalize()) + "  ".join(
            "{} {}".format(s, counts[s]) for s in STATES))

    stale, reason = stale_tasks(tasks, STALE_DAYS)
    if stale or reason:
        print()
        report_stale(stale, reason, STALE_DAYS)
    return 0


def main():
    use_safe_stdout()
    parser = argparse.ArgumentParser()
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--json", action="store_true")
    mode.add_argument("--write", action="store_true",
                      help="Agents/README.md 의 표를 실제 상태로 다시 쓴다")
    mode.add_argument("--check", action="store_true",
                      help="Agents/README.md 의 표가 최신인지 검사한다")
    args = parser.parse_args()

    tasks = collect()
    table = summarize(tasks)

    if args.json:
        stale_tasks(tasks, STALE_DAYS)  # 진행중 작업에 since 를 채운다
        print(json.dumps({"tasks": tasks, "summary": table},
                         ensure_ascii=False, indent=2))
        return 0
    if args.write:
        return cmd_write(table)
    if args.check:
        return cmd_check(tasks, table)
    return cmd_list(tasks, table)


if __name__ == "__main__":
    sys.exit(main())
