# Autopilot 을 Windows 예약 작업으로 등록한다 (로그온 시 시작, 죽으면 10분 뒤 다시).
#   pwsh -File Tools/Forge/autopilot-service.ps1 -Task MON-09           # 등록 + 바로 시작
#   pwsh -File Tools/Forge/autopilot-service.ps1 -Task MON-09 -Remove   # 해제
# 멈춤만 하려면 C:\AliceForge\autopilot\STOP 파일을 만든다(예약 작업은 남는다).
param([Parameter(Mandatory)][string]$Task, [switch]$Remove)
$ErrorActionPreference = 'Stop'
$name = "AliceAutopilot-$Task"
if ($Remove) { Unregister-ScheduledTask -TaskName $name -Confirm:$false; "해제: $name"; return }
$repo = (Resolve-Path "$PSScriptRoot\..\..").Path
$py = (Get-Command python).Source
$pwsh = (Get-Command pwsh).Source   # 예약 작업의 PATH 에는 pwsh 가 없을 수 있다(0x80070002)
$log = "C:\AliceForge\autopilot\service-$Task.log"
New-Item -ItemType Directory -Force (Split-Path $log) | Out-Null
$arg = "-NoProfile -WindowStyle Hidden -Command `"& '$py' '$repo\Tools\Forge\autopilot.py' run $Task *>> '$log'`""
$action = New-ScheduledTaskAction -Execute $pwsh -Argument $arg -WorkingDirectory $repo
$trigger = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 10) -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName $name -Action $action -Trigger $trigger -Settings $settings -Force | Out-Null
Start-ScheduledTask -TaskName $name
"등록·시작: $name  (기록: $log, 멈춤: C:\AliceForge\autopilot\STOP)"
