param(
    [string]$PortableZip = "",
    [string]$StageDir = "",
    [string]$OutputMsi = "HelixGram-win64.msi",
    [string]$Version = ""
)

$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = (Resolve-Path (Join-Path $scriptDir "..\..\..")).Path

function Resolve-ProductVersion {
    param([string]$InputVersion)
    $raw = $InputVersion
    if ([string]::IsNullOrWhiteSpace($raw)) {
        $verHeader = Join-Path $repoRoot "Telegram\SourceFiles\helix\helix_version.h"
        if (Test-Path $verHeader) {
            $m = Select-String -Path $verHeader -Pattern 'kVersionStr\s*=\s*"([^"]+)"' | Select-Object -First 1
            if ($m) {
                $raw = $m.Matches[0].Groups[1].Value
            }
        }
    }
    if ([string]::IsNullOrWhiteSpace($raw)) {
        throw "Could not determine HelixGram version."
    }
    $clean = $raw.Trim().TrimStart('v', 'V')
    $nums = @([regex]::Matches($clean, '\d+') | ForEach-Object { [int]$_.Value })
    if ($nums.Count -lt 3) {
        throw "Invalid version '$raw' (expected at least Major.Minor.Build)."
    }
    while ($nums.Count -lt 4) { $nums += 0 }
    return "{0}.{1}.{2}.{3}" -f $nums[0], $nums[1], $nums[2], $nums[3]
}

function New-DeterministicGuid {
    param([string]$Seed)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $hash = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("helixgram-msi-v1::$Seed"))
        $bytes = New-Object byte[] 16
        [Array]::Copy($hash, 0, $bytes, 0, 16)
        $bytes[7] = ($bytes[7] -band 0x0F) -bor 0x50
        $bytes[8] = ($bytes[8] -band 0x3F) -bor 0x80
        return ([Guid]::new($bytes)).ToString('D').ToUpperInvariant()
    } finally {
        $sha.Dispose()
    }
}

function Get-ShortHash {
    param([string]$Seed)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $hash = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($Seed))
        return ([BitConverter]::ToString($hash).Replace('-', '').Substring(0, 16))
    } finally {
        $sha.Dispose()
    }
}

function Escape-Xml {
    param([string]$Value)
    return [System.Security.SecurityElement]::Escape($Value)
}

$productVersion = Resolve-ProductVersion -InputVersion $Version
Write-Host "Building HelixGram Desktop MSI v$productVersion"

$workRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("helixgram_msi_" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $workRoot | Out-Null

try {
    $payloadDir = $StageDir
    if (-not [string]::IsNullOrWhiteSpace($PortableZip)) {
        if (-not (Test-Path $PortableZip)) {
            throw "Portable ZIP not found: $PortableZip"
        }
        $extractDir = Join-Path $workRoot "payload"
        New-Item -ItemType Directory -Force -Path $extractDir | Out-Null
        Expand-Archive -Path $PortableZip -DestinationPath $extractDir -Force
        $exeFile = Get-ChildItem -Path $extractDir -Recurse -Filter "HelixGram.exe" | Select-Object -First 1
        if (-not $exeFile) {
            throw "HelixGram.exe not found inside $PortableZip"
        }
        $payloadDir = $exeFile.Directory.FullName
    }

    if ([string]::IsNullOrWhiteSpace($payloadDir) -or -not (Test-Path (Join-Path $payloadDir "HelixGram.exe"))) {
        throw "Valid payload directory containing HelixGram.exe is required."
    }
    $payloadDir = (Resolve-Path $payloadDir).Path
    Write-Host "Payload root: $payloadDir"

    $files = Get-ChildItem -Path $payloadDir -Recurse -File | Sort-Object FullName
    if ($files.Count -eq 0) {
        throw "No files found under $payloadDir"
    }
    Write-Host ("Payload file count: {0}" -f $files.Count)

    $dirIdMap = @{ "" = "INSTALLFOLDER" }
    $dirChildren = @{ "" = New-Object System.Collections.Generic.List[string] }

    $dirs = Get-ChildItem -Path $payloadDir -Recurse -Directory | Sort-Object FullName
    foreach ($d in $dirs) {
        $rel = $d.FullName.Substring($payloadDir.Length).TrimStart('\', '/')
        $norm = $rel.Replace('/', '\')
        $dirId = "Dir_" + (Get-ShortHash $norm.ToLowerInvariant())
        $dirIdMap[$norm] = $dirId
        if (-not $dirChildren.ContainsKey($norm)) {
            $dirChildren[$norm] = New-Object System.Collections.Generic.List[string]
        }
        $parent = Split-Path -Parent $norm
        if (-not $parent) { $parent = "" }
        if (-not $dirChildren.ContainsKey($parent)) {
            $dirChildren[$parent] = New-Object System.Collections.Generic.List[string]
        }
        $dirChildren[$parent].Add($norm)
    }

    $sbDirs = New-Object System.Text.StringBuilder
    function Write-DirectoryTree {
        param([string]$RelPath, [int]$Indent)
        $pad = " " * $Indent
        foreach ($child in $dirChildren[$RelPath]) {
            $leaf = Split-Path -Leaf $child
            $id = $dirIdMap[$child]
            if ($dirChildren[$child].Count -gt 0) {
                [void]$sbDirs.AppendLine("$pad<Directory Id=`"$id`" Name=`"$(Escape-Xml $leaf)`">")
                Write-DirectoryTree -RelPath $child -Indent ($Indent + 2)
                [void]$sbDirs.AppendLine("$pad</Directory>")
            } else {
                [void]$sbDirs.AppendLine("$pad<Directory Id=`"$id`" Name=`"$(Escape-Xml $leaf)`" />")
            }
        }
    }
    Write-DirectoryTree -RelPath "" -Indent 6

    $sbComps = New-Object System.Text.StringBuilder
    $sbRefs = New-Object System.Text.StringBuilder

    foreach ($d in $dirs) {
        $rel = $d.FullName.Substring($payloadDir.Length).TrimStart('\', '/').Replace('/', '\')
        $dirId = $dirIdMap[$rel]
        $hash = Get-ShortHash ("dir::" + $rel.ToLowerInvariant())
        $compId = "CompDir_$hash"
        $rmId = "RmDir_$hash"
        $guid = New-DeterministicGuid ("dir::" + $rel.ToLowerInvariant())
        [void]$sbComps.AppendLine("    <Component Id=`"$compId`" Directory=`"$dirId`" Guid=`"$guid`">")
        [void]$sbComps.AppendLine("      <RemoveFolder Id=`"$rmId`" On=`"uninstall`" />")
        [void]$sbComps.AppendLine("      <RegistryValue Root=`"HKCU`" Key=`"Software\HelixGram\Desktop\Dirs`" Name=`"$(Escape-Xml $rel)`" Type=`"integer`" Value=`"1`" KeyPath=`"yes`" />")
        [void]$sbComps.AppendLine("    </Component>")
        [void]$sbRefs.AppendLine("      <ComponentRef Id=`"$compId`" />")
    }

    foreach ($f in $files) {
        $rel = $f.FullName.Substring($payloadDir.Length).TrimStart('\', '/').Replace('/', '\')
        $parent = Split-Path -Parent $rel
        if (-not $parent) { $parent = "" }
        $dirId = $dirIdMap[$parent]
        $keyLower = $rel.ToLowerInvariant()
        $hash = Get-ShortHash ("file::" + $keyLower)
        $compId = "CompFile_$hash"
        $fileId = if ($keyLower -eq "helixgram.exe") { "HelixGramExe" } else { "File_$hash" }
        $guid = New-DeterministicGuid ("file::" + $keyLower)
        [void]$sbComps.AppendLine("    <Component Id=`"$compId`" Directory=`"$dirId`" Guid=`"$guid`">")
        [void]$sbComps.AppendLine("      <File Id=`"$fileId`" Source=`"$(Escape-Xml $f.FullName)`" KeyPath=`"no`" />")
        [void]$sbComps.AppendLine("      <RegistryValue Root=`"HKCU`" Key=`"Software\HelixGram\Desktop\Files`" Name=`"$(Escape-Xml $rel)`" Type=`"integer`" Value=`"1`" KeyPath=`"yes`" />")
        [void]$sbComps.AppendLine("    </Component>")
        [void]$sbRefs.AppendLine("      <ComponentRef Id=`"$compId`" />")
    }

    $harvestedWxs = Join-Path $workRoot "HarvestedFiles.wxs"
    $wxsContent = @"
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs">
  <Fragment>
    <DirectoryRef Id="INSTALLFOLDER">
$($sbDirs.ToString().TrimEnd())
    </DirectoryRef>
  </Fragment>
  <Fragment>
$($sbComps.ToString().TrimEnd())
    <ComponentGroup Id="AppFilesGroup">
$($sbRefs.ToString().TrimEnd())
    </ComponentGroup>
  </Fragment>
</Wix>
"@
    [System.IO.File]::WriteAllText($harvestedWxs, $wxsContent, [System.Text.UTF8Encoding]::new($false))

    $outPath = [System.IO.Path]::GetFullPath($OutputMsi)
    $outParent = Split-Path -Parent $outPath
    if (-not [string]::IsNullOrWhiteSpace($outParent)) {
        New-Item -ItemType Directory -Force -Path $outParent | Out-Null
    }

    $mainWxs = Join-Path $scriptDir "HelixGram.wxs"
    $iconPath = Join-Path $repoRoot "Telegram\Resources\art\icon256.ico"
    $licenseRtf = Join-Path $scriptDir "License.rtf"
    if (-not (Test-Path $iconPath)) { throw "Icon not found: $iconPath" }

    $wixArgs = @(
        "build",
        "-arch", "x64",
        "-ext", "WixToolset.UI.wixext",
        "-ext", "WixToolset.Util.wixext",
        "-d", "ProductVersion=$productVersion",
        "-d", "IconPath=$iconPath",
        "-d", "LicenseRtf=$licenseRtf",
        "-o", $outPath,
        $mainWxs,
        $harvestedWxs
    )

    Write-Host ("Running: wix " + ($wixArgs -join " "))
    & wix @wixArgs
    if ($LASTEXITCODE -ne 0) {
        throw "wix build failed with exit code $LASTEXITCODE"
    }

    $msiItem = Get-Item $outPath
    Write-Host ("Built MSI: {0} ({1:N2} MB)" -f $msiItem.FullName, ($msiItem.Length / 1MB))

    # Verify MSI tables via Windows Installer COM
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $db = $installer.OpenDatabase($msiItem.FullName, 0)
    try {
        function Get-MsiProp([string]$Name) {
            $sql = 'SELECT `Value` FROM `Property` WHERE `Property`=''{0}''' -f $Name
            $v = $db.OpenView($sql)
            [void]$v.Execute()
            $rec = $v.Fetch()
            $res = if ($rec) { [string]$rec.StringData(1) } else { "" }
            [void]$v.Close()
            return $res
        }
        $pName = Get-MsiProp "ProductName"
        $pVer = Get-MsiProp "ProductVersion"
        $pUp = Get-MsiProp "UpgradeCode"
        Write-Host "MSI Verification -> ProductName='$pName', ProductVersion='$pVer', UpgradeCode='$pUp'"
        if ($pName -ne "HelixGram Desktop") { throw "Unexpected ProductName: '$pName'" }
        if ($pVer -ne $productVersion) { throw "Unexpected ProductVersion: '$pVer'" }

        $vFiles = $db.OpenView('SELECT `File`, `FileName` FROM `File`')
        [void]$vFiles.Execute()
        $foundExe = $false
        $msiFiles = 0
        while ($r = $vFiles.Fetch()) {
            $msiFiles++
            if ([string]$r.StringData(1) -eq "HelixGramExe") { $foundExe = $true }
        }
        [void]$vFiles.Close()
        Write-Host "MSI File table count: $msiFiles (HelixGramExe present: $foundExe)"
        if (-not $foundExe) { throw "HelixGramExe missing from MSI File table!" }

        $vSc = $db.OpenView('SELECT `Shortcut`, `Name` FROM `Shortcut`')
        [void]$vSc.Execute()
        $scCount = 0
        while ($r = $vSc.Fetch()) { $scCount++ }
        [void]$vSc.Close()
        Write-Host "MSI Shortcut table count: $scCount"
        if ($scCount -lt 2) { throw "Expected at least 2 shortcuts in MSI, found $scCount" }
    } finally {
        [System.Runtime.InteropServices.Marshal]::ReleaseComObject($db) | Out-Null
        [System.Runtime.InteropServices.Marshal]::ReleaseComObject($installer) | Out-Null
    }
} finally {
    Remove-Item -Path $workRoot -Recurse -Force -ErrorAction SilentlyContinue
}
