# MON-08 · glTF/VRM 캐릭터 로더와 텍스처

```
상태: 완료
크기: L
선행: MON-07
담당: Claude (hub, monday/MON-08-gltf-vrm)
```

## 무엇을

`.glb` / `.vrm`(glTF 2.0 바이너리)을 읽어 메시·노드 계층·재질 기본색·텍스처를 그린다(바인드 포즈).
씬의 `mesh` 컴포넌트는 애셋을 **논리 이름**(`characters/server`)으로 가리키고, 그 PC 의
`Games/LocalAssets.yaml`(gitignore)에 경로가 있으면 개인 애셋을, 없으면 게임 폴더 `Assets/` 의 공개
대체물(CREDITS.md 필수)을 쓴다. 둘 다 없으면 경고 진단과 자리표시 도형.

## 왜

PUDDING BRAKE! 의 직원·손님이 기본 도형이다. 사용자는 개인 캐릭터(VRM)로 로컬에서 확인하고,
공개 저장소에는 기본/CC0 캐릭터만 올리기를 원한다. glTF 는 서드파티 없이 읽을 수 있는 공개 표준이다
(JSON + 바이너리 버퍼, PNG 는 Windows WIC 가 디코드).

## 완료 기준

- [x] 개인 VRM 1.0(로컬)과 공개 glTF 하나가 PuddingBrake 에서 그려진다 (스크린샷 — 개인 쪽은 로컬에만)
- [x] GLB 파서 테스트: 헤더·청크 검사, 접근자 타입(u8/u16/u32 인덱스, float 정점), 잘린 파일 진단
- [x] 오른손(glTF) → 왼손(엔진) 변환이 맞다(앞뒤가 뒤집히지 않는다)
- [x] 애셋을 못 찾으면 `play.asset.missing` 경고(fallback 이 있으면 참고) + 어디에 무엇을 두라는 힌트
- [x] 공개 대체 캐릭터에 CREDITS.md (출처·라이선스·확인 날짜), asset_guard 통과

## 건드리는 파일

```
Engine/Asset/Gltf.*  Engine/Render/*  Engine/Play/Game.*  Games/PuddingBrake/*  Engine/Tests/Gltf_Tests.cpp
```

## 건드리면 안 되는 것

개인 애셋 파일 자체 — 저장소에도, 노트북 w1 에도 복사하지 않는다.

## 결과 (2026-12-14)

- `Engine/Asset/Gltf.*` — GLB 읽기(경계 검사), 노드 계층, CPU 스키닝으로 VRM 팔 내리기(T포즈 → 70°), RH→LH.
- `alice asset <파일>` — 모델 요약(삼각형·재질·크기). 개인 VRM 1.0 15MB 를 0.1초에 읽는다.
- 렌더러: 텍스처(WIC, 밉맵) + 마스크(clip) + 반투명(뒤에, 깊이 읽기만).
- 씬 `mesh: { asset: characters/guest, fallback: GuestFigure }` — LocalAssets → Assets/ → fallback.
- 남은 것: 애니메이션(스켈레톤을 GPU 로, MON-09), MToon 셰이딩, 표정(모프).
