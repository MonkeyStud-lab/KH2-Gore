#requires -Version 7.0
param(
    [Parameter(Mandatory)][string]$GameRoot,
    [Parameter(Mandatory)][string]$OpenKhApps,
    [string]$BloodFXPak,
    [string]$Python='python',
    [string]$Dll=(Join-Path $PSScriptRoot 'kh2gore.dll'),
    [string]$Output=(Join-Path (Get-Location) 'KH2-Gore-OpenKH.zip')
)
$ErrorActionPreference='Stop'
$GameRoot=(Resolve-Path -LiteralPath $GameRoot).Path
$OpenKhApps=(Resolve-Path -LiteralPath $OpenKhApps).Path
$Dll=(Resolve-Path -LiteralPath $Dll).Path
$Output=[IO.Path]::GetFullPath($Output)
if(Test-Path -LiteralPath $Output){ throw "Output already exists: $Output" }
$pak=if($BloodFXPak){(Resolve-Path -LiteralPath $BloodFXPak).Path}else{'original'}
& $Python -c 'import numpy, PIL'
if($LASTEXITCODE){throw 'Install the Python dependencies from requirements.txt.'}
$tmp=Join-Path ([IO.Path]::GetTempPath()) ("kh2-gore-"+[guid]::NewGuid())
$stage=Join-Path $tmp 'mod'
$mesh=Join-Path $tmp 'mesh'
$tiles=Join-Path $stage 'textures'
try {
    [IO.Directory]::CreateDirectory($tiles) | Out-Null
    & (Join-Path $PSScriptRoot 'tools/export_corpse_meshes.ps1') -GameRoot $GameRoot -OpenKhApps $OpenKhApps -Output $mesh
    $sora=Join-Path $mesh 'P_EX100.a.us'
    & $Python -B (Join-Path $PSScriptRoot 'tools/make_ground_decals.py') $pak (Join-Path $mesh '00effect.bar') $sora $tiles
    if($LASTEXITCODE){throw 'Could not generate the blood decals.'}
    $art=Join-Path $tmp 'corpse'
    & $Python -B (Join-Path $PSScriptRoot 'tools/make_corpse_assets.py') $mesh $sora (Join-Path $tiles '00effect.bar') $art (Join-Path $stage 'kh2gore.rigs')
    if($LASTEXITCODE){throw 'Could not generate the enemy bodies.'}
    Copy-Item -LiteralPath (Join-Path $art '00effect.bar') -Destination $stage
    Remove-Item -LiteralPath (Join-Path $tiles '00effect.bar')
    Get-ChildItem -LiteralPath $art -Filter '*.png' | Copy-Item -Destination $tiles
    Copy-Item -LiteralPath $Dll -Destination (Join-Path $stage 'kh2gore.dll')
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'kh2gore.ini') -Destination $stage
    $map=[ordered]@{'dll/kh2gore.dll'='kh2gore.dll';'dll/kh2gore.rigs'='kh2gore.rigs';'dll/kh2gore.ini'='kh2gore.ini';'00effect.bar'='00effect.bar'}
    foreach($i in 0..108){ $map["remastered/00effect.bar/-$i.png"]="textures/-$i.png" }
    $lines=@('title: KH2 Gore','description: Standalone enemy blood, dismemberment and ragdolls.','assets:')
    foreach($key in $map.Keys) {
        if(!(Test-Path -LiteralPath (Join-Path $stage $map[$key]) -PathType Leaf)){throw "Missing mod input $key"}
        $lines+=@("- name: $key",'  method: copy','  platform: pc','  package: kh2_first','  source:',"  - name: $($map[$key])")
    }
    $lines | Set-Content -LiteralPath (Join-Path $stage 'mod.yml') -Encoding utf8NoBOM
    $zip=Join-Path $tmp 'complete.zip'
    [IO.Compression.ZipFile]::CreateFromDirectory($stage,$zip)
    [IO.File]::Copy($zip,$Output,$false)
    Write-Output "Created $Output"
} finally {
    $resolved=[IO.Path]::GetFullPath($tmp)
    if([IO.Path]::GetDirectoryName($resolved).TrimEnd('\') -eq [IO.Path]::GetTempPath().TrimEnd('\') -and
        [IO.Path]::GetFileName($resolved) -match '^kh2-gore-[a-f0-9-]{36}$' -and (Test-Path -LiteralPath $resolved)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
