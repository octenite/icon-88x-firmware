param([Parameter(Mandatory)][string]$Log, [Parameter(Mandatory, ValueFromRemainingArguments)][string[]]$UsbflashArgs)
# Detached runner for tools/usbflash/usbflash.py: survives the agent's shell
# being killed (a session restart killed a J6 write midway on 2026-12-16).
# Start it with Start-Process so it is not a child of the agent's shell:
#   Start-Process powershell -WindowStyle Hidden -ArgumentList '-NoProfile','-File',
#     'tools\usbflash\run-detached.ps1','-Log','debug-probe\usbflash\run.log','flash','<image>','--go'
# Keeps the PC awake while it runs; writes "EXIT <code>" as the last line of $Log.
# usbflash.py writes its own detailed log and journal as well.
Add-Type -Name Pwr -Namespace U -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint f);'
[void][U.Pwr]::SetThreadExecutionState([uint32]2147483649)   # ES_CONTINUOUS | ES_SYSTEM_REQUIRED
$Root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $Root
$t0 = Get-Date
"START $($t0.ToString('o')) usbflash $($UsbflashArgs -join ' ')" | Out-File -Encoding utf8 $Log
$ErrorActionPreference = 'Continue'
& "$Root\.venv\Scripts\python.exe" -I "$Root\tools\usbflash\usbflash.py" @UsbflashArgs *>&1 |
    ForEach-Object { "$_" } | Out-File -Encoding utf8 -Append $Log
$code = $LASTEXITCODE
"elapsed $([int]((Get-Date) - $t0).TotalSeconds) s" | Out-File -Encoding utf8 -Append $Log
"EXIT $code" | Out-File -Encoding utf8 -Append $Log
[void][U.Pwr]::SetThreadExecutionState([uint32]2147483648)
