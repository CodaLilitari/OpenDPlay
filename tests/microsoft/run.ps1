# Plays short sessions between OpenDPlay and Microsoft's own DirectPlay on one
# Windows machine and checks who heard whom. Processes are ended without a
# goodbye, paused, lose their connections, and use 127.0.0.1 as well as the
# machine's LAN address. Needs the legacy DirectPlay component, odp_actor.exe
# and a 32-bit dplay_actor.exe.
# See LICENSE, LICENSE-ADDENDUM.md and NOTICE.
param([Parameter(Mandatory)][string]$Actors)
$ErrorActionPreference = 'Stop'
$lan = (Get-NetIPConfiguration | Where-Object IPv4DefaultGateway | Select-Object -First 1).IPv4Address.IPAddress |
    Select-Object -First 1
if (-not $lan) { throw 'This check needs a network address other than 127.0.0.1.' }
$logs = Join-Path ([IO.Path]::GetTempPath()) ("odp-actors-" + [IO.Path]::GetRandomFileName())
$null = New-Item -ItemType Directory -Path $logs
$programs = @{ OpenDPlay = 'odp_actor.exe'; Microsoft = 'dplay_actor.exe' }
$failures = 0
$lastMicrosoft = [Diagnostics.Stopwatch]::StartNew()

function Enter-Actor([string]$program, [string]$name, [string[]]$arguments) {
    if ($program -eq 'Microsoft') {
        # Of two which start at the same instant one may find no session. This
        # happens with a Microsoft host as well.
        $early = 1000 - $script:lastMicrosoft.ElapsedMilliseconds
        if ($early -gt 0) { Start-Sleep -Milliseconds $early }
        $script:lastMicrosoft.Restart()
    }
    $process = Start-Process -FilePath (Join-Path $Actors $programs[$program]) -ArgumentList (@($name) + $arguments) `
        -WindowStyle Hidden -RedirectStandardOutput (Join-Path $logs "$name.out") -PassThru
    $null = $process.Handle # keeps ExitCode available
    $script:cast[$name] = $process
}
function Read-Log([string]$name) { @(Get-Content -LiteralPath (Join-Path $logs "$name.out")) }
function Get-Entry([string]$name, [int]$group) {
    $line = Read-Log $name | Select-String '^in (\d+) after (\d+) ms' | Select-Object -First 1
    if ($line) { $line.Matches[0].Groups[$group].Value } else { 99999 } # never got in
}
function Get-Id([string]$name) { Get-Entry $name 1 }
function Get-Count([string]$name, [string]$pattern) { @(Read-Log $name | Select-String $pattern).Count }
function Get-Delay([string]$name) { [int](Get-Entry $name 2) }
function Expect([string]$what, [bool]$ok) {
    Write-Host ("  {0} {1}" -f $(if ($ok) { 'ok    ' } else { 'FAILED' }), $what)
    if (-not $ok) { ++$script:failures; $script:sceneFailed = $true }
}
function Expect-Talk([string[]]$names) {
    foreach ($a in $names) {
        foreach ($b in $names) {
            if ($a -ne $b) { Expect "$a got an answer from $b" ([bool](Read-Log $a | Select-String "^answer $b ")) }
        }
    }
}
function Play([string]$title, [scriptblock]$scene, [scriptblock]$check) {
    Write-Host "`n$title"
    $script:cast = [ordered]@{}
    $script:sceneFailed = $false
    try {
        & $scene
        foreach ($process in $script:cast.Values) { $null = $process.WaitForExit(60000) }
        & $check
    } catch {
        Expect "the scene ran to its end: $_" $false
    } finally {
        foreach ($process in $script:cast.Values) { if (-not $process.HasExited) { Stop-Process -InputObject $process -Force } }
        if ($script:sceneFailed) {
            foreach ($name in $script:cast.Keys) { Write-Host "    --- $name"; Read-Log $name | ForEach-Object { Write-Host "    $_" } }
        }
        foreach ($name in $script:cast.Keys) {
            Remove-Item -LiteralPath (Join-Path $logs "$name.out") -ErrorAction SilentlyContinue
        }
    }
}
function Stop-Actor([string]$name) { Stop-Process -InputObject $script:cast[$name] -Force }

Play 'A player crashes and returns while a Microsoft guest plays on' {
    Enter-Actor OpenDPlay Host host, 24
    Enter-Actor Microsoft Witness $lan, 18
    Start-Sleep 4
    Enter-Actor OpenDPlay Crasher $lan, 60
    Start-Sleep 3
    Stop-Actor Crasher
    Start-Sleep 3
    Enter-Actor OpenDPlay Returned $lan, 6
} {
    Expect-Talk Host, Witness, Returned
    Expect 'Witness had an answer from Crasher' ([bool](Read-Log Witness | Select-String '^answer Crasher '))
    $id = Get-Id Crasher
    Expect 'the host saw Crasher leave' ((Read-Log Host) -contains "- $id")
    Expect 'Microsoft DirectPlay saw Crasher leave' ((Read-Log Witness) -contains "- $id")
    Expect "it returned at once ($(Get-Delay Returned) ms)" ((Get-Delay Returned) -lt 2000)
}

Play 'A Microsoft player crashes and returns' {
    Enter-Actor OpenDPlay Host host, 26
    Enter-Actor OpenDPlay Witness $lan, 22
    Enter-Actor Microsoft Crasher $lan, 60
    Start-Sleep 6
    Stop-Actor Crasher
    Start-Sleep 3
    Enter-Actor Microsoft Returned $lan, 6
} {
    Expect-Talk Host, Witness, Returned
    Expect 'Witness had an answer from Crasher' ([bool](Read-Log Witness | Select-String '^answer Crasher '))
    Expect "it returned in time ($(Get-Delay Returned) ms)" ((Get-Delay Returned) -lt 4500)
}

# The first newcomer has its own port by the time the other process ends. The
# second one gets the port of the dead player.
Play 'A dead player does not hold up Microsoft newcomers' {
    Enter-Actor OpenDPlay Host host, 24
    Enter-Actor OpenDPlay Dead $lan, 60
    Start-Sleep 2
    Enter-Actor Microsoft First $lan, 14
    Start-Sleep -Milliseconds 1200
    Stop-Actor Dead
    Start-Sleep 6
    Enter-Actor Microsoft Second $lan, 6
} {
    Expect-Talk Host, First, Second
    Expect "First came in ($(Get-Delay First) ms)" ((Get-Delay First) -lt 4500)
    Expect "Second came in ($(Get-Delay Second) ms)" ((Get-Delay Second) -lt 4500)
}

Play 'A guest is loading a level while a Microsoft newcomer arrives' {
    Enter-Actor OpenDPlay Host host, 24
    Enter-Actor OpenDPlay Busy $lan, 21, pause, 1, 9
    Start-Sleep 2
    Enter-Actor Microsoft Newcomer $lan, 14
} {
    Expect-Talk Host, Busy, Newcomer
    Expect "Newcomer came in ($(Get-Delay Newcomer) ms)" ((Get-Delay Newcomer) -lt 4500)
}

Play 'Players on the host''s machine use 127.0.0.1, a Microsoft guest does not' {
    Enter-Actor OpenDPlay Host host, 24
    Enter-Actor OpenDPlay Local 127.0.0.1, 21
    Start-Sleep 2
    Enter-Actor Microsoft Remote $lan, 14
    Start-Sleep 5
    Enter-Actor OpenDPlay Late 127.0.0.1, 6
} {
    Expect-Talk Host, Local, Remote, Late
}

Play 'A Microsoft guest searches with the password already typed' {
    Enter-Actor OpenDPlay Host host, 14, password, throwaway
    Start-Sleep 1
    Enter-Actor Microsoft Guest $lan, 6, password, throwaway
} {
    Expect-Talk Host, Guest
}

Play 'A Microsoft player returns to a game which is full because of its own ghost' {
    Enter-Actor OpenDPlay Host host, 20, places, 2
    Start-Sleep 1
    Enter-Actor Microsoft Crasher $lan, 60
    Start-Sleep 5
    Stop-Actor Crasher
    Start-Sleep 3
    Enter-Actor Microsoft Returned $lan, 6
} {
    Expect-Talk Host, Returned
    Expect 'the host saw Crasher leave' ((Read-Log Host) -contains "- $(Get-Id Crasher)")
}

# The host passes a goodbye on, so a Microsoft guest gets it twice.
Play 'Two players leave politely' {
    Enter-Actor OpenDPlay Host host, 24
    Start-Sleep 1
    Enter-Actor Microsoft Witness $lan, 19
    Enter-Actor OpenDPlay One $lan, 8
    Enter-Actor Microsoft Two $lan, 9
    Start-Sleep 13
    Enter-Actor Microsoft Late $lan, 5
} {
    Expect-Talk Host, Witness, Late
    foreach ($name in 'One', 'Two') {
        $id = Get-Id $name
        Expect "$name was in the game" ([bool](Read-Log Witness | Select-String "^answer $name "))
        Expect "the host saw $name leave" ((Read-Log Host) -contains "- $id")
        Expect "Microsoft DirectPlay saw $name leave once" ((Get-Count Witness "^- $id$") -eq 1)
    }
}

# After a long network failure everybody is introduced again, to be sure. Those
# who know each other already must not notice.
Play 'Connections break and Microsoft guests hear the introductions again' {
    Enter-Actor OpenDPlay Host host, 28, cut, 11
    Start-Sleep 1
    Enter-Actor Microsoft First $lan, 22
    Enter-Actor Microsoft Second $lan, 22
    Start-Sleep 3
    Enter-Actor OpenDPlay Guest $lan, 20, cut, 5
    Start-Sleep 11
    Enter-Actor Microsoft Late $lan, 6
} {
    Expect-Talk Host, First, Second, Guest, Late
    $id = Get-Id Guest
    foreach ($name in 'First', 'Second') {
        Expect "$name saw Guest arrive once" ((Get-Count $name "^\+ $id$") -eq 1)
        Expect "$name lost nobody before the end" ((Get-Count $name '^lost') -eq 0)
        Expect "Guest had answers from $name before and after" ((Get-Count Guest "^answer $name ") -eq 2)
        Expect "the host had answers from $name before and after" ((Get-Count Host "^answer $name ") -eq 2)
    }
}

# [MC-DPL4CS] 2.2.55, in both directions
Play 'An OpenDPlay host gives up on a Microsoft guest and tells it' {
    Enter-Actor OpenDPlay Host host, 12, dismiss, 6
    Start-Sleep 1
    Enter-Actor Microsoft Guest $lan, 8
} {
    Expect 'they were in the same game' ([bool](Read-Log Guest | Select-String '^answer Host '))
    Expect 'Microsoft DirectPlay lost the session' ((Read-Log Guest) -contains 'lost')
}

# Run Microsoft hosts last. Their shared discovery helper can keep the port
# after the game exits. Leave the helper to Windows.
Play 'A Microsoft host no longer knows an OpenDPlay guest and tells it' {
    Enter-Actor Microsoft Host host, 20
    Start-Sleep 2
    Enter-Actor OpenDPlay Guest $lan, 14, vanish, 4
} {
    Expect 'they were in the same game' ([bool](Read-Log Guest | Select-String '^answer Host '))
    Expect 'the host saw Guest leave' ((Read-Log Host) -contains "- $(Get-Id Guest)")
    Expect 'OpenDPlay lost the session' ((Read-Log Guest) -contains 'lost')
}

Play 'Four guests join a Microsoft host at once' {
    Enter-Actor Microsoft Host host, 18
    Start-Sleep 2
    Enter-Actor Microsoft M $lan, 10
    Start-Sleep -Milliseconds 1550
    foreach ($name in 'A', 'B', 'C') { Enter-Actor OpenDPlay $name $lan, 10 }
} {
    Expect-Talk Host, M, A, B, C
    foreach ($name in 'A', 'B', 'C') { Expect "$name came in at once ($(Get-Delay $name) ms)" ((Get-Delay $name) -lt 2000) }
}

Play 'Microsoft DirectPlay hosts while an OpenDPlay player crashes and returns' {
    Enter-Actor Microsoft Host host, 34
    Start-Sleep 2
    Enter-Actor OpenDPlay Witness $lan, 28
    Start-Sleep 3
    Enter-Actor OpenDPlay Crasher $lan, 60
    Start-Sleep 4
    Stop-Actor Crasher
    Start-Sleep 3
    Enter-Actor OpenDPlay Returned $lan, 14
} {
    # The host itself keeps the dead player for about 90 seconds.
    Expect-Talk Host, Witness, Returned
    Expect 'Returned recognized its old player ID' ((Read-Log Returned) -contains "previous $(Get-Id Crasher)")
    Expect 'Witness saw Crasher leave' ((Read-Log Witness) -contains "- $(Get-Id Crasher)")
    Expect 'Witness recognized the superseded ID' ((Read-Log Witness) -contains "previous $(Get-Id Crasher)")
    Expect "it returned at once ($(Get-Delay Returned) ms)" ((Get-Delay Returned) -lt 2000)
}

Write-Host "`nLAN address $lan, $failures failed expectation(s)"
[IO.Directory]::Delete($logs)
exit [int]($failures -ne 0)
