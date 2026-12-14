---
title: transform.lookAt
description: "대상을 바라보게 회전시킨다"
verbId: transform.lookAt
generated: true
---

# `transform.lookAt`

대상을 바라보게 회전시킨다

분류: `transform` · 비용: `trivial`

## 인자

| 인자 | 타입 | 필수 | 기본값 | 설명 |
|---|---|:---:|---|---|
| `target` | `string` |  |  | 대상 액터 이름. 비우면 이 행동이 붙은 액터 자신 |
| `at` | `[number x3] | string` | ✓ |  | 바라볼 좌표 또는 액터 이름 |
| `up` | `[number x3]` |  |  | 위쪽 방향 |

