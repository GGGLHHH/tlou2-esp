# 构建 tlou2_esp.exe。用 VS Build Tools 自带的 CMake，不需要它在 PATH 里。
# 用法：.\build.ps1            # Release → build\Release\tlou2_esp.exe
#       .\build.ps1 -Debug
#       .\build.ps1 -Jobs 8    # 限制并行编译数（边玩游戏边编译时用）
#       .\build.ps1 -Target tlou2_hook,tlou2_inject   # 只编指定的目标（主程序正在运行、exe 被占着时用）
param([switch]$Debug, [int]$Jobs = 8, [string[]]$Target = @())

$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path $cmake)) { throw "找不到 VS 自带的 cmake：$cmake" }

$config = if ($Debug) { 'Debug' } else { 'Release' }
$buildDir = "$PSScriptRoot\build"

& $cmake -S $PSScriptRoot -B $buildDir -G 'Visual Studio 17 2022' -A x64
if ($LASTEXITCODE) { exit $LASTEXITCODE }
# 用 -File 调用时 a,b 会当成一个字符串传进来，这里拆开
$Target = @($Target | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$targetArgs = if ($Target.Count) { @('--target') + $Target } else { @() }
& $cmake --build $buildDir --config $config @targetArgs -- "/p:CL_MPCount=$Jobs" /nologo /v:minimal
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Host "`n产物：$buildDir\$config\"