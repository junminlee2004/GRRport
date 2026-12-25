# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

# Gathers what a release holds: the program, the Visual C++ runtime it needs, and the licences.
param([string]$Build = 'build', [string]$Out = 'dist')
$ErrorActionPreference = 'Stop'
$root = Resolve-Path "$PSScriptRoot/../../.."
New-Item -ItemType Directory -Force $Out | Out-Null
Copy-Item "$Build/Gravity Rush Remastered$([char]0x2122).exe", "$root/LICENSE", "$root/README.md" $Out

$vs = & "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products * -property installationPath
$runtime = Get-ChildItem "$vs/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT" -Directory |
    Sort-Object { [version]$_.Parent.Parent.Name } | Select-Object -Last 1
foreach ($dll in 'msvcp140', 'msvcp140_2', 'msvcp140_atomic_wait', 'vcruntime140', 'vcruntime140_1') {
    Copy-Item "$($runtime.FullName)/$dll.dll" $Out
}

$licences = Get-ChildItem "$root/externals/*/*" -File |
    Where-Object { $_.Name -match '^(LICENSE|COPYING|copyright)' }
$text = foreach ($file in @($licences) + @(Get-ChildItem "$root/LICENSES" -File)) {
    "==== $($file.Directory.Name)/$($file.Name) ====`n" + (Get-Content $file -Raw) + "`n"
}
Set-Content "$Out/THIRD-PARTY.txt" $text -Encoding utf8
