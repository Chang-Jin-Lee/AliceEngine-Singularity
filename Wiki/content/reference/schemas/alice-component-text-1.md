---
title: Text
description: "화면 글자(HUD). 1920×1080 가상 화면 기준으로 배치하고 창 크기에 맞춰 늘린다. {식} 은 매 프레임 값으로 바뀐다. 예) \"주문 {order + 1}/4\", 소수 자리: {timeLeft:.2f}"
schemaId: alice/component/text/1
generated: true
---

# Text

> `schema: alice/component/text/1`

화면 글자(HUD). 1920×1080 가상 화면 기준으로 배치하고 창 크기에 맞춰 늘린다. {식} 은 매 프레임 값으로 바뀐다. 예) "주문 {order + 1}/4", 소수 자리: {timeLeft:.2f}

## 필드

| 필드 | 타입 | 필수 | 기본값 | 설명 |
|---|---|:---:|---|---|
| `text` | `string` | ✓ |  | 표시할 글. {식} / {식:.2f} / {식:d} 를 넣을 수 있다 |
| `anchor` | `topLeft | top | topRight | left | center | right | bottomLeft | bottom | bottomRight` |  | `"topLeft"` | 기준 위치 |
| `offset` | `[number x2]` |  |  | 기준 위치에서 떨어진 픽셀 [x, y] (y 는 아래가 +) |
| `size` | `number` |  | `40` | 글자 높이(px) |
| `align` | `left | center | right` |  | `"left"` | 가로 정렬 |
| `color` | `string | [number x4] | [number x3]` |  | `"#ffffff"` | 색상. "#rrggbb" 문자열 또는 [r, g, b, a] 배열(0..1) |

## 확인

```bash
alice schema show alice/component/text/1
alice new text MyThing
```
