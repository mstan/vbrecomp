param(
    [Parameter(Mandatory=$true)][string]$GameRoot,
    [Parameter(Mandatory=$true)][string]$Rom,
    [string]$Framework='', [string]$Ui='', [string]$Build='build',
    [string]$Toolchain='C:\msys64\mingw64\bin', [string]$Python='',
    [int]$Jobs=3, [switch]$NoUi, [switch]$Development,
    [Alias('Profile')][ValidateSet('quick','review','release')][string]$BuildProfile='quick',
    [ValidateSet('hle','lle','qa-stop')][string]$Execution='hle',
    [switch]$Production
)
$ErrorActionPreference='Stop'
function Resolve-BuildPython([string]$Requested) {
    $candidates=@()
    if($Requested) {
        $program=Get-Command $Requested -CommandType Application -ErrorAction Stop | Select-Object -First 1
        $candidates+=@{Path=[string]$program.Source; Prefix=@()}
    } else {
        foreach($name in @('py.exe','python3.exe','python.exe')) {
            $program=Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
            if($program) {
                $prefix=if($name -eq 'py.exe'){@('-3')}else{@()}
                $candidates+=@{Path=[string]$program.Source; Prefix=$prefix}
            }
        }
    }
    foreach($candidate in $candidates) {
        # Never invoke the Windows Store alias: it may open a desktop prompt.
        if($candidate.Path -match '[\\/]Microsoft[\\/]WindowsApps[\\/]'){continue}
        try {
            $probe=@('-c','import sys; print(sys.executable) if sys.version_info >= (3,11) else sys.exit(1)')
            if($candidate.Prefix){$probe=@($candidate.Prefix)+$probe}
            $resolved=@(& $candidate.Path @probe)
            if($LASTEXITCODE -eq 0 -and $resolved.Count) {
                $path=([string]$resolved[-1]).Trim()
                if((Test-Path -LiteralPath $path -PathType Leaf) -and $path -notmatch '[\\/]Microsoft[\\/]WindowsApps[\\/]'){return $path}
            }
        } catch {
            if($Requested){throw}
        }
    }
    throw 'Install Python 3.11 or newer, or supply its executable with -Python.'
}
if(-not $Framework){$Framework=Split-Path -Parent $PSScriptRoot}
if($Production){$BuildProfile='release'}
$pythonExe=Resolve-BuildPython $Python
$buildPath=if([IO.Path]::IsPathRooted($Build)){$Build}else{Join-Path $GameRoot $Build}
$buildArgs=@((Join-Path $Framework 'tools/build_game.py'),'--game-root',$GameRoot,'--rom',$Rom,
    '--build',$buildPath,'--toolchain',$Toolchain,'--profile',$BuildProfile,'--execution',$Execution,'--jobs',"$Jobs")
if($Ui){$buildArgs+=@('--ui',$Ui)}
if($NoUi){$buildArgs+='--no-ui'}
if($Development){$buildArgs+='--development'}
& $pythonExe @buildArgs
if($LASTEXITCODE -ne 0){throw "Virtual Boy build failed ($LASTEXITCODE)"}
