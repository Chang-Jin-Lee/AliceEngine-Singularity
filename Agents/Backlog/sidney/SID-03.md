# SID-03 · Scene 로더

```
상태: 리뷰
크기: L
선행: SID-02
담당: Claude (hub, sidney/SID-03-scene-loader)
```

## 무엇을

`scene` 문서를 읽어 World 를 채운다. 컴포넌트 문서 → 컴포넌트 인스턴스.

## 왜

여기가 "텍스트가 게임이 되는" 지점이다. 이게 없으면 지금까지 만든 문서 모델이
검증기에서 멈춘다.

## 완료 기준

- [x] `alice/scene/1` 문서가 World 를 만든다
- [x] 액터 계층(children)이 트랜스폼 부모-자식으로 반영된다
- [x] 알려진 컴포넌트 9종이 전부 로딩된다 — 작성 당시 9종이던 스키마가 지금은 13종
      (transform + `components` 12종)이라 스키마를 따라 13종을 바인딩했다.
      `RuntimeScene.CoreBindingsCoverEverySchemaComponent` 가 스키마와 바인딩 목록을 대조한다
- [x] `preload` 목록이 씬 진입 전에 처리된다
- [x] 로딩 실패가 구조화 로그로 나가고 씬은 부분적으로라도 뜬다
- [x] 테스트: FirstLight 샘플이 로딩된다

## 건드리는 파일

```
Engine/Runtime/Scene/*
```

## 건드리면 안 되는 것

문서 파싱 — Doc 모듈이 한다

## 후속

- [SID-09](SID-09.md) — `Engine/Play` 를 이 로더 위로 옮긴다
- [SID-10](SID-10.md) — 렌더 추출과 "계층을 World 에 둘 것인가"
