---
title: var.compute
description: "식의 값을 변수에 넣는다"
verbId: var.compute
generated: true
---

# `var.compute`

식의 값을 변수에 넣는다

식은 규칙의 when 과 같은 순간(틱 시작 스냅샷 + derive)에 평가되고, 적용은 그 뒤에 한다. 그래서 x 와 v 를 같은 틱에 갱신해도 서로의 새 값을 보지 않는다

분류: `flow` · 비용: `trivial`

## 인자

| 인자 | 타입 | 필수 | 기본값 | 설명 |
|---|---|:---:|---|---|
| `name` | `string` | ✓ |  | 변수 이름 |
| `expr` | `string` | ✓ |  | 새 값을 내는 식. 같은 틱의 다른 규칙과 같은 스냅샷을 읽는다 |

