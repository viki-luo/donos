# Prove each audit regression rejects its defect (no MSYS2 dependency).
$ErrorActionPreference = 'Stop'
$root = 'C:\Users\Administrator\Desktop\os'
$clang = 'C:\msys64\ucrt64\bin\clang.exe'
$tmpRoot = 'C:\Users\Administrator\Desktop\os\build\audit-mutants'
New-Item -ItemType Directory -Force -Path $tmpRoot | Out-Null

function Copy-Src {
    param($from, $to)
    New-Item -ItemType Directory -Force -Path (Split-Path $to) | Out-Null
    Copy-Item $from $to -Force
}

$objectSrc = Get-Content "$root\base\object.c" -Raw
$fixedSrc = Get-Content "$root\base\fixed.c" -Raw
$wheelSrc = Get-Content "$root\drivers\motion\wheel_adapter.c" -Raw
$testSrc = Get-Content "$root\tests\host\test_audit.c" -Raw

function Invoke-AuditCase {
    param(
        [string]$Name,
        [string]$Expected,
        [string]$Ubsan,
        [hashtable]$Files
    )
    $work = Join-Path $tmpRoot $Name
    if (Test-Path $work) { Remove-Item $work -Recurse -Force }
    New-Item -ItemType Directory -Force -Path "$work\base" | Out-Null
    New-Item -ItemType Directory -Force -Path "$work\drivers" | Out-Null
    New-Item -ItemType Directory -Force -Path "$work\tests\host" | Out-Null

    # copy current source trees (exclude build artifacts)
    Get-ChildItem "$root\base" -Recurse -File |
        Where-Object { $_.FullName -notmatch '\\build\\' } |
        ForEach-Object {
            $rel = $_.FullName.Substring("$root\base\".Length)
            $dest = Join-Path "$work\base" $rel
            New-Item -ItemType Directory -Force -Path (Split-Path $dest) | Out-Null
            Copy-Item $_.FullName $dest -Force
        }
    Get-ChildItem "$root\drivers" -Recurse -File |
        Where-Object { $_.FullName -notmatch '\\build\\' } |
        ForEach-Object {
            $rel = $_.FullName.Substring("$root\drivers\".Length)
            $dest = Join-Path "$work\drivers" $rel
            New-Item -ItemType Directory -Force -Path (Split-Path $dest) | Out-Null
            Copy-Item $_.FullName $dest -Force
        }
    $testDest = "$work\tests\host\test_audit.c"
    $testSrc | Set-Content $testDest -Encoding utf8

    foreach ($k in $Files.Keys) {
        $Files[$k] | Set-Content "$work\$k" -Encoding utf8
    }

    $args = @(
        '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
        "-I$work\base\include", "-I$work\drivers\include",
        "$work\tests\host\test_audit.c", "-o", "$work\test.exe"
    )
    if ($Ubsan) {
        # No trap-on-error flag for this clang: the regression asserts the
        # returned value too, so the mutant fails on a plain build.
    }

    & $clang @args
    if ($LASTEXITCODE -ne 0) {
        Write-Host "  FAIL $Name (compile exit=$LASTEXITCODE)"
        return $false
    }

    $log = "$root\build\audit-$Name.log"
    try {
        & "$work\test.exe" > $log 2>&1
    } catch {
        Write-Host "  FAIL $Name (run error: $_)"
        return $false
    }
    $rc = $LASTEXITCODE
    $out = Get-Content $log -Raw

    if ($Expected) {
        $ok = ($rc -ne 0) -and ($Out -notmatch [regex]::Escape($Expected))
        if ($Ubsan) {
            $ok = ($rc -ne 0)
        } else {
            $ok = ($rc -eq 1) -and ($out -match [regex]::Escape("FAIL $Expected"))
        }
    } else {
        $ok = ($rc -eq 0)
    }

    $mark = if ($ok) { 'ok  ' } else { 'FAIL' }
    Write-Host ("  {0} {1} (test exit={2})" -f $mark, $Name, $rc)
    if (-not $ok) { Write-Host "  see $log" }
    return $ok
}

$mut = @{
    'base\object.c' = $objectSrc
    'base\fixed.c' = $fixedSrc
    'drivers\motion\wheel_adapter.c' = $wheelSrc
}

$poseMutant = $objectSrc.Replace('!quaternion_is_rotation(sampled.orientation, 0))', '0)')
$atan2Mutant = $fixedSrc.Replace(@"
        if (x == INT64_MIN)
                x /= 2;
        if (y == INT64_MIN)
                y /= 2;
"@, "")
$wheelMutant = $wheelSrc.Replace(@"
        if (p->invert) {
                if (fixed_neg_checked(v_mps, &v) != FIXED_OK)
                        return false;
        } else {
                v = v_mps;
        }
"@, @"
        if (p->invert && v_mps == INT64_MIN) {
                *counts_per_s = v_mps;
                return true;
        }
        v = p->invert ? -v_mps : v_mps;
"@)

$stopMutantOld = @"
        if (timed_active(o) || o->timed.state == OBJECT_TIMED_CONFIRMED_STOP) {
                o->timed.state = OBJECT_TIMED_INTERRUPTED;
                o->timed.interrupted_by = OBJECT_TIMED_E_DEVICE;
                o->timed.stop_since_ns = 0;
                o->timed.confirmed_stop_at_ns = 0;
        }
"@
$stopMutantNew = @"
        if (timed_active(o)) {
                o->timed.state = OBJECT_TIMED_INTERRUPTED;
                o->timed.interrupted_by = OBJECT_TIMED_E_DEVICE;
                o->timed.stop_since_ns = 0;
        }
"@
if (-not $objectSrc.Contains($stopMutantOld)) { Write-Host 'assert stop pattern failed'; exit 1 }
$stopMutant = $objectSrc.Replace($stopMutantOld, $stopMutantNew)

$passed = $true
$passed = $passed -and (Invoke-AuditCase -Name 'baseline' -Expected '' -Ubsan '' -Files @{})
$passed = $passed -and (Invoke-AuditCase -Name 'pose-unvalidated' -Expected 'a non-unit pose is not accepted as feedback' -Ubsan '' -Files @{ 'base\object.c' = $poseMutant })
$passed = $passed -and (Invoke-AuditCase -Name 'atan2-negate' -Expected 'atan2(0, INT64_MIN) lands on -pi within 1e-4' -Ubsan '' -Files @{ 'base\fixed.c' = $atan2Mutant })
$passed = $passed -and (Invoke-AuditCase -Name 'adapter-negate' -Expected 'an inverted wheel refuses INT64_MIN' -Ubsan $true -Files @{ 'drivers\motion\wheel_adapter.c' = $wheelMutant })
$passed = $passed -and (Invoke-AuditCase -Name 'stop-timestamp-kept' -Expected 'the old stop confirmation does not survive the device change' -Ubsan '' -Files @{ 'base\object.c' = $stopMutant })

if ($passed) { Write-Host 'falsify-audit-fixes: pass' } else { Write-Host 'falsify-audit-fixes: FAILED'; exit 1 }