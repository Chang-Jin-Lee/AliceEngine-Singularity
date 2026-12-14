---
title: audio.stop
description: "재생 중인 소리를 멈춘다"
verbId: audio.stop
generated: true
---

# `audio.stop`

재생 중인 소리를 멈춘다

분류: `audio` · 비용: `trivial`

## 인자

| 인자 | 타입 | 필수 | 기본값 | 설명 |
|---|---|:---:|---|---|
| `sound` | `string` |  |  | 멈출 sound 문서. 비우면 대상의 모든 소리 |
| `target` | `string` |  |  | 대상 액터 이름. 비우면 이 행동이 붙은 액터 자신 |
| `fadeOut` | `number` |  | `0` | 페이드아웃 시간(초) |

