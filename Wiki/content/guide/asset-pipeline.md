---
title: 애셋 파이프라인
synced: Docs/ASSET_PIPELINE.md
---

# 애셋 파이프라인

> 상태: 참조 해석 규칙(`ALI-03`)은 구현됨 — 아래 "애셋 참조 해석 규칙". 임포트·캐시·어댑터는 설계(`CHR-05`, `CHR-06`).

## 저장소에 포함할 애셋

직접 제작했거나 원저작자가 CC0·퍼블릭 도메인으로 제공한 애셋을 기본으로 사용합니다.
외부 파일을 추가하기 전에 파일 경로, 제작자, 원본 URL, 라이선스 원문, 확인 날짜를
기록합니다. 직접 제작한 파일도 제작 경위와 외부 소재 사용 여부를 남깁니다.
무료 다운로드 여부만으로 판단하지 않으며, 출처나 재배포 권한이 불명확하거나 별도
사용 제한이 있는 파일은 업로드하지 않습니다. 참조 엔진의 애셋도 같은 절차를 따릅니다.

현재 `Samples/FirstLight`에는 YAML 문서 10개만 있습니다. 메시·텍스처·음원 등
문서에 적힌 경로의 실제 미디어 파일은 포함되어 있지 않습니다. 그 경로들은 `project.yaml` 의
`pendingAssets` 에 "아직 없음" 으로 선언되어 있습니다(아래 3절).

## 애셋 참조 해석 규칙 — ALI-03

문서 안의 `asset: characters/guest` 나 `sound: sounds/jump.sound.yaml` 이 파일 하나가 되기까지의
규칙입니다. 구현은 `Engine/Asset/AssetRef.h` 한 곳에 있고, **실행기(`Engine/Play`)와 검사기
(`alice check --assets`)가 같은 함수 `asset::ResolveAssetRef` 를 부릅니다.** 둘이 따로 풀면
"check 는 통과했는데 게임에서는 안 보인다" 가 생기기 때문입니다.

### 1. 기준점은 콘텐츠 루트다

```
콘텐츠 루트 = project.yaml 이 있는 폴더 + project.yaml 의 contentRoot
```

- 참조하는 **문서의 폴더가 아닙니다.** `behaviors/course.behavior.yaml` 안에서
  `sounds/start.sound.yaml` 이라고 쓰면 `<콘텐츠 루트>/sounds/start.sound.yaml` 입니다.
  문서를 다른 폴더로 옮겨도 그 안의 참조는 그대로입니다.
- `contentRoot` 가 없으면 스키마 기본값 `Content` 입니다(`asset::kDefaultContentRoot`.
  스키마와 어긋나면 테스트가 실패합니다). 지금 저장소의 프로젝트는 전부 `contentRoot: .` 입니다.
- 문서가 어느 프로젝트에 속하는지는 **문서 폴더에서 위로 올라가며 처음 만나는 `project.yaml`** 로
  정합니다. 못 찾으면 `asset.ref.no_project` 경고를 내고 그 문서의 참조는 확인하지 않습니다.
- 경로 형식(슬래시, 절대 경로·드라이브 문자(`C:/…`)·`..` 금지)은 지금처럼 스키마의 `asset-path` 형식 검사가 봅니다.
  그래서 참조는 콘텐츠 루트 밖으로 나갈 수 없습니다. 검증을 거치지 않은 입력에 대비해
  `asset::ResolveAssetRef` 도 루트 밖을 가리키는 참조(`asset::IsContentRelativeRef` 가 거짓)는 풀지 않습니다.
- 콘텐츠 루트 안의 파일은 **대소문자까지 같아야** 있다고 봅니다. Windows 에서만 돌고
  Linux CI 에서 깨지는 일을 검사 단계에서 막습니다.

### 2. 해석 순서 — 개인 / 공개 이중 경로

처음 쓸 수 있는 것이 이깁니다.

| 순서 | 무엇 | 언제 |
|---|---|---|
| 1 | `<콘텐츠 루트>/<참조>` | 참조에 `.` 이 있을 때(파일 경로). 문서·텍스처·wav 가 여기서 끝난다 |
| 2 | 그 PC 의 `LocalAssets.yaml` 에 적힌 논리 이름 | 개인 애셋. 파일이 이 PC 에 있을 때만 |
| 3 | `<콘텐츠 루트>/Assets/<참조>.vrm`, 그다음 `.glb` | 공개 대체물. 저장소에 `CREDITS.md` 와 함께 있는 것 |

- **논리 이름**(`characters/guest`)에는 점이 없습니다. 2·3단계는 이 이름으로 찾습니다.
- `LocalAssets.yaml` 의 자리는 **프로젝트 폴더의 부모 하나뿐**입니다(`Games/LocalAssets.yaml`).
  게임 폴더마다 두게 하면 `.gitignore` 와 `Scripts/asset_guard.py` 가 지킬 자리가 늘어납니다.
  `roots: { art: D:/MyArt }` 의 별명은 `"{art}/..."` 로 풀립니다(`asset::ExpandLocalAssets`).
- **CI 와 다른 PC 에는 `LocalAssets.yaml` 이 없습니다.** 그래서 같은 게임이 이 PC 에서는 개인
  원본으로, 클론한 곳에서는 공개 대체물로 돕니다. 검사도 공개 대체물이 있으면 통과입니다.
- 개인 애셋의 **경로는 진단·로그에 싣지 않습니다.** 논리 이름만 나옵니다.
- 모델(`.glb`/`.vrm`)은 머리글까지 봅니다(`asset::ProbeGlb`). Git LFS 포인터나 잘린 파일은
  "없음" 으로 보고 다음 후보로 넘어갑니다.

### 3. 없는 애셋을 만나면

| 어디서 | 상황 | 결과 |
|---|---|---|
| `alice check` | — | 형식만 본다(지금과 같다). 파일시스템을 훑지 않으므로 빠르다 |
| `alice check --assets` | 없다 | **오류** `asset.ref.missing`. 힌트에 가장 비슷한 실재 파일 |
| | 있으나 못 쓴다(LFS 포인터 등) | **오류** `asset.ref.unreadable` |
| | 없지만 같은 맵에 `fallback` 이 있다 | 참고 `asset.ref.fallback` — 대신 그릴 것이 있다(CI 의 개인 모델) |
| | 없지만 `project.yaml` 의 `pendingAssets` 에 있다 | 참고 `asset.ref.pending` |
| 실행(Play) | `startScene`·`behaviors` 문서가 없다 | 오류 `play.file.missing`, 불러오기 실패 |
| | 모델이 없고 `fallback` 이 있다 | 참고, fallback 자식을 그린다 |
| | 모델이 없고 `fallback` 도 없다 | 경고, 아무것도 그리지 않는다 |

**지연 로딩은 없습니다.** 실행기는 게임을 불러올 때 참조를 전부 풀어 경로로 바꿔 둡니다.
없는 애셋이 실행 도중에 드러나는 일이 없게 하려는 것이고, 검사기와 실행기가 같은 시점에 같은 답을
내게 하려는 것입니다. 큰 게임에서 불러오기 시간이 문제가 되면 그때 "해석은 미리, 읽기는 나중" 으로
나눕니다 — 해석 규칙은 그대로 둡니다.

**가장 비슷한 실재 파일**은 셋을 차례로 봅니다.

1. 문서 폴더 기준으로는 있다 → 기준점을 착각한 것이다. 콘텐츠 루트 기준 경로를 제안한다
2. 콘텐츠 루트 전체에서 편집 거리가 가까운 경로(`ClosestMatch` — 스키마 필드 오타 제안과 같은 함수).
   논리 이름이면 공개 모델 이름과 `LocalAssets.yaml` 의 키 중에서
3. 파일 이름만 가까운 것 → 폴더를 잘못 적은 것이다

```
scenes/main.scene.yaml:5:5: error[asset.ref.missing]: 'sounds/jupm.sound.yaml' 가 가리키는 애셋이 없다  (at preload[1])
  |   - sounds/jupm.sound.yaml
  |     ^
  = 'sounds/jump.sound.yaml' 을(를) 뜻했는가? 경로는 이 문서의 폴더가 아니라 콘텐츠 루트 '…' 기준이다. …
```

**아직 없는 것이 맞는 애셋 — `pendingAssets`.** `Samples/FirstLight` 는 문서 형식의 예시라 메시·
텍스처·음원을 싣지 않습니다(권리가 확인된 파일만 올린다는 규칙). 그래서 `project.yaml` 에
가리키는 미디어를 **정확한 경로로** 적어 둡니다. 접두어(`meshes/`)로 뭉뚱그리지 않는 이유는,
그러면 그 폴더 아래의 오타와 지어낸 이름까지 통과하기 때문입니다.

### 4. 순환 참조

참조에는 두 종류가 있습니다.

| 종류 | 어디 | 순환 검사 |
|---|---|---|
| 불러오기(load) | 스키마 필드 — `preload`, `behaviors`, `materials`, `effect`, `animation`, `startScene` … | **한다** |
| 실행 중(runtime) | 동사 인자 — `scene.load`, `actor.spawn`, `audio.play`, `vfx.spawn` … | 하지 않는다. 실재만 본다 |

불러오기 참조는 문서를 불러올 때 따라가므로 고리가 있으면 끝나지 않습니다. 동사 인자는 실행 중에
넘어가는 것이라 고리가 정상입니다 — `FirstLight` 의 `player_move.behavior.yaml` 은
`scene.load` 로 자기를 불러온 씬을 다시 엽니다.

- 고리 하나는 **한 번만**, 고리를 닫는 참조의 위치에 `asset.ref.cycle` 오류로 보고합니다.
  메시지에 고리 전체(`a → b → a`)가 나옵니다.
- 검사하지 않은 문서도 불러오기 참조를 따라가 읽습니다. 문서 하나만 검사해도 그 문서에서
  출발하는 고리는 잡힙니다.
- 지금 스키마에서 실제로 고리가 생길 수 있는 곳은 `scene.preload` 뿐입니다(씬이 씬을, 또는 자기를
  미리 불러오는 경우). actor 의 `children` 은 문서 안에 직접 쓰므로 파일 간 고리가 생기지 않습니다.

### 5. 핸들의 수명은 쓰는 쪽이 갖는다

- `Engine/Asset` 의 해석은 **경로(문자열)만** 냅니다. 핸들을 만들지 않고 아무것도 들고 있지 않습니다.
- 불러온 데이터는 그것을 쓰는 쪽의 캐시가 소유합니다. 열쇠는 해석된 경로입니다.
  - 모델: `Renderer` 의 `models` 캐시(GPU 버퍼·텍스처). 렌더러가 사라질 때 함께 사라진다
  - 소리: `SynthAudio` 의 sound 문서 캐시
  - 실행기(`Game`)는 액터마다 해석된 경로만 들고 있다
- **전역 싱글턴 캐시는 두지 않습니다.** 에디터의 Play/Stop, 헤드리스 리플레이처럼 세션이 여럿
  생겼다 사라지는 곳에서 수명이 엉키기 때문입니다. 공유 애셋 캐시가 필요해지면 그 캐시는 세션
  (Game/World)이 소유하고, 핸들은 엔티티처럼 `{index, generation}` 으로 만들어 옛 핸들을 거부합니다.

### 알려진 어긋남

- `Engine/Audio` 는 sound 문서의 `variations[].asset`(wav)을 **sound 문서의 폴더 기준**으로 읽습니다.
  이 규칙(콘텐츠 루트 기준)과 다릅니다. 지금 wav 를 쓰는 콘텐츠가 없어 드러나지 않았고, 검사는 이
  규칙대로 봅니다. 고치는 일은 Audio 쪽 별도 작업으로 남깁니다(Audio 가 콘텐츠 루트를 알아야 하므로 공개 헤더가 바뀐다).
- 문서를 가리키는 참조가 **맞는 종류의 문서인지**(behaviors 가 behavior 문서를 가리키는지)는 아직
  `--assets` 가 보지 않습니다. 실행기는 `play.schema.mismatch` 로 잡습니다.


## 문제

언리얼과 유니티의 애셋 관리에는 공통된 구조가 있습니다.

```
원본 파일  →  임포트  →  엔진 내부 형식  →  런타임
(.fbx)       (설정)     (.uasset/.asset)   (메모리)
```

여기서 AI 가 막히는 지점은 셋입니다.

1. **임포트 설정이 안 보인다.** 유니티 `.meta` 는 GUID 와 숫자 나열이고,
   언리얼은 설정이 `.uasset` 안에 들어 있습니다
2. **결과를 확인할 수 없다.** 임포트가 잘 됐는지 알려면 에디터를 켜야 합니다
3. **모르는 형식은 손도 못 댄다.** 임포터가 없으면 끝입니다

## 설계

### 1. 임포트 설정은 사람과 AI 가 읽는 문서다

```yaml
# meshes/player.fbx.import.yaml
schema: alice/import/mesh/1
source: player.fbx

scale: 0.01                 # cm → m
generateTangents: true
optimizeVertexCache: true
lods:
  - { distance: 0,  ratio: 1.0 }
  - { distance: 20, ratio: 0.5 }
  - { distance: 60, ratio: 0.2 }
materials:
  - slot: Body
    assign: materials/skin.material.yaml
```

이 문서도 스키마로 검증됩니다. `alice check` 가 임포트 설정의 오타를 잡습니다.

### 2. 캐시는 해시 기반, 결과는 조회 가능

```
Cache/
  <원본해시>-<설정해시>/
    mesh.bin
    manifest.yaml        ← 무엇이 나왔는지. 사람이 읽는다
```

`manifest.yaml` 에 정점 수, 서브메시, 본 수, 바운딩 박스가 적힙니다.
AI 는 이걸 읽고 "임포트가 잘 됐는지"를 에디터 없이 판단합니다.

```bash
alice asset info meshes/player.fbx --json
# → { "vertices": 12043, "submeshes": 3, "bones": 54, "bounds": [...] }
```

### 3. 모르는 형식은 AI 가 다룬다 — `alice adapt`

이것이 요구사항 5의 핵심입니다.

```
alice adapt path/to/unknown_thing.xyz
```

동작:

```
1. 형식 감지 시도
   ├─ 알려진 확장자/매직넘버  → 임포터로 처리 (AI 불필요)
   └─ 모름                    → 2로

2. AI 에게 분석 요청
   - 파일 앞부분 (텍스트면 원문, 바이너리면 헥스 덤프)
   - 이 엔진의 문서 타입 목록 (`alice schema list --json`)
   - "이 파일이 무엇이고 어느 타입에 가장 가까운가"

3. AI 가 변환 문서를 만든다

4. `alice check` 로 즉시 검증
   ├─ 통과  → 저장하고, 근거를 .adapt.yaml 로 남긴다
   └─ 실패  → 진단을 AI 에게 되먹이고 3으로 (최대 N회)

5. N회 실패하면 사람에게 보고
   "이 파일을 <타입> 으로 해석하려 했으나 <필드>를 찾지 못했다"
```

**핵심은 4단계입니다.** AI 가 뭔가 만들어냈는데 그게 맞는지 모르는 상황이 안 생깁니다.
검증이 즉시 판정하고, 실패하면 그 진단이 다시 AI 에게 갑니다.

이것이 이 엔진의 전체 설계가 이 기능을 위해 존재한다고 말할 수 있는 이유입니다 —
스키마·진단·CLI 가 없으면 이 고리가 안 돕니다.

### 4. 변환 근거를 남긴다

```yaml
# unknown_thing.xyz.adapt.yaml
schema: alice/adapt/1
source: unknown_thing.xyz
sourceHash: sha256:...
adaptedTo: alice/animation/1
adaptedAt: 2026-09-07T14:32:00Z
model: claude-opus-5
attempts: 2
reasoning: |
  파일 헤더의 "MOTN" 매직과 프레임 배열 구조로 보아 모션 캡처 데이터다.
  본 이름이 Mixamo 규약을 따르므로 표준 리타깃이 가능하다.
  첫 시도에서 defaultState 를 빠뜨려 검증에 실패했고, 두 번째에 채웠다.
```

**재현 가능해야 합니다.** 같은 원본에 같은 설정이면 같은 결과가 나와야 하고,
왜 그렇게 변환됐는지 사람이 읽을 수 있어야 합니다.

## 언리얼 UHT 와의 대응

요구사항에 "언리얼에서 C++을 UHT로 만들어서 블루프린트를 만드는 것처럼"이라고 적혀 있습니다.
대응 관계는 이렇습니다.

| | 언리얼 | 여기 |
|---|---|---|
| 입력 | C++ 헤더 (`UCLASS`, `UPROPERTY`) | 임의의 애셋 파일 |
| 변환기 | UHT (파서) | 임포터 + AI 어댑터 |
| 출력 | 리플렉션 메타데이터 | 엔진 문서 (스키마 검증됨) |
| 소비자 | 블루프린트 에디터 | 런타임 + 에디터 + AI |
| **검증** | 컴파일 에러 | **`alice check` — 즉시, 구조화된 진단** |

방향이 반대입니다. UHT 는 **코드에서 데이터를 뽑고**, 여기서는 **데이터를 코드 없이 쓸 수 있게** 만듭니다.

## 열려 있는 문제

- **AI 없이도 되어야 한다.** 네트워크가 없거나 AI CLI 가 없으면 알려진 형식만 임포트됩니다.
  엔진 자체는 정상 동작해야 합니다
- **비결정성.** AI 변환은 매번 같은 결과가 아닐 수 있습니다.
  `.adapt.yaml` 을 커밋해 결과를 고정하고, 재변환은 명시적으로만 합니다
- **비용.** 큰 애셋을 AI 에게 통째로 보낼 수 없습니다. 헤더와 샘플만 보냅니다
- **신뢰.** AI 가 만든 문서를 그대로 믿지 않습니다. 검증이 통과해야 저장됩니다
