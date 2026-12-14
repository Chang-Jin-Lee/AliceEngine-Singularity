# SID-10 · 렌더 추출 (ExtractRenderView) 과 World 안의 계층

```
상태: 대기
크기: M
선행: SID-03
담당: -
```

## 무엇을

`Runtime/RenderExtraction.h` 의 `ExtractRenderView(const WorldReadView&)` 를 구현한다.
먼저 결정할 것: SID-03 은 계층(부모·active)을 World 밖 `Scene` 에 두었다
(ARCHITECTURE: 스키마에 없는 문자열 컴포넌트를 ECS 에 넣지 않는다). 그래서 지금 서명으로는
부모 변환을 볼 수 없다. 둘 중 하나를 고른다.

1. 계층 컴포넌트를 스키마에 추가(Chrono 이슈)하고 로더가 World 에 넣는다 — 서명 유지
2. `ExtractRenderView(const WorldReadView&, const scene::Scene&)` 로 서명을 바꾼다 — 인터페이스 변경 이슈

## 왜

SID-03 이 World 를 채워도 Monday 가 그릴 수 있는 패킷이 없다.
ARCHITECTURE 의 렌더 계약(열 우선, 왼손, sRGB → 선형, 카메라 priority 정렬)은 이미 적혀 있다.

## 완료 기준

- [ ] 위 결정이 PR 과 ARCHITECTURE 에 남는다
- [ ] FirstLight 가 mesh 2 · camera 1 · light 1 을 내고, 행렬이 `Scene::WorldFromLocal` 과 같다
- [ ] 비활성 계층과 `mesh.visible=false` 가 제외된다
- [ ] 색이 sRGB → 선형으로 바뀐다 (알파는 그대로)

## 건드리는 파일

```
Engine/Runtime/RenderExtraction.h  Engine/Runtime/Scene/*  (새) Engine/Runtime/Render/*
```
