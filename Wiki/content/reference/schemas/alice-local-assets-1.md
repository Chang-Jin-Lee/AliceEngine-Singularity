---
title: Local Assets
description: "게임 문서의 논리 애셋 이름을 이 PC 의 파일로 바꾼다. 파일이 있으면 그것을, 없으면 게임 폴더 Assets/ 의 공개 대체물을 쓴다. Games/LocalAssets.yaml 로 두며 저장소에 올리지 않는다"
schemaId: alice/local-assets/1
generated: true
---

# Local Assets

> `schema: alice/local-assets/1`

게임 문서의 논리 애셋 이름을 이 PC 의 파일로 바꾼다. 파일이 있으면 그것을, 없으면 게임 폴더 Assets/ 의 공개 대체물을 쓴다. Games/LocalAssets.yaml 로 두며 저장소에 올리지 않는다

## 필드

| 필드 | 타입 | 필수 | 기본값 | 설명 |
|---|---|:---:|---|---|
| `schema` | `string` | ✓ |  | 항상 alice/local-assets/1 |
| `roots` | `object` |  |  | 경로 앞부분의 별명. 예) { art: D:/Perforce_Art } → "{art}/..." |
| `assets` | `object` | ✓ |  | 논리 이름: 이 PC 의 파일 경로 |

## 확인

```bash
alice schema show alice/local-assets/1
alice new local-assets MyThing
```
