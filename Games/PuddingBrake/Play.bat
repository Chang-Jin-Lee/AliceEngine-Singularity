@echo off
rem PUDDING BRAKE! 실행. 더블클릭하면 된다. 엔진이 아직 빌드되지 않았으면 먼저 빌드한다.
chcp 65001 >nul
setlocal
set "ROOT=%~dp0..\.."
set "PLAYER=%ROOT%\build\bin\AlicePlayer.exe"
if not exist "%PLAYER%" (
    echo [AliceEngine] 처음 실행이라 엔진을 빌드합니다. 1~3분 걸립니다...
    where pwsh >nul 2>nul && (
        pwsh -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\Scripts\build.ps1"
    ) || (
        powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\Scripts\build.ps1"
    )
)
if not exist "%PLAYER%" (
    echo [AliceEngine] 빌드에 실패했습니다. Visual Studio 2022 이상과 "C++ 데스크톱 개발" 워크로드가 필요합니다.
    pause
    exit /b 1
)
start "" "%PLAYER%" "%~dp0." %*
