# PUDDING BRAKE! (푸딩 급제동!)

**버튼 하나로 푸딩 카트를 달려서 접시 칸에 세워라. 멈춘 다음에도 푸딩은 한 번 더 출렁인다.**

원본 기획: `MiniGameMatome/PuddingBrake/DESIGN.md` (Unity 판). 이 폴더는 같은 게임을
AliceEngine 으로 옮긴 것이다. **게임 로직은 전부 YAML 문서이고 C++ 코드는 없다.**

![주행 중](../_Media/PuddingBrake/drive.png)

## 켜기

`Play.bat` 더블클릭. 처음 한 번은 엔진을 빌드한다(Visual Studio 2022+ C++ 워크로드 필요).

| 동작 | 키보드 | 게임패드 |
|---|---|---|
| 주행 | Space 누름 유지 · 떼면 제동 (마우스 왼쪽도 됨) | A |
| 다시 하기(결과 화면) | R / Enter | A |
| 일시정지 | Esc | Menu |

바닥의 회색 점이 **지금 떼면 멈출 위치**다. 초록 접시 칸에 들어오면 노랗게 바뀐다.
턱(갈색 띠) 앞 주황 띠는 제동 예고다. 빠르게 턱을 넘으면 푸딩이 크게 출렁여 쏟아진다.

## 파일

| 파일 | 내용 |
|---|---|
| `project.yaml` | 시작 씬, 60Hz 고정 스텝, 창 크기 |
| `behaviors/course.behavior.yaml` | **게임 규칙 전부** — 카트 적분, 푸딩 스프링, 판정, 점수, 상태 흐름 |
| `scenes/a1.scene.yaml` | 화면 구성. `bind` 로 상태를 도형·카메라·HUD 에 잇는다 |
| `input/default.input.yaml` | 키·패드 → Drive / Retry / Pause |
| `sounds/*.sound.yaml` | 합성 효과음(파일 없음) |

## 화면 없이 확인하기

```powershell
# 로딩·검증
build\bin\alice.exe play Games/PuddingBrake --check
# 설계 문서의 입력 표 1번: 82 스텝 누르고 뗀다 → 4.981m 에 정차해야 한다
build\bin\alice.exe play Games/PuddingBrake --replay="Drive*82" --until="state == \"stamp\"" --print=lastStop,t,lastGain
# 코스 전체
build\bin\alice.exe play Games/PuddingBrake --replay="Drive*82, -@order == 1, Drive*120, -@order == 2, Drive*74, -*40, Drive*58, -@order == 3, Drive*74, -*42, Drive*59, -*43, Drive*61" --until="state == \"result\"" --print=stamps,score
# 장면 하나를 PNG 로
build\bin\AlicePlayer.exe Games/PuddingBrake --replay="Drive*70" --shot=drive.png
```

`Engine/Tests/Play_Tests.cpp` 의 `PuddingBrake.*` 가 DESIGN.md 7장 완료 기준을 자동으로 확인한다
(정차 위치 4건 ±0.02m, 지나침·쏟음·시간 초과 재현, 덧가속, 버튼 새어 들어가지 않음, 예상점 일치, 일시정지).

## 현재 제한

- 손님은 VRoid 공식 샘플 캐릭터(`Assets/characters/guest.vrm`, 출처는 `Assets/characters/CREDITS.md`)다.
- 직원(`characters/server`)은 저장소에 모델이 없다. 그 PC 의 `Games/LocalAssets.yaml` 에 적으면 그 모델을,
  없으면 기본 도형을 그린다. 손님도 `characters/guest` 를 적으면 개인 모델이 이긴다.
- 모델은 바인드 포즈(팔만 내림)로 서 있다. 걷기·표정 애니메이션은 아직 없다.
- 기록 저장·정차점 스티커·코스 B1~D1·언어 전환·흔들림 설정은 아직 없다.
- 그림자 없음(반램버트 + 반구 앰비언트만).
