param(
    [switch]$Apply,
    [switch]$IHaveReadTheInventory,
    [switch]$IncludeClaimProtected
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
$NuwaRoot = Split-Path -Parent $RepoRoot
$BuildkitRoot = Join-Path (Split-Path -Parent $NuwaRoot) "buildkit"
$OutDir = Join-Path $RepoRoot "out"
$ExpectedParent = [System.IO.Path]::GetFullPath($OutDir)

if (-not (Test-Path -LiteralPath $OutDir -PathType Container)) {
    Write-Error "Missing out directory: $OutDir"
    exit 1
}

function Get-EntryBytes {
    param([System.IO.FileSystemInfo]$Entry)
    if ($Entry.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        return [int64]0
    }
    if (-not $Entry.PSIsContainer) {
        return [int64]$Entry.Length
    }
    $opts = [System.IO.EnumerationOptions]::new()
    $opts.RecurseSubdirectories = $true
    $opts.IgnoreInaccessible = $true
    $opts.AttributesToSkip = [IO.FileAttributes]::ReparsePoint -bor [IO.FileAttributes]::System
    [int64]$sum = 0
    try {
        $di = [System.IO.DirectoryInfo]::new($Entry.FullName)
        foreach ($fi in $di.EnumerateFiles('*', $opts)) {
            try { $sum += $fi.Length } catch {}
        }
    } catch {}
    return $sum
}

function Get-LivePids {
    $winPids = [System.Collections.Generic.HashSet[int]]::new()
    foreach ($p in (Get-Process -ErrorAction SilentlyContinue)) {
        [void]$winPids.Add($p.Id)
    }
    $wslPids = [System.Collections.Generic.HashSet[int]]::new()
    try {
        $raw = & wsl -e ps -e -o pid= 2>$null
        if ($LASTEXITCODE -eq 0 -and $raw) {
            foreach ($line in $raw) {
                $t = $line.Trim()
                if ($t -match '^\d+$') {
                    [void]$wslPids.Add([int]$t)
                }
            }
        }
    } catch {}
    return [PSCustomObject]@{ Win = $winPids; Wsl = $wslPids }
}

function Test-PidAlive {
    param([int]$PidValue, $LivePids)
    return ($LivePids.Win.Contains($PidValue) -or $LivePids.Wsl.Contains($PidValue))
}

function Get-DisplayRelPath {
    param([string]$FullPath)
    $norm = $FullPath -replace '\\', '/'
    $repoNorm = ($RepoRoot -replace '\\', '/') + '/'
    $bkNorm = ($BuildkitRoot -replace '\\', '/') + '/'
    if ($norm.StartsWith($repoNorm, [StringComparison]::OrdinalIgnoreCase)) {
        return $norm.Substring($repoNorm.Length)
    }
    if ($norm.StartsWith($bkNorm, [StringComparison]::OrdinalIgnoreCase)) {
        return "buildkit/" + $norm.Substring($bkNorm.Length)
    }
    return $norm
}

# Rule 1: Scan profiles/nuwa/ and buildkit/bk/
$SearchFiles = [System.Collections.Generic.List[System.IO.FileInfo]]::new()
$ProfileDir = Join-Path $RepoRoot "profiles\nuwa"
if (Test-Path -LiteralPath $ProfileDir -PathType Container) {
    Get-ChildItem -LiteralPath $ProfileDir -File | Where-Object {
        $_.Extension -in @('.json', '.py', '.toml', '.sh')
    } | Sort-Object {
        if ($_.Name -eq 'profile.json') { "0_" + $_.Name } else { "1_" + $_.Name }
    } | ForEach-Object { $SearchFiles.Add($_) }
}
$BkPyDir = Join-Path $BuildkitRoot "bk"
if (Test-Path -LiteralPath $BkPyDir -PathType Container) {
    Get-ChildItem -LiteralPath $BkPyDir -Filter "*.py" -File | Sort-Object Name | ForEach-Object { $SearchFiles.Add($_) }
}

$FileLinesCache = @{}
foreach ($sf in $SearchFiles) {
    try {
        $FileLinesCache[$sf.FullName] = [System.IO.File]::ReadAllLines($sf.FullName)
    } catch {
        $FileLinesCache[$sf.FullName] = @()
    }
}

# Rule 2: Parse profiles/nuwa/profile.json for external-input / node inputs under out/
$ProfileJsonPath = Join-Path $RepoRoot "profiles\nuwa\profile.json"
$ProfileExternalHits = @{}
if (Test-Path -LiteralPath $ProfileJsonPath -PathType Leaf) {
    $pjLines = $FileLinesCache[$ProfileJsonPath]
    $pjObj = (Get-Content -LiteralPath $ProfileJsonPath -Raw) | ConvertFrom-Json
    $declaredOutPaths = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    if ($pjObj.nodes) {
        foreach ($prop in $pjObj.nodes.PSObject.Properties) {
            $node = $prop.Value
            if ($node.inputs) {
                foreach ($inp in $node.inputs) {
                    if ($inp.path -and ($inp.origin -eq 'external-input' -or $inp.kind -eq 'external' -or $inp.path -match '(^|[/\\])out[/\\]')) {
                        [void]$declaredOutPaths.Add([string]$inp.path)
                    }
                }
            }
        }
    }
    foreach ($dp in $declaredOutPaths) {
        if ($dp -match '(?:^|[/\\])out[/\\]([^/\\]+)') {
            $topName = $Matches[1]
            if (-not $ProfileExternalHits.ContainsKey($topName)) {
                $lineNum = 0
                for ($i = 0; $i -lt $pjLines.Count; $i++) {
                    if ($pjLines[$i] -like "*$dp*") {
                        $lineNum = $i + 1
                        break
                    }
                }
                $tag = if ($lineNum -gt 0) { "profile.json:$lineNum external-input ($dp)" } else { "profile.json external-input ($dp)" }
                $ProfileExternalHits[$topName] = $tag
            }
        }
    }
}

# Rule 3: Explicit protections
$ExplicitKeep = @{
    "apple-inputs"                       = "external-input keep (out/apple-inputs/)"
    "latest"                             = "default buildkit output (out/latest)"
    "seed-full-20261125"                 = "Apple iOS 16 raw seed inputs"
    "root-external-policies-20261113"    = "Apple root external policies"
    "root-inputs-20261113"               = "Apple root inputs"
    "root-signing-20261113"              = "Apple root signing inputs"
    "dyld-cache-20261124"                = "Apple dyld shared cache"
    "ios16-system-trust-bundle-20261115-r1" = "Apple iOS 16 system trust bundle"
}

# Claim files (filename-only matching; never read .claimed file contents)
$ClaimFiles = @()
$RepoCacheDir = Join-Path $RepoRoot ".cache"
if (Test-Path -LiteralPath $RepoCacheDir -PathType Container) {
    $ClaimFiles += Get-ChildItem -LiteralPath $RepoCacheDir -Filter "*.claimed" -File
}
$NuwaCacheDir = Join-Path $NuwaRoot ".cache"
if (Test-Path -LiteralPath $NuwaCacheDir -PathType Container) {
    $ClaimFiles += Get-ChildItem -LiteralPath $NuwaCacheDir -Filter "*.claimed" -File
}

$ClaimPatterns = foreach ($cf in $ClaimFiles) {
    $stem = $cf.BaseName -replace '-[0-9a-f]{32}$', ''
    $tokens = $stem -split '-' | Where-Object {
        $_ -notin @('flash', 'boot', 'a', 'b', 'device', 'attempt', 'attempt1', 'attempt2', 'attempt3', 'probe', 'slot', 'flashboot')
    }
    $rounds = @($tokens | Where-Object { $_ -match '^r\d+$' })
    $core = @($tokens | Where-Object { $_ -notmatch '^2026\d{4}$' -and $_ -notmatch '^r\d+$' })
    [PSCustomObject]@{
        RelPath = Get-DisplayRelPath $cf.FullName
        Core    = @($core)
        Rounds  = @($rounds)
    }
}

function Find-ClaimMatch {
    param([string]$EntryName)
    $nameTokens = $EntryName -split '-'
    foreach ($cp in $ClaimPatterns) {
        if ($cp.Core.Count -lt 2) { continue }
        $allCore = $true
        foreach ($t in $cp.Core) {
            if ($nameTokens -notcontains $t) { $allCore = $false; break }
        }
        if (-not $allCore) { continue }
        if ($cp.Rounds.Count -gt 0) {
            $allRounds = $true
            foreach ($r in $cp.Rounds) {
                if ($nameTokens -notcontains $r) { $allRounds = $false; break }
            }
            if (-not $allRounds) { continue }
        }
        return $cp.RelPath
    }
    return $null
}

$LivePids = Get-LivePids
$Cutoff6h = (Get-Date).AddHours(-6)

$OutItems = Get-ChildItem -LiteralPath $OutDir -Force | Sort-Object Name

$SymlinkList = [System.Collections.Generic.List[object]]::new()
$KeepList = [System.Collections.Generic.List[object]]::new()
$ClaimList = [System.Collections.Generic.List[object]]::new()
$DeleteList = [System.Collections.Generic.List[object]]::new()

foreach ($item in $OutItems) {
    $name = $item.Name
    $absPath = [System.IO.Path]::GetFullPath($item.FullName)

    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        $target = try { $item.Target } catch { "" }
        $SymlinkList.Add([PSCustomObject]@{
            Name   = $name
            Path   = $absPath
            Bytes  = [int64]0
            Reason = "symlink -> $target (skipped)"
        })
        continue
    }

    $bytes = Get-EntryBytes $item
    $reasons = [System.Collections.Generic.List[string]]::new()

    if ($ProfileExternalHits.ContainsKey($name)) {
        $reasons.Add("R2:$($ProfileExternalHits[$name])")
    }

    if ($ExplicitKeep.ContainsKey($name)) {
        $reasons.Add("R3:$($ExplicitKeep[$name])")
    }

    $esc = [regex]::Escape($name)
    $pat = "(?<![A-Za-z0-9_.\\/-])out[/\\]$esc(?![A-Za-z0-9_.-])"
    foreach ($sf in $SearchFiles) {
        $lines = $FileLinesCache[$sf.FullName]
        $hitLine = 0
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match $pat) {
                $hitLine = $i + 1
                break
            }
        }
        if ($hitLine -gt 0) {
            $rel = Get-DisplayRelPath $sf.FullName
            $reasons.Add("R1:${rel}:${hitLine}")
            break
        }
    }

    $pidFile = if ($item.PSIsContainer) { Join-Path $absPath "launcher.pid" } else { $null }
    $hasPidFile = ($pidFile -and (Test-Path -LiteralPath $pidFile -PathType Leaf))
    $pidAlive = $false
    $pidVal = $null
    if ($hasPidFile) {
        $rawPid = (Get-Content -LiteralPath $pidFile -Raw -ErrorAction SilentlyContinue)
        if ($rawPid -and $rawPid.Trim() -match '^\d+$') {
            $pidVal = [int]$rawPid.Trim()
            $pidAlive = Test-PidAlive -PidValue $pidVal -LivePids $LivePids
        }
    }
    if ($item.PSIsContainer -and $item.LastWriteTime -ge $Cutoff6h -and $pidAlive) {
        $reasons.Add("R4:live-pid=$pidVal (mtime=$($item.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')))")
    }

    if ($reasons.Count -gt 0) {
        $KeepList.Add([PSCustomObject]@{
            Name   = $name
            Path   = $absPath
            Bytes  = $bytes
            Reason = ($reasons -join "; ")
        })
        continue
    }

    $claimHit = Find-ClaimMatch $name
    if ($claimHit) {
        $ClaimList.Add([PSCustomObject]@{
            Name  = $name
            Path  = $absPath
            Bytes = $bytes
            Claim = $claimHit
        })
        if ($IncludeClaimProtected) {
            $DeleteList.Add([PSCustomObject]@{
                Name  = $name
                Path  = $absPath
                Bytes = $bytes
                Note  = "CLAIM-PROTECTED ($claimHit)"
            })
        }
        continue
    }

    $DeleteList.Add([PSCustomObject]@{
        Name  = $name
        Path  = $absPath
        Bytes = $bytes
        Note  = "unreferenced"
    })
}

$mode = if ($Apply) { "APPLY" } else { "DRY-RUN" }

Write-Output "[$mode] === WHITELIST KEEP ($($KeepList.Count) items) ==="
[int64]$keepBytes = 0
foreach ($k in $KeepList) {
    $keepBytes += $k.Bytes
    Write-Output ("[$mode] KEEP | {0} | {1:N3} GB | {2}" -f $k.Path, ($k.Bytes / 1GB), $k.Reason)
}

Write-Output "[$mode] === SYMLINKS SKIPPED ($($SymlinkList.Count) items) ==="
foreach ($s in $SymlinkList) {
    Write-Output ("[$mode] SYMLINK | {0} | {1}" -f $s.Path, $s.Reason)
}

Write-Output "[$mode] === CLAIM-PROTECTED ($($ClaimList.Count) items) ==="
[int64]$claimBytes = 0
foreach ($c in $ClaimList) {
    $claimBytes += $c.Bytes
    $actionNote = if ($IncludeClaimProtected) { "INCLUDED-FOR-DELETE" } else { "protected by claim; pass -IncludeClaimProtected to include" }
    Write-Output ("[$mode] CLAIM-PROTECTED | {0} | {1:N3} GB | {2} | {3}" -f $c.Path, ($c.Bytes / 1GB), $c.Claim, $actionNote)
}

Write-Output "[$mode] === TO DELETE ($($DeleteList.Count) items) ==="
[int64]$delBytes = 0
[int]$deleted = 0
[int]$skipped = 0

if ($Apply -and -not $IHaveReadTheInventory) {
    foreach ($d in $DeleteList) {
        Write-Output ("  {0} ({1:N3} GB)" -f $d.Path, ($d.Bytes / 1GB))
    }
    Write-Error "Refusing to delete: pass both -Apply and -IHaveReadTheInventory after reviewing the inventory."
    exit 1
}

foreach ($d in $DeleteList) {
    $p = $d.Path
    $parent = [System.IO.Path]::GetDirectoryName($p)
    if ($parent -ne $ExpectedParent) {
        Write-Error -Message "SKIP (parent mismatch: $parent != $ExpectedParent): $p" -ErrorAction Continue
        $skipped++
        continue
    }
    if (-not (Test-Path -LiteralPath $p)) {
        Write-Warning "SKIP (missing): $p"
        $skipped++
        continue
    }
    $itemObj = Get-Item -LiteralPath $p -Force
    if ($itemObj.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        Write-Warning "SKIP (symlink): $p"
        $skipped++
        continue
    }
    if ($itemObj.PSIsContainer) {
        $hasReparse = Get-ChildItem -LiteralPath $p -Force -Recurse -ErrorAction SilentlyContinue |
            Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint } |
            Select-Object -First 1
        if ($hasReparse) {
            Write-Warning "SKIP (nested reparse point: $($hasReparse.FullName)): $p"
            $skipped++
            continue
        }
    }
    $pidPath = Join-Path $p "launcher.pid"
    if (Test-Path -LiteralPath $pidPath -PathType Leaf) {
        $rawP = Get-Content -LiteralPath $pidPath -Raw -ErrorAction SilentlyContinue
        if ($rawP -and $rawP.Trim() -match '^\d+$') {
            $pv = [int]$rawP.Trim()
            if (Test-PidAlive -PidValue $pv -LivePids $LivePids) {
                Write-Warning "SKIP (live PID $pv): $p"
                $skipped++
                continue
            }
        }
    }

    $delBytes += $d.Bytes
    Write-Output ("[$mode] DELETE | {0} | {1:N3} GB | {2}" -f $p, ($d.Bytes / 1GB), $d.Note)

    if ($Apply) {
        $removed = $false
        if ($itemObj.PSIsContainer) {
            $null = cmd /c rmdir /s /q "$p" 2>$null
            if ($LASTEXITCODE -eq 0 -and -not (Test-Path -LiteralPath $p)) {
                $removed = $true
            } else {
                $emptyDir = Join-Path ([System.IO.Path]::GetTempPath()) ("bk-empty-" + [guid]::NewGuid().ToString("N"))
                $null = New-Item -ItemType Directory -Path $emptyDir -Force
                try {
                    $null = & robocopy $emptyDir $p /MIR /XJ /NFL /NDL /NJH /NJS /NC /NS /NP 2>$null
                    $null = cmd /c rmdir /s /q "$p" 2>$null
                    if (-not (Test-Path -LiteralPath $p)) {
                        $removed = $true
                    } else {
                        [System.IO.Directory]::Delete("\\?\$p", $true)
                        $removed = -not (Test-Path -LiteralPath $p)
                    }
                } catch {
                    $removed = $false
                } finally {
                    Remove-Item -LiteralPath $emptyDir -Force -ErrorAction SilentlyContinue
                }
            }
        } else {
            $null = cmd /c del /f /q "$p" 2>$null
            if ($LASTEXITCODE -eq 0 -and -not (Test-Path -LiteralPath $p)) {
                $removed = $true
            } else {
                try {
                    [System.IO.File]::Delete("\\?\$p")
                    $removed = -not (Test-Path -LiteralPath $p)
                } catch {
                    $removed = $false
                }
            }
        }
        if ($removed) {
            $deleted++
        } else {
            Write-Warning "FAILED to delete: $p"
            $skipped++
        }
    }
}

Write-Output ("[$mode] Summary: keep={0} ({1:N3} GB) | symlinks={2} | claim_protected={3} ({4:N3} GB) | delete={5} ({6:N3} GB) | deleted={7} skipped={8}" -f `
    $KeepList.Count, ($keepBytes / 1GB), `
    $SymlinkList.Count, `
    $ClaimList.Count, ($claimBytes / 1GB), `
    $DeleteList.Count, ($delBytes / 1GB), `
    $deleted, $skipped)
