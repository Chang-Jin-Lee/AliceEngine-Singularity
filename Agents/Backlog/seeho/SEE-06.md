# SEE-06 · Profiler.ZonesNestAndAggregate 플레이키

```
상태: 대기
크기: S
선행: 없음
담당: -
```

## 무엇을

`Engine/Tests/Foundation_Tests.cpp` 의 `Profiler.ZonesNestAndAggregate` 가 시간에 기대지
않게 고친다.

## 왜

2026-12-14 main 푸시 CI(run 49202162414)의 macOS 잡이 이 테스트 하나로 빨갛게 됐다.
같은 커밋의 PR 실행은 초록이었고, 같은 잡의 `ctest` 단계도 통과했다. `--json` 으로
한 번 더 돌린 단계에서만 실패했다.

```
agg[0].name == "Inner"   실제: Outer   기대: Inner
```

같은 날 오후에는 드물지 않았다. 2026-12-14 02:50 이후 macOS 잡에서 Test 단계까지 간
9번 중 4번이 이 테스트 하나로 실패했다 (main 49202162414, PR #10 49316474746,
PR #13 49317788266, hushhonk 49319555222). 뒤의 셋은 `ctest` 단계에서 바로 실패했고,
잰 시간은 0.05~0.12 ms 였다. Inner 의 일이 그만큼 짧아서 선점 한 번이면 뒤집힌다.
세 PR 의 빨간 표시가 전부 코드와 무관했다. 다른 실패를 가리기 시작했으므로 우선순위를 올린다.

테스트는 Inner 가 2만 번 덧셈을 하니 self 시간이 Outer 보다 크다고 가정한다.
러너가 Inner 와 Outer 의 경계에서 선점되면 Outer 의 self 시간이 더 커진다.
시계 분해능과 스케줄러에 기대는 테스트는 언젠가 반드시 흔들린다 (Seeho.md).
흔들리는 테스트는 진짜 실패를 "또 그거겠지" 로 넘기게 만든다.

## 완료 기준

- [ ] 정렬 순서를 실제 시간이 아니라 주입한 시각(가짜 시계) 또는 구조로 검사한다
- [ ] 테스트 1,000회 반복에서 실패 0 (`Alice.Tests --filter=Profiler` 를 반복)
- [ ] 정렬 기준을 일부러 뒤집으면 이 테스트가 빨간지 확인

## 건드리는 파일

```
Engine/Tests/Foundation_Tests.cpp
```

## 건드리면 안 되는 것

`Engine/Foundation/Profiler.*` 의 공개 헤더. 가짜 시계가 필요하면 Alice 앞으로 이슈를 연다.
