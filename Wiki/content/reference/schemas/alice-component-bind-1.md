---
title: Bind
description: "게임 상태를 화면에 잇는다. 각 칸은 수 또는 식이고 매 프레임 평가된다. 식은 씬의 모든 behavior 변수와 derive 값을 읽을 수 있다. 상태를 바꾸지는 않는다"
schemaId: alice/component/bind/1
generated: true
---

# Bind

> `schema: alice/component/bind/1`

게임 상태를 화면에 잇는다. 각 칸은 수 또는 식이고 매 프레임 평가된다. 식은 씬의 모든 behavior 변수와 derive 값을 읽을 수 있다. 상태를 바꾸지는 않는다

## 필드

| 필드 | 타입 | 필수 | 기본값 | 설명 |
|---|---|:---:|---|---|
| `position` | `[number | string x3]` |  |  | 위치 [x, y, z] |
| `rotation` | `[number | string x3]` |  |  | 오일러 각(도) |
| `scale` | `[number | string x3]` |  |  | 배율 |
| `target` | `[number | string x3]` |  |  | 카메라가 바라볼 점. camera 컴포넌트가 있을 때만 |
| `visible` | `string` |  |  | 보일지. 예) state == "drive" |
| `color` | `string` |  |  | 색 문자열을 내는 식. 예) math.select(danger, "#ff4040", "#ffffff") |

## 예시

```json
{
  "position": [
    "x",
    0,
    0
  ]
}
```

## 흔한 실수

**위치는 항상 세 칸이다. 바꾸지 않는 칸은 숫자로 둔다**

```yaml
# 이렇게 쓰면 안 된다
position: x

# 이렇게 쓴다
position: ["x", 0, 0]
```

## 확인

```bash
alice schema show alice/component/bind/1
alice new bind MyThing
```
