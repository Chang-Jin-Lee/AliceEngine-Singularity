# SID-10 · Play 를 Scene 로더 위로 옮긴다

```
상태: 대기
크기: M
선행: SID-03
담당: -
```

## 무엇을

`Engine/Play/Game.cpp` 의 `Loader::LoadActor` 가 `doc::Value` 를 직접 읽어 `ActorRt` 를 채우는 부분을
`runtime::scene::LoadScene` 결과(World + `Scene::Actors()`)에서 읽도록 바꾼다.

옮기는 것:
- 트랜스폼·primitive·mesh·camera·light·text·bind 값 → 네이티브 컴포넌트(`Runtime/Scene/Components.h`)
- 부모 인덱스 → `SceneActor::parent`, 월드 행렬 → `Scene::WorldFromLocal`
- `Alice.Play` 의 `DEPS` 에 `Alice.Runtime` 추가 (둘 다 Verbs 위 형제라 순환이 없다)

Play 에 남는 것:
- `LocalAssets.yaml` → `Assets/` 순서의 모델 해석과 `fallback` 숨김 (애셋 정책이지 로딩이 아니다)
- behavior 컴파일, bind 식과 text 템플릿(`{식:.2f}`) 컴파일 — 로더는 원문 문자열만 보관한다
- "오류가 하나라도 있으면 nullptr" 정책 — `diagnostics.HasErrors()` 로 그대로 유지할 수 있다

## 왜

지금 씬 문서를 해석하는 코드가 두 벌이다. 이미 어긋난 곳이 있다:
camera `farClip` 이 없을 때 Play 는 500, 스키마 기본값은 1000 이다.
두 벌로 두면 스키마가 바뀔 때마다 한쪽만 고쳐진다.

## 완료 기준

- [ ] `Play/Game.cpp` 에서 `components` 아래 키를 직접 읽는 코드가 없다
- [ ] `Play_Tests` 전체와 PuddingBrake 리플레이 점수(668)가 그대로다
- [ ] camera `farClip` 기본값 차이를 어느 쪽으로 맞출지 결정하고 테스트로 고정한다
- [ ] Play 의 진단 코드(`play.*`)는 그대로 둔다 — 안정 식별자다

## 건드리는 파일

```
Engine/Play/*  Engine/CMakeLists.txt (Alice.Play DEPS)
```

## 건드리면 안 되는 것

`Engine/Runtime/Scene/*` 의 공개 헤더 — 부족하면 이 작업 안에서 따로 커밋하고 PR 에 적는다
