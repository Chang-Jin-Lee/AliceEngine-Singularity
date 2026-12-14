---
title: Primitive
description: "엔진이 코드로 만드는 기본 도형을 그린다. 크기는 transform.scale 로 정한다 (단위 도형 = 1m)"
schemaId: alice/component/primitive/1
generated: true
---

# Primitive

> `schema: alice/component/primitive/1`

엔진이 코드로 만드는 기본 도형을 그린다. 크기는 transform.scale 로 정한다 (단위 도형 = 1m)

## 필드

| 필드 | 타입 | 필수 | 기본값 | 설명 |
|---|---|:---:|---|---|
| `shape` | `cube | sphere | cylinder | plane | cone` | ✓ |  | 도형 종류 |
| `color` | `string | [number x4] | [number x3]` |  | `"#ffffff"` | 색상. "#rrggbb" 문자열 또는 [r, g, b, a] 배열(0..1) |

## 확인

```bash
alice schema show alice/component/primitive/1
alice new primitive MyThing
```
