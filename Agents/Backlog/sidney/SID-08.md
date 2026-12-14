# SID-08 · Play 규칙 런타임 (선언형 게임 실행)

```
상태: 완료
크기: L
선행: 없음
담당: Claude (hub, games/puddingbrake-port)
```

## 무엇을

`alice/behavior/1` 의 `variables` / `derive` / `tables` / `rules` 를 실제로 실행하는 `Alice.Play` 모듈.
고정 스텝마다 입력 스냅숏 → derive(위상 정렬된 순수 식) → 모든 규칙을 같은 스냅숏으로 평가 → 동작 적용.
`bind`·`text` 컴포넌트로 상태를 화면에 잇고, `alice play` CLI 와 리플레이 문자열로 화면 없이 판정한다.

## 왜

게임을 만들면서 엔진을 완성한다는 방향(Docs/superpowers/specs/2026-12-14-games-forge-design.md).
첫 이식작 PUDDING BRAKE! 의 로직을 C++ 없이 YAML 로만 쓰려면 규칙 평가기가 필요했다.
게임마다 C++ 를 넣거나 스크립트 언어(Lua)를 붙이는 대신, 이미 있던 식 파서·검사기 위에 평가기를 얹었다.

## 완료 기준

- [x] `alice play Games/PuddingBrake --check` 가 진단 0
- [x] DESIGN.md 입력 표 4건의 정차 위치가 ±0.02m (Play_Tests `PuddingBrake.InputTableStopsWithinTwoCentimetres`)
- [x] 코스 전체 점수 668 고정, 지나침·쏟음·시간 초과·덧가속·일시정지 재현 테스트
- [x] 가속·감쇠·결합·킥·스프링 상수를 바꾸면 테스트가 빨개진다(변이 확인)
- [x] `alice fmt` 가 쉼표 든 흐름 맵 문자열을 다시 읽을 수 있게 쓴다(회귀 테스트)

## 건드리는 파일

```
Engine/Play/*  Engine/Foundation/Math.h  Engine/Schema/CoreSchemas.cpp
Engine/Verbs/CoreVerbs.cpp  Engine/Verbs/SemanticCheck.cpp  Engine/Doc/Writer.cpp
Tools/AliceCLI/Commands_Play.cpp  Games/PuddingBrake/*
```
