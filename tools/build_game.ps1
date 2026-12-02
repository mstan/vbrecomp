param(
    [Parameter(Mandatory=$true)][string]$GameRoot,
    [Parameter(Mandatory=$true)][string]$Rom,
    [string]$Framework='', [string]$Ui='', [string]$Build='build',
    [string]$Toolchain='C:\msys64\mingw64\bin', [string]$Python='python',
    [int]$Jobs=3, [switch]$NoUi, [switch]$Development,
    [ValidateSet('quick','release')][string]$Profile='quick',
    [ValidateSet('hle','lle','qa-stop')][string]$Execution='hle',
    [switch]$Production
)
$ErrorActionPreference='Stop'
if(-not $Framework){$Framework=Split-Path -Parent $PSScriptRoot}
if($Production){$Profile='release'}
$buildPath=if([IO.Path]::IsPathRooted($Build)){$Build}else{Join-Path $GameRoot $Build}
$buildArgs=@((Join-Path $Framework 'tools/build_game.py'),'--game-root',$GameRoot,'--rom',$Rom,
    '--build',$buildPath,'--toolchain',$Toolchain,'--profile',$Profile,'--execution',$Execution,'--jobs',"$Jobs")
if($Ui){$buildArgs+=@('--ui',$Ui)}
if($NoUi){$buildArgs+='--no-ui'}
if($Development){$buildArgs+='--development'}
& $Python @buildArgs
if($LASTEXITCODE -ne 0){throw "Virtual Boy build failed ($LASTEXITCODE)"}
