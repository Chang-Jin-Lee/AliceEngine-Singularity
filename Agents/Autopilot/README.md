# Autopilot

백로그 작업을 단계(`<작업>.steps.json`)로 나눠 **로컬 Qwen 이 구현**하고, 빌드·테스트가 합격을 정한다.
막히면 Claude Opus → Fable → 사람(알림) 순. 드라이버는 `Tools/Forge/autopilot.py`.

```powershell
python Tools/Forge/autopilot.py accounts        # 쓸 수 있는 Claude 계정(하모니 사용량 기준)
python Tools/Forge/autopilot.py once MON-09     # 한 단계
python Tools/Forge/autopilot.py run MON-09      # 계속 (멈춤: C:\AliceForge\autopilot\STOP 파일)
```

- 상태·기록: `C:\AliceForge\autopilot\` (`log.jsonl`, `state.json`, 막히면 `HOLD.md` — 지우면 재개).
- 계정·상한·알림 주소는 그 PC 의 `~/.alice-forge.json` 의 `"autopilot"` 에만 둔다(저장소에 넣지 않는다).
- 작업은 `D:\AliceForge-wt\<작업>` worktree 의 작업 브랜치에서만. main 에 직접 푸시하지 않는다. PR·머지는 사람이 보거나 감독 Claude 가 한다.
- 단계는 설계 문서(`Agents/Backlog/<역할>/<작업>.md`)의 결정을 따른다. 설계는 Qwen 이 유도하지 않는다.
