# Games — 이 엔진으로 만든 게임

엔진(`Engine/`)과 분리된 게임 폴더다. 게임 하나 = 폴더 하나이고, 폴더 안에 C++ 코드는 없다.
모든 것이 `alice check` 로 검증되는 YAML 문서다.

| 게임 | 켜기 | 한 줄 | 원본 |
|---|---|---|---|
| [PUDDING BRAKE!](PuddingBrake/README.md) | `PuddingBrake/Play.bat` | 버튼 하나로 푸딩 카트를 몰아 접시 칸에 세운다 | MiniGameMatome/PuddingBrake (Unity) |
| [HUSH HONK!](HushHonk/README.md) | `HushHonk/Play.bat` | 경적이 박자선에 닿을 때 누르고, 잠든 고양이가 오면 멈추는 16박 리듬 | MiniGameMatome/HushHonk (Unity) |

## 켜는 법

게임 폴더의 `Play.bat` 을 더블클릭한다. 처음 한 번은 엔진을 빌드한다
(Windows, Visual Studio 2022 이상 + "C++를 사용한 데스크톱 개발"). 그 외 설치할 것은 없다.

명령줄: `build\bin\AlicePlayer.exe Games\PuddingBrake`

## 게임 폴더 구조

```
<Game>/
  Play.bat            더블클릭 실행
  project.yaml        alice/project/1 — 시작 씬, 고정 스텝, 창 크기
  scenes/             alice/scene/1 — 액터, primitive/mesh, bind(상태→화면), text(HUD)
  behaviors/          alice/behavior/1 — variables, derive, tables, rules
  input/              alice/input/1 — 키·패드·마우스 → 행동 이름
  sounds/             alice/sound/1 — 합성음(synth) 또는 wav
  Assets/             공개 애셋만. 파일마다 CREDITS.md 에 출처·라이선스
```

## 개인 애셋 (로컬 전용)

`LocalAssets.example.yaml` 을 `LocalAssets.yaml` 로 복사하면 그 PC 에서만 개인 애셋 원본
(예: `D:/Perforce_Art`)을 쓴다. `LocalAssets.yaml` 은 `.gitignore` 에 있고,
`Scripts/asset_guard.py`(verify·CI 에서 실행)가 출처 없는 바이너리 애셋의 커밋을 막는다.

## 새 게임 옮기기

1. `Games/<Game>/` 을 만들고 위 구조로 문서를 쓴다. 시작은 기존 게임 폴더를 복사해도 된다.
2. `build\bin\alice.exe check Games/<Game>` — 고치는 법까지 나온다.
3. `build\bin\alice.exe play Games/<Game> --replay=... --until=... --print=...` — 화면 없이 판정 확인.
4. `Engine/Tests/Play_Tests.cpp` 에 원본 기획서의 완료 기준을 테스트로 옮긴다.
5. 엔진에 없는 기능이 필요하면 그게 다음 엔진 작업이다. 게임 쪽에 C++ 를 넣지 않는다.
