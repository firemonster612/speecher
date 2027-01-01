# Install, launch, drive and tear down an isolated Speecher on a Windows VM.
# Remote shells often run as SYSTEM, but Speecher's pipe only answers its own user,
# so every app and CLI call runs as the desktop user through a scheduled task.
# Usage: spe.ps1 install <Speecher-Setup-x64.exe> | up [speecher args] | doctor | cli <args> | down
# $env:SPE_NAME picks the instance (default verify), $env:SPE_USER the desktop user (default admin).
$ErrorActionPreference = 'Stop'
$Name = if ($env:SPE_NAME) { $env:SPE_NAME } else { 'verify' }
$User = if ($env:SPE_USER) { $env:SPE_USER } else { 'admin' }
$Root = 'C:\spe'
$App = "$Root\app"
$Run = "$Root\run-$Name"
$ProfileKey = "HKCU\Software\io.github.firemonster612\speecher-$Name"

# Runs a cmd.exe line as the desktop user in their session. Returns its output
# lines and leaves its exit code in $script:Code.
function Invoke-AsUser([string]$Line, [switch]$NoWait) {
    New-Item -ItemType Directory -Force $Run | Out-Null
    $id = [guid]::NewGuid().ToString('N').Substring(0, 8)
    $script = "$Run\task-$id.cmd"
    $out = "$Run\task-$id.out"
    Set-Content $script -Encoding ascii -Value "@echo off`r`nset SPEECHER_INSTANCE=$Name`r`nset CLAUDE_CONFIG_DIR=$Run\claude`r`nset CLAUDE_CODE_OAUTH_TOKEN=`r`nset CLAUDE_CODE_OAUTH_CLIENT_ID=`r`nset CODEX_HOME=$Run\codex`r`n$Line > `"$out`" 2>&1`r`nexit /b %ERRORLEVEL%"
    $task = "spe-$Name-$id"
    $action = New-ScheduledTaskAction -Execute 'cmd.exe' -Argument "/c `"$script`""
    $principal = New-ScheduledTaskPrincipal -UserId $User -LogonType Interactive
    $settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit ([TimeSpan]::Zero) -AllowStartIfOnBatteries
    Register-ScheduledTask -TaskName $task -Action $action -Principal $principal -Settings $settings -Force | Out-Null
    Start-ScheduledTask $task
    if ($NoWait) { Start-Sleep 2; Unregister-ScheduledTask $task -Confirm:$false; return }
    do { Start-Sleep -Milliseconds 300 } while ((Get-ScheduledTask $task).State -eq 'Running')
    $script:Code = (Get-ScheduledTaskInfo $task).LastTaskResult
    Unregister-ScheduledTask $task -Confirm:$false
    if (Test-Path $out) { Get-Content $out }
}

# Whether the daemon answers. status can't tell: it prints idle when none runs.
function Test-Answers { [bool](@(Invoke-AsUser "`"$App\speecher.com`" history --json --limit 1") -match '^\[') }

function Get-AppPids { @(Get-Process speecher -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq "$App\speecher.exe" } | ForEach-Object Id) }

switch ($args[0]) {
    'install' {
        # /VERIFYINSTALL=1 stops a silent install from launching Speecher, as the
        # wrong user and not isolated. WaitForExit, not -Wait, which also waits
        # for anything the installer starts.
        $p = Start-Process $args[1] -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/VERIFYINSTALL=1', "/DIR=`"$App`"" -PassThru
        $p.WaitForExit()
        if ($p.ExitCode -ne 0) { throw "installer exited with $($p.ExitCode)" }
        icacls $Root /grant "${User}:(OI)(CI)F" | Out-Null
        "installed; doctor prints the version"
    }
    'up' {
        if (Test-Path "$Run\pids") { throw "spe-$Name is already up (pids $(Get-Content "$Run\pids"))" }
        Remove-Item -Recurse -Force $Run -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force $Run | Out-Null
        $before = Get-AppPids
        # Skip setup and automatic checks. What's new may open over Home.
        $seed = "reg add `"$ProfileKey\app`" /v setupCompleted /t REG_SZ /d true /f && reg add `"$ProfileKey\updates`" /v autoCheck /t REG_SZ /d false /f"
        Invoke-AsUser $seed | Out-Null
        $launch = ($args | Select-Object -Skip 1) -join ' '
        Invoke-AsUser "start `"`" `"$App\speecher.exe`" $launch" -NoWait
        for ($i = 0; $i -lt 60; $i++) {
            Start-Sleep 1
            $new = @(Get-AppPids | Where-Object { $_ -notin $before })
            if (-not $new) { continue }
            # Before it answers, so that down can stop one that never does.
            Set-Content "$Run\pids" ($new -join ' ')
            if (Test-Answers) {
                "spe-$Name ready (pid $($new -join ' '))"; exit 0
            }
        }
        throw "spe-$Name did not answer within 60 s; run down to stop it"
    }
    'doctor' {
        if (-not (Test-Path "$Run\pids")) { throw "spe-$Name is not up" }
        foreach ($id in (Get-Content "$Run\pids") -split ' ') {
            $proc = Get-Process -Id $id -ErrorAction SilentlyContinue
            if (-not $proc) { throw "FAIL: pid $id is gone" }
            "pid $id session $($proc.SessionId) $($proc.Path)"
        }
        if (-not (Test-Answers)) { throw "FAIL: spe-$Name runs but does not answer" }
        Invoke-AsUser "`"$App\speecher.com`" --version"
        Invoke-AsUser "`"$App\speecher.com`" status"
        reg query "HKU\$((New-Object Security.Principal.NTAccount $User).Translate([Security.Principal.SecurityIdentifier]).Value)\Software\io.github.firemonster612\speecher-$Name\app" /v setupCompleted
    }
    'cli' {
        $line = (($args | Select-Object -Skip 1) | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' '
        Invoke-AsUser "`"$App\speecher.com`" $line"
        "exit $script:Code"
    }
    'down' {
        if (Test-Path "$Run\pids") {
            Invoke-AsUser "`"$App\speecher.com`" quit" | Out-Null
            Start-Sleep 3
            foreach ($id in (Get-Content "$Run\pids") -split ' ') { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
        }
        Invoke-AsUser "reg delete `"$ProfileKey`" /f & rmdir /s /q `"%LOCALAPPDATA%\io.github.firemonster612\speecher-$Name`"" | Out-Null
        Remove-Item -Recurse -Force $Run -ErrorAction SilentlyContinue
        "spe-$Name down"
    }
    default { Get-Content $PSCommandPath -TotalCount 5 | ForEach-Object { $_ -replace '^# ?', '' }; exit 2 }
}
