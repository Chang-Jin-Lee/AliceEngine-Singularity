# 게임으로 엔진을 완성한다 — Games 폴더, 3D 플레이어, 허브·노트북 Qwen4 협업

기준일 2026-12-14. 사용자 요청을 받아 Claude(허브 세션)가 정리한 설계다.

## 1. 왜

엔진 기능을 목록으로만 채우면 "어디에 쓰이는지"가 없다. MiniGameMatome 에서 Unity 로
만들던 게임을 이 엔진으로 **다시 만들면서**, 막히는 지점을 엔진 기능으로 해결해 나간다.
게임이 요구하는 순서가 곧 엔진 백로그의 우선순위가 된다.

사용자가 정한 것 (원문 요지):

- 엔진(`Engine/`)과 게임(`Games/`)을 처음부터 분리한다. 게임은 쉽게 켤 수 있어야 한다.
- 폴더 의존성을 최소화하고, 가볍게 돌아가면서 3D 도 전부 돌아가야 한다.
- 허브 PC = 두뇌, 노트북 w1 = 팔다리. 두 PC 의 Qwen4 가 서로 주고받으며 개발한다.
  막히면 Claude Opus, 그래도 안 되면 Claude Fable 에게 묻는다.
- 세션·생성마다 GitHub 에 커밋하고 푸시한다.
- `D:/Perforce_Art` 애셋은 로컬 확인·개발에 전부 써도 되지만 **GitHub 에 올리면 안 된다.**
  저장소에는 공개 기본 캐릭터(CC0 등)만 올린다.

## 2. 목표 / 비목표 / 반목표

**목표**
1. `Games/<게임>/Play.bat` 더블클릭 → (필요하면 빌드) → 창이 뜨고 3D 로 플레이된다.
2. 첫 이식작 **PUDDING BRAKE!** A1 코스: DESIGN.md 의 60Hz 입력 표 4건이 0.02m 안으로
   재현되는 것을 **헤드리스 리플레이 테스트**로 확인한다.
3. 게임 로직은 C++ 가 아니라 YAML 행동 문서(규칙 + 동사)로 쓴다. 부족한 것은 엔진에 넣는다.
4. glTF/GLB(VRM 포함) 를 읽어 그린다. 로컬에서는 Perforce_Art 원본, 저장소에는 공개 애셋.
5. 허브↔w1 작업 왕복 도구(`Tools/Forge`)로 Qwen4 에게 리뷰·구현 조각·원격 빌드를 맡긴다.

**비목표 (이번 단계)**: D3D12/Vulkan/Metal, 에디터 통합, 물리 엔진 일반화, 셰이더 그래프.

**반목표 (이러면 실패)**
- 개인 애셋이 한 바이트라도 GitHub 에 올라간다.
- 게임마다 C++ 코드가 늘어나 "결국 C++ 로 게임을 짰다"가 된다.
- 서드파티 라이브러리를 추가한다 (OS 가 주는 D3D11·WIC·XAudio2·WinMM 은 서드파티가 아니다).

## 3. 접근 방법

| 안 | 내용 | 판단 |
|---|---|---|
| A. 게임별 C++ 모듈 | `Games/X/Source/*.cpp` 를 플레이어에 링크 | 빠르지만 엔진 전제(선언적 규칙)를 버림 → 탈락 |
| B. 스크립트 언어 내장 | Lua 등 | 서드파티 + 전제 위반 → 탈락 |
| **C. 규칙 평가기 구현 + 필요한 동사 추가** | SID-04 를 실제로 구현하고, 게임이 막히는 곳마다 동사·심볼을 늘림 | **채택.** 게임이 엔진을 키우는 구조 그 자체 |

렌더러는 MON-02(D3D11) 를 플레이어용 최소 경로로 먼저 만든다. RHI 추상화를 통째로 끝내기보다
"메시·텍스처·카메라·조명·HUD 텍스트"가 화면에 나오는 것을 우선한다.

## 4. 폴더

```
Engine/            엔진 모듈 (기존) + Platform(Win32 창·입력) + Render(D3D11) + Asset(glTF) + Play(규칙 실행·씬)
Tools/             alice CLI · 에디터 · AlicePlayer(게임 실행기) · Forge(허브↔노트북 작업 도구, Python 표준 라이브러리만)
Games/
  README.md        게임 목록과 켜는 법
  LocalAssets.example.yaml   → 복사해서 LocalAssets.yaml (gitignore) — 개인 애셋 경로 매핑
  PuddingBrake/
    Play.bat       더블클릭 실행
    project.yaml   alice/project/1
    scenes/ behaviors/ input/ ...
    Assets/        공개 애셋만 + CREDITS.md (출처·라이선스·확인일)
```

**애셋 이중 경로.** 문서는 논리 이름(`characters/server`)으로 애셋을 가리킨다. 실행 시
`Games/LocalAssets.yaml` 에 그 이름의 로컬 경로가 있고 파일이 있으면 그것(Perforce_Art)을,
없으면 `Assets/` 의 공개 대체물을 쓴다. 클론한 사람은 공개 애셋으로, 이 PC 는 원본으로 돈다.

**유출 방지.** `.gitignore` 에 `LocalAssets.yaml` 과 로컬 캐시. 추가로 `Scripts/asset_guard.py`
가 커밋 대상 중 바이너리 애셋(glb/vrm/fbx/png/wav…)이 각 폴더 `CREDITS.md` 에 출처와 함께
적혀 있지 않으면 실패한다. `verify` 에 넣어 커밋 전에 항상 돈다.

## 5. 허브·노트북 역할

| | 허브 (두뇌) | w1 노트북 (팔다리) |
|---|---|---|
| 사람/모델 | Claude 세션 + 허브 Qwen4 Q5 256K(비전) | w1 Qwen4 Compact 128K |
| 하는 일 | 작업 쪼개기, 설계, 리뷰, 스크린샷 판정, 커밋·푸시 | 클론 동기화, 빌드·테스트·리플레이, 실행 스크린샷, 작은 구현 조각 |
| 도구 | `forge.py ask/review` | `forge.py w1 sync/build/test/shot` (ssh) |

에스컬레이션: Qwen4 리뷰·구현이 같은 문제로 2번 실패 → Claude Opus 자문, 그래도 안 되면 Fable.

**공장과 나눠 쓰는 규칙** (공장 감독 세션과 2026-12-14 합의):
- 허브 Strata 앱(47831)은 공장 턴이 거의 상시 돈다. 앱은 한 번에 한 요청이라 끼어들면 공장 턴이
  취소될 수 있다 → `/api/chat/active` 가 비었을 때만 허브에 묻고, 아니면 w1 로 보낸다.
- 모델 unload/load/update 는 절대 하지 않는다. 공장 설정·코드도 건드리지 않는다.
- w1 :8081 은 공장이 쓰지 않는 동안(game_dev_remote off) 이쪽이 쓴다. 공장이 다시 켜면 시간대를 나눈다.
- w1 의 API 키는 w1 밖으로 가져오지 않는다. w1 에서 도는 스크립트가 그 PC 안에서만 읽는다.

## 6. 공개 애셋 후보

- Quaternius Universal Base Characters / Universal Animation Library (CC0, glTF)
- VRoid Studio CC0 샘플 (파일 안 VRM 메타 라이선스가 CC0 인 것만)
- 언리얼 마네킹은 UE EULA 상 엔진 밖 재배포가 제한되므로 쓰지 않는다.
- 그 외는 엔진이 코드로 만드는 프리미티브(푸딩·카트·접시는 프리미티브로도 충분히 읽힌다).

## 7. 단계

1. 설계 + Games 폴더 + 애셋 가드 + Forge 뼈대
2. Win32 창 + D3D11 렌더러 + AlicePlayer (프리미티브 씬, 카메라, 조명)
3. 규칙 평가기(SID-04 최소) + `var.compute` 등 + PuddingBrake 로직 YAML + 헤드리스 리플레이 테스트
4. HUD 텍스트, 입력 매핑, 사운드(WinMM 합성 효과음)
5. glTF/GLB/VRM 정적 메시 + WIC 텍스처 → 로컬 원본 캐릭터 / 공개 대체 캐릭터
6. 스키닝·포즈 → 다음 게임(PosePanic 등)

각 단계 끝에 verify → 커밋 → 푸시.

## 8. 이 문서에서 Claude 가 내린 결정

- 첫 게임 PuddingBrake: 수치 사양과 기대값이 있어 엔진 검증용으로 가장 좋다.
- 게임 로직은 규칙 문서로 (3장). 
- 플레이어는 Windows/D3D11 먼저. 다른 OS 는 Null 백엔드 헤드리스만.
- 역할 규칙(AGENTS.md): 사용자가 직접 지시한 통합 작업이므로 한 세션이 여러 역할 백로그를
  만들고 진행한다. 커밋 메시지의 `Agent:` 에 해당 역할을 적는다.
