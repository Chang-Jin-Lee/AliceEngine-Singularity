# HUSH HONK! (쉿, 빵빵!)

**경적이 박자선에 닿는 순간 한 번 누른다. 잠든 고양이가 닿으면 손을 멈춘다.**

원본 기획: `MiniGameMatome/HushHonk/DESIGN.md` (Unity 판). 이 폴더는 같은 게임을
AliceEngine 으로 옮긴 것이다. **게임 로직은 전부 YAML 문서이고 C++ 코드는 없다.**
Unity 쪽 애셋(폰트·재질·음원)은 하나도 가져오지 않았다. 그림은 기본 도형, 소리는 엔진 합성음이다.

![고양이를 깨운 순간](../_Media/HushHonk/wake.png)

## 켜기

`Play.bat` 더블클릭. 처음 한 번은 엔진을 빌드한다(Visual Studio 2022+ C++ 워크로드 필요).
명령줄: `build\bin\AlicePlayer.exe Games\HushHonk`

| 동작 | 키보드 | 마우스 / 게임패드 |
|---|---|---|
| 경적 | Space | 왼쪽 버튼 / A |
| 시작 · 다시 하기 | Enter | A |
| 일시정지 · 계속 | Esc | Menu |

창이 초점을 잃으면 저절로 멈춘다. 돌아와서 Esc 로 계속한다.

## 기대 결과

- 첫 화면에 경적(돌출된 원뿔 + 빨간 고무공)과 고양이(평평한 원판 + 귀) 아이콘, 그 아래 `경적은 눌러요` / `고양이는 쉬어요`.
- Enter 를 누르면 0.6초 전에 큐가 오른쪽에서 나타나 굵은 박자선으로 온다. 박 중심에 선이 잠깐 굵어지고 딸깍 소리가 난다.
- 경적 큐가 선에 닿을 때 누르면 `정박!`(±65ms, 100점) 또는 `근접`(±140ms, 60점). 선 왼쪽에서 풍선이 펴진다.
- 고양이 큐 동안 누르지 않으면 `쉿`(40점), 꼬리가 한 번 흔들린다. 누르면 `깼다!` — 고양이가 튀어 오르고 눈을 뜨고,
  관악대가 악기를 숨긴다(0.38초).
- 16박(8.75초) 뒤 결과: 성공 슬롯·정박·깨움·점수와 메달(성공 12 브론즈, 16 실버, 16 + 경적 전부 정박 골드).
  경적에만 정확히 누르면 **1240점 골드**다.

## 파일

| 파일 | 내용 |
|---|---|
| `project.yaml` | 시작 씬, **200Hz** 고정 스텝(한 틱 5ms — 판정 경계가 틱에 정확히 떨어진다), 창 크기 |
| `behaviors/band.behavior.yaml` | **게임 규칙 전부** — 곡 시계, 슬롯 열고 닫기, 판정, 점수, 메달, 일시정지 |
| `scenes/nap.scene.yaml` | 화면 구성. 큐 16개는 `repeat: chart` 액터 하나가 차트 행마다 펼친다 |
| `input/default.input.yaml` | 키·마우스·패드 → Honk / Start / Pause |
| `sounds/*.sound.yaml` | 합성 효과음(파일 없음) |

## 화면 없이 확인하기

```powershell
build\bin\alice.exe play Games/HushHonk --check
# 무입력: 6쉼 · 240점 (8.75초 = 1750틱에 결과)
build\bin\alice.exe play Games/HushHonk --replay="Start*1" --until="state == \"result\"" --print=score,hushes,misses,medal
# 1.00초에 누르고 끝까지 유지: 1정박 · 6쉼 · 340점 (Start 뒤 199틱 = 995ms, 그다음 틱이 1000ms)
build\bin\alice.exe play Games/HushHonk --replay="Start*1, -*199, Honk*2000" --until="state == \"result\"" --print=score,perfects
# 장면 하나를 PNG 로
build\bin\AlicePlayer.exe Games/HushHonk --replay="Start*1, -*199, Honk*1, -*99, Honk*1, -*99, Honk*1, -*30" --shot=wake.png
```

`Engine/Tests/Play_Tests.cpp` 의 `HushHonk.*` 가 기획서의 판정 기준을 자동으로 확인한다
(표의 네 입력 1240/1200/240/340점, 메달 경계(성공 12 브론즈·11 미달, 근접 하나면 골드 대신 실버), 65·140ms 경계, 슬롯 앞 250ms 포함·뒤 250ms 제외, 1.75초 깨움,
한 슬롯 한 번 판정, 일시정지 전후 같은 기록, 쥔 채 재개한 버튼 무시, 초점 상실 일시정지, 즉시 재시작, 차트 간격 500ms 이상).

## 현재 제한

- **입력 시각은 틱 단위다.** 헤드리스 리플레이는 5ms 단위로 정확하지만, 창에서는 키를 렌더 프레임마다
  한 번 읽으므로(60Hz 면 최대 약 16ms 늦음) 실제 누른 시각과 판정 시각이 그만큼 어긋날 수 있다.
  OS 입력 메시지의 시각표를 게임 시계로 옮기는 일은 아직 없다.
- **최고점·최고 메달을 저장하지 않는다.** 엔진에 기기 저장(세이브)이 아직 없다.
- 결과의 `다시 보기`(깨운 순간 앞뒤 1초 재생), 연습 모드(0.75배), 곡 선택(데모 3곡)은 아직 없다.
- 소리는 박자음·경적·판정음만이다. 배경 음악 없음. `--mute` 로 꺼도 판정은 같다.
- 연주자(트윈테일)·관악대·고양이는 기본 도형이다. 큐의 `Z` 는 막대 세 개로 그렸다.
