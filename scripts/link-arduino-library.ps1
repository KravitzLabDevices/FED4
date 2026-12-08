# Point the Arduino IDE FED4 library at this programming checkout.
#
# Arduino IDE compiles the library in <sketchbook>\libraries\FED4. This script
# replaces that folder with a directory junction to the checkout you edit, so
# firmware updates are loaded without copying files.
#
# Junctions (mklink /J) do not need Administrator. The previous library folder
# is renamed, not deleted.
#
# Example (close the Arduino IDE first):
#   powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\link-arduino-library.ps1 `
#     -Link "C:\Users\jkach\OneDrive\Documents\Arduino\libraries\FED4" `
#     -Target "E:\NeurotechHub\Programming\FED4"
#
# With no arguments, -Target is this repo and -Link is the sketchbook library
# folder the IDE is already using (or OneDrive\Documents\Arduino\libraries\FED4
# when that sketchbook exists).

[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [string]$Target,
    [string]$Link,
    [switch]$Force
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2.0

function Get-FullDir {
    param([Parameter(Mandatory = $true)][string]$Path)
    $clean = $Path
    if ($clean.StartsWith("\\?\")) {
        $clean = $clean.Substring(4)
    }
    return [System.IO.Path]::GetFullPath($clean).TrimEnd("\")
}

function Test-SamePath {
    param(
        [Parameter(Mandatory = $true)][string]$Left,
        [Parameter(Mandatory = $true)][string]$Right
    )
    $a = Get-FullDir $Left
    $b = Get-FullDir $Right
    return [string]::Equals($a, $b, [System.StringComparison]::OrdinalIgnoreCase)
}

function Test-ChildPath {
    param(
        [Parameter(Mandatory = $true)][string]$Parent,
        [Parameter(Mandatory = $true)][string]$Child
    )
    $parentFull = Get-FullDir $Parent
    $childFull = Get-FullDir $Child
    $prefix = $parentFull + "\"
    return $childFull.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)
}

function Read-SketchbookFromCliYaml {
    param([Parameter(Mandatory = $true)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) {
        return $null
    }
    $inDirectories = $false
    foreach ($line in (Get-Content -LiteralPath $Path)) {
        if ($line -match "^\s*directories\s*:") {
            $inDirectories = $true
            continue
        }
        if ($inDirectories -and $line -match "^\S") {
            $inDirectories = $false
        }
        if ($inDirectories -and $line -match "^\s*user\s*:\s*[`"']?(.+?)[`"']?\s*$") {
            $value = $Matches[1].Trim()
            if ($value.Length -gt 0) {
                return $value
            }
        }
    }
    return $null
}

function Read-SketchbookFromPreferences {
    param([Parameter(Mandatory = $true)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) {
        return $null
    }
    $hit = Select-String -LiteralPath $Path -Pattern "^sketchbook\.path=(.+)$" | Select-Object -First 1
    if (-not $hit) {
        return $null
    }
    return $hit.Matches[0].Groups[1].Value.Trim()
}

function Get-SketchbookCandidates {
    $candidates = New-Object System.Collections.Generic.List[string]
    $yaml = Join-Path $env:USERPROFILE ".arduinoIDE\arduino-cli.yaml"
    $fromYaml = Read-SketchbookFromCliYaml $yaml
    if ($fromYaml) {
        $candidates.Add($fromYaml)
    }
    $prefs = Join-Path $env:LOCALAPPDATA "Arduino15\preferences.txt"
    $fromPrefs = Read-SketchbookFromPreferences $prefs
    if ($fromPrefs) {
        $candidates.Add($fromPrefs)
    }
    if ($env:OneDrive) {
        $candidates.Add((Join-Path $env:OneDrive "Documents\Arduino"))
    }
    $candidates.Add((Join-Path $env:USERPROFILE "OneDrive\Documents\Arduino"))
    $candidates.Add((Join-Path $env:USERPROFILE "Documents\Arduino"))

    $unique = New-Object System.Collections.Generic.List[string]
    foreach ($candidate in $candidates) {
        if (-not $candidate) {
            continue
        }
        $already = $false
        foreach ($seen in $unique) {
            if (Test-SamePath $seen $candidate) {
                $already = $true
                break
            }
        }
        if (-not $already) {
            $unique.Add($candidate)
        }
    }
    return $unique
}

function Find-DefaultLink {
    $candidates = @(Get-SketchbookCandidates)
    foreach ($sketchbook in $candidates) {
        $library = Join-Path (Join-Path $sketchbook "libraries") "FED4"
        if (Test-Path -LiteralPath $library) {
            return (Get-FullDir $library)
        }
    }
    foreach ($sketchbook in $candidates) {
        if (Test-Path -LiteralPath $sketchbook) {
            return (Get-FullDir (Join-Path (Join-Path $sketchbook "libraries") "FED4"))
        }
    }
    return $null
}

function Assert-Fed4Checkout {
    param([Parameter(Mandatory = $true)][string]$Checkout)
    $props = Join-Path $Checkout "library.properties"
    $header = Join-Path (Join-Path $Checkout "src") "FED4.h"
    if (-not (Test-Path -LiteralPath $props)) {
        throw "Target is not a FED4 library checkout (missing library.properties): $Checkout"
    }
    $nameHit = Select-String -LiteralPath $props -Pattern "^name=(.+)$" | Select-Object -First 1
    if (-not $nameHit -or $nameHit.Matches[0].Groups[1].Value.Trim() -ne "FED4") {
        throw "Target library.properties is not name=FED4: $props"
    }
    if (-not (Test-Path -LiteralPath $header)) {
        throw "Target is not a FED4 library checkout (missing src\FED4.h): $Checkout"
    }
}

function Test-ReparsePoint {
    param([Parameter(Mandatory = $true)][string]$Path)
    # File.GetAttributes does not follow a junction, so the ReparsePoint flag stays visible.
    $attrs = [System.IO.File]::GetAttributes($Path)
    return [bool]($attrs -band [System.IO.FileAttributes]::ReparsePoint)
}

function Get-ReparseTarget {
    param([Parameter(Mandatory = $true)][string]$Path)
    $item = Get-Item -LiteralPath $Path -Force
    $targetProp = $item.PSObject.Properties["Target"]
    if ($targetProp -and $targetProp.Value) {
        $first = @($targetProp.Value) | Select-Object -First 1
        if ($first) {
            return [string]$first
        }
    }

    $parent = Split-Path -Parent $Path
    $leaf = Split-Path -Leaf $Path
    $listing = & cmd.exe /c "dir /AL `"$parent`"" 2>&1 | Out-String
    $pattern = "<(?:JUNCTION|SYMLINKD)>\s+" + [regex]::Escape($leaf) + "\s+\[(.+)\]"
    if ($listing -match $pattern) {
        return $Matches[1].Trim()
    }
    return $null
}

function Remove-LinkOnly {
    param([Parameter(Mandatory = $true)][string]$Path)
    # rmdir removes the junction itself. Remove-Item -Recurse can delete the target.
    & cmd.exe /c "rmdir `"$Path`""
    if ($LASTEXITCODE -ne 0) {
        throw "Could not remove existing link (rmdir exit $LASTEXITCODE): $Path"
    }
}

function New-DirectoryJunction {
    param(
        [Parameter(Mandatory = $true)][string]$LinkPath,
        [Parameter(Mandatory = $true)][string]$TargetPath
    )
    & cmd.exe /c "mklink /J `"$LinkPath`" `"$TargetPath`""
    if ($LASTEXITCODE -ne 0) {
        throw "mklink /J failed (exit $LASTEXITCODE). Close the Arduino IDE if the libraries folder is open, then run this script again."
    }
}

if (-not $Target) {
    $Target = Get-FullDir (Join-Path $PSScriptRoot "..")
} else {
    $Target = Get-FullDir $Target
}

if (-not $Link) {
    $Link = Find-DefaultLink
    if (-not $Link) {
        throw "Could not find an Arduino sketchbook. Pass -Link `"C:\Users\jkach\OneDrive\Documents\Arduino\libraries\FED4`"."
    }
} else {
    $Link = Get-FullDir $Link
}

Write-Host "FED4 checkout : $Target"
Write-Host "Arduino library: $Link"
Write-Host ""

Assert-Fed4Checkout $Target

if (Test-SamePath $Link $Target) {
    throw "Link and target are the same folder. Pass -Link `"C:\Users\jkach\OneDrive\Documents\Arduino\libraries\FED4`" and -Target `"E:\NeurotechHub\Programming\FED4`"."
}
$linkLeaf = Split-Path -Leaf $Link
if (-not [string]::Equals($linkLeaf, "FED4", [System.StringComparison]::OrdinalIgnoreCase)) {
    Write-Warning "Arduino looks up this library by folder name FED4. The link path is named '$linkLeaf'."
}
if ((Test-ChildPath $Target $Link) -or (Test-ChildPath $Link $Target)) {
    throw "Refusing to create a junction: one path is inside the other ($Link <-> $Target)."
}

$parent = Split-Path -Parent $Link
if (-not $parent) {
    throw "Link path has no parent folder: $Link"
}

$insideOneDrive = $Link -match "\\OneDrive\\" -or $Link -match "\\OneDrive - "
if ($insideOneDrive) {
    Write-Warning "The Arduino library path is inside OneDrive. OneDrive can replace a junction with a normal copy. If FED4 stops updating, exclude libraries\FED4 from OneDrive sync."
}

if (Test-Path -LiteralPath $Link) {
    if (Test-ReparsePoint $Link) {
        $existing = Get-ReparseTarget $Link
        if ($existing -and (Test-SamePath $existing $Target)) {
            Write-Host "Already linked. Arduino IDE loads $Target"
            Write-Host "Restart the Arduino IDE if it was open when this link was created."
            exit 0
        }
        if (-not $Force) {
            $shown = $existing
            if (-not $shown) { $shown = "(unreadable)" }
            throw "Arduino library path is already a link to $shown. Re-run with -Force to retarget it. The link is removed; the folder it points at is not."
        }
        if ($PSCmdlet.ShouldProcess($Link, "Replace existing link with junction to $Target")) {
            Remove-LinkOnly $Link
        }
    } else {
        $stamp = Get-Date -Format "yyyyMMdd-HHmmss"
        $backupName = "FED4.copy-before-junction-$stamp"
        $backupPath = Join-Path $parent $backupName
        if ($PSCmdlet.ShouldProcess($Link, "Rename existing folder to $backupName")) {
            try {
                Rename-Item -LiteralPath $Link -NewName $backupName
            } catch {
                throw "Could not rename the existing FED4 library folder. Close the Arduino IDE and any Explorer window on that folder, then run this script again. $($_.Exception.Message)"
            }
            Write-Host "Saved the old library copy as:"
            Write-Host "  $backupPath"
        }
    }
}

$createdLink = $false
if ($PSCmdlet.ShouldProcess($Link, "Create junction to $Target")) {
    if (-not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    New-DirectoryJunction $Link $Target

    $visible = Join-Path $Link "library.properties"
    if (-not (Test-Path -LiteralPath $visible)) {
        throw "The junction was created, but library.properties is not visible through it. OneDrive or another sync client may have blocked the link."
    }
    $created = Get-ReparseTarget $Link
    if (-not $created -or -not (Test-SamePath $created $Target)) {
        throw "Junction target mismatch. Expected $Target but the link points at $created."
    }
    $createdLink = $true
}

if (-not $createdLink) {
    if ($WhatIfPreference) {
        Write-Host "No changes made (-WhatIf)."
        exit 0
    }
    throw "Junction was not created."
}

Write-Host ""
Write-Host "Arduino IDE will load firmware from:"
Write-Host "  $Target"
Write-Host "Restart the Arduino IDE, then open the FED4 sketch you want to flash."
Write-Host "Edits in the programming checkout are what gets compiled. Do not copy the library back into Documents\Arduino\libraries."
exit 0
