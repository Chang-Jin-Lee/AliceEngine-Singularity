# MON-07 · 플레이어 렌더 경로 (Frame → D3D11, 합성음, 창)

```
상태: 완료
크기: M
선행: SID-08
담당: Claude (hub, games/puddingbrake-port)
```

## 무엇을

`play::Frame` 하나만 받아 그리는 `Alice.Render`(D3D11), sound 문서를 내는 `Alice.Audio`(WinMM),
창·입력·고정 스텝 루프의 `AlicePlayer`, 더블클릭 실행 `Games/<게임>/Play.bat`.
`--shot` 은 창 없이 오프스크린으로 그려 PNG 를 남긴다(데스크톱 없는 SSH 세션에서도 된다).

## 왜

MON-02(RHI D3D11 백엔드)가 비어 있어 게임을 화면에 띄울 길이 없었다. 공개면을 Frame 하나로 좁혀
지금 그려 보고, 무엇이 필요한지 안 다음 안쪽을 RHI 로 바꾼다. MON-02 를 대체하지 않는다.

## 완료 기준

- [x] `Games/PuddingBrake/Play.bat` 더블클릭으로 플레이(처음이면 빌드)
- [x] `AlicePlayer --replay=Drive*82 --until=... --shot=a.png` 가 허브·w1 에서 같은 장면(tick 163, +174)
- [x] 한글 HUD(GDI 래스터 캐시), 4x MSAA, 서드파티 0
- [ ] 안쪽을 MON-02 RHI 로 옮긴다 (MON-02 이후)

## 건드리는 파일

```
Engine/Render/*  Engine/Audio/*  Tools/AlicePlayer/*  Tools/Forge/*  Games/*/Play.bat
```

## 건드리면 안 되는 것

`Engine/RHI/*` — MON-01/02 의 계약은 그대로 둔다.
