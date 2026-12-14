# SID-09 · HUSH HONK! 이식 — 리듬 판정에 필요한 Play 기능

```
상태: 리뷰
크기: M
선행: SID-08
담당: Claude (Sidney, games/hushhonk-port)
```

## 무엇을

두 번째 이식작 HUSH HONK!(MiniGameMatome/HushHonk/DESIGN.md, 원버튼 리듬 16박)를
`Games/HushHonk/` 에 YAML 문서만으로 옮긴다. 게임이 막히는 곳은 게임 C++ 가 아니라
`Engine/Play` 의 일반 기능(심볼·액터 필드)으로 채운다.

- 표의 행마다 액터를 펼치는 `repeat` (차트의 큐 16개를 액터 하나로 쓴다) + `repeat.index`
- 창 초점을 읽는 `app.focused` (기획서: 초점 상실 시 자동 일시정지)
- 기획서의 판정 수치(±65/140ms, 슬롯 경계 250ms, 1.75초 경계, 1240/1200/240/340점)를
  `alice play` 리플레이 테스트로 옮긴다

## 왜

PuddingBrake 하나로는 "엔진이 게임을 받는다"는 근거가 하나뿐이다. 성격이 다른 게임(연속 물리 →
이산 박자 판정)을 하나 더 옮겨야 Play 런타임의 빈 곳이 드러난다. 리듬 게임은 같은 모양의
큐를 데이터 행 수만큼 그려야 하고(손으로 16번 복사하면 차트를 바꿀 때마다 씬이 어긋난다),
창 초점을 잃으면 시계를 멈춰야 한다. 둘 다 다음 게임들도 쓰는 일반 기능이다.

## 완료 기준

- [x] `build/bin/alice.exe check Games` 0 오류, `alice fmt Games --check` 통과
- [x] 기획서 표의 네 입력(정답·깨움 추가·무입력·길게 누르기)이 1240/1200/240/340점으로 재현된다 (Play_Tests `HushHonk.*`)
- [x] 65ms·140ms·슬롯 경계 250ms·1.75초 경계, 메달 경계(성공 12/11, 실버/골드), 일시정지 전후 동일 기록 테스트
- [x] `repeat`·`app.focused` 가 `alice verbs --symbols --json`·actor 스키마에 보이고, 잘못 쓰면 code+mark+hint 진단
- [x] 판정 상수를 바꾸면 테스트가 빨개진다(변이 확인, PR 에 기록)
- [x] 실제 창 `AlicePlayer.exe Games/HushHonk` 로 한 판 확인
- [x] verify 전체 통과(경고 0, asset_guard 포함)

## 건드리는 파일

```
Engine/Play/*  Engine/Verbs/CoreVerbs.cpp(심볼)  Engine/Schema/CoreSchemas.cpp(actor.repeat)
Engine/Tests/Play_Tests.cpp  Tools/AlicePlayer/Main.cpp(초점 전달)  Schemas/(생성물)
Games/HushHonk/*  Games/README.md
```

## 건드리면 안 되는 것

Engine/Runtime/Scene, Engine/Runtime/Engine(다른 세션 작업 중), Engine/Render 와 Play 애니메이터(MON-09).
Unity 원본의 바이너리 애셋·폰트·음원은 가져오지 않는다. Games/LocalAssets.yaml·D:/Perforce_Art 는 커밋하지 않는다.
