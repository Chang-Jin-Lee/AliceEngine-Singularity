# SEE-07 · verify.ps1 이 Windows PowerShell 5.1 에서 파싱부터 실패

```
상태: 대기
크기: S
선행: 없음
담당: -
```

## 무엇을

`powershell -File Scripts/verify.ps1` (Windows PowerShell 5.1) 이 돌게 한다.

## 왜

`Scripts/verify.ps1` 은 BOM 없는 UTF-8 이다. 5.1 은 BOM 없는 스크립트를 시스템 코드
페이지(한국어 Windows 는 cp949)로 읽는다. 한글 문자열 안의 바이트가 따옴표를 삼켜
`식에 닫는 ')'가 없습니다` 로 파싱이 깨진다. `pwsh` 7 은 UTF-8 이 기본이라 돈다.

AGENTS.md 는 "커밋 전에 항상 `verify`" 라고 하는데, Windows 에 기본으로 깔린 셸로는
그것이 안 된다. `build.ps1` 은 파싱은 되지만 출력 한글이 깨진다.
(2026-12-14, origin/main f934dad 에서 확인)

## 완료 기준

- [ ] `powershell -NoProfile -File Scripts/verify.ps1 -SkipBuild` 이 5.1 에서 통과
- [ ] `pwsh` 7 에서도 통과
- [ ] `.ps1` 의 인코딩이 다시 어긋나면 잡는 검사 (예: `.gitattributes` 또는 CI 의 파싱 검사)

## 건드리는 파일

```
Scripts/*.ps1
.gitattributes
```

## 건드리면 안 되는 것

스크립트의 동작. 인코딩만 바꾼다.
