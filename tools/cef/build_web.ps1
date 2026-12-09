# ============================================================================
#  一键构建 Web(Emscripten/WebAssembly) 版本
#
#  用法（在仓库根目录或任意目录执行都可）：
#    powershell -ExecutionPolicy Bypass -File tools\cef\build_web.ps1
#    powershell -ExecutionPolicy Bypass -File tools\cef\build_web.ps1 -Configuration Debug
#    powershell -ExecutionPolicy Bypass -File tools\cef\build_web.ps1 -Clean -Serve
#
#  产物：emscripten-build\bin\cocos2dx_lua\cocos2dx_lua.{html,js,wasm,data}
# ============================================================================
[CmdletBinding()]
param(
    # Release / Debug（对应 cmake 的 CMAKE_BUILD_TYPE）
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',

    # 并行编译任务数
    [int]$Jobs = 16,

    # 先删除 emscripten-build 再重新配置
    [switch]$Clean,

    # 构建完成后启动本地 HTTP 服务（便于浏览器访问）
    [switch]$Serve,

    # 本地 HTTP 服务端口
    [int]$Port = 8080
)

$ErrorActionPreference = 'Stop'

# 仓库根目录 = 本脚本所在目录的上一级
$Root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSCommandPath))
$BuildDir = Join-Path $Root 'emscripten-build'

function Write-Step([string]$Text) {
    Write-Host ''
    Write-Host "==> $Text" -ForegroundColor Cyan
}

# ---------------------------------------------------------------- 环境检查 --
Write-Step '检查构建环境'

foreach ($tool in @('emcmake', 'cmake', 'ninja')) {
    $cmd = Get-Command $tool -ErrorAction SilentlyContinue
    if (-not $cmd) {
        throw "找不到 $tool，请先安装并加入 PATH。Emscripten 参考：emsdk install 3.1.74 / emsdk activate 3.1.74 / emsdk_env.bat"
    }
    Write-Host ("{0,-8} -> {1}" -f $tool, $cmd.Source)
}

if (-not $env:EMSDK -and -not $env:EMSDK_ROOT) {
    Write-Warning '环境变量 EMSDK / EMSDK_ROOT 未设置，emcc 可能无法找到工具链。'
}

Write-Host ("配置     -> {0}" -f $Configuration)

# ---------------------------------------------------------------- 清理 ------
if ($Clean -and (Test-Path $BuildDir)) {
    Write-Step "删除旧构建目录 $BuildDir"
    Remove-Item -Recurse -Force $BuildDir
}

# ---------------------------------------------------------------- 配置 ------
Write-Step 'emcmake configure'
$debugMode = if ($Configuration -eq 'Debug') { 'ON' } else { 'OFF' }
Push-Location $Root
try {
    $cmakeArgs = @(
        '-S', '.',
        '-B', 'emscripten-build',
        '-G', 'Ninja',
        "-DCMAKE_BUILD_TYPE=$Configuration",
        "-DDEBUG_MODE=$debugMode"
    )
    & emcmake cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw "cmake 配置失败（exit=$LASTEXITCODE）" }
}
finally {
    Pop-Location
}

# ---------------------------------------------------------------- 编译 ------
Write-Step "ninja 编译（-j $Jobs）"
Push-Location $BuildDir
try {
    & ninja -j $Jobs
    if ($LASTEXITCODE -ne 0) { throw "编译失败（exit=$LASTEXITCODE）" }
}
finally {
    Pop-Location
}

# ---------------------------------------------------------------- 结果 ------
$OutDir = Join-Path $BuildDir 'bin\cocos2dx_lua'
Write-Step '构建产物'
Get-ChildItem $OutDir | ForEach-Object {
    Write-Host ("{0,-22} {1,10:N2} MB" -f $_.Name, ($_.Length / 1MB))
}

$Url = "http://127.0.0.1:$Port/cocos2dx_lua.html"
Write-Host ''
Write-Host "浏览器访问：$Url" -ForegroundColor Green
Write-Host "自动化/免点击启动：$Url`?autostart=1" -ForegroundColor DarkGray

# ---------------------------------------------------------------- 本地服务 --
if ($Serve) {
    $python = Get-Command python -ErrorAction SilentlyContinue
    if (-not $python) { throw '启动本地服务需要 python，或自行用 nginx/其它静态服务器指向上面的产物目录。' }

    Write-Step "启动本地 HTTP 服务（端口 $Port，Ctrl+C 停止）"
    Push-Location $OutDir
    try {
        & $python.Source -m http.server $Port --bind 127.0.0.1
    }
    finally {
        Pop-Location
    }
}
