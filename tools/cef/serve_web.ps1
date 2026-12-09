# ============================================================================
#  启动本地静态服务器，跑 emscripten 构建产物
#
#  用法：
#    powershell -ExecutionPolicy Bypass -File tools\cef\serve_web.ps1
#    powershell -ExecutionPolicy Bypass -File tools\cef\serve_web.ps1 -Port 8080
# ============================================================================
[CmdletBinding()]
param(
    [int]$Port = 8080,

    # 构建产物目录（默认 emscripten-build\bin\cocos2dx_lua）
    [string]$BuildDir
)

$ErrorActionPreference = 'Stop'

$Root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSCommandPath))
if (-not $BuildDir) {
    $BuildDir = Join-Path $Root 'emscripten-build\bin\cocos2dx_lua'
}

$entry = Join-Path $BuildDir 'cocos2dx_lua.html'
if (-not (Test-Path $entry)) {
    throw "找不到 $entry，请先执行 tools\cef\build_web.ps1 构建。"
}

$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) {
    throw '需要 python 启动本地服务；也可用 nginx 等静态服务器指向该目录。'
}

$url = "http://127.0.0.1:$Port/cocos2dx_lua.html"
Write-Host "服务目录：$BuildDir"
Write-Host "访问地址：$url" -ForegroundColor Green
Write-Host "免点击启动：$url`?autostart=1" -ForegroundColor DarkGray
Write-Host '按 Ctrl+C 停止' -ForegroundColor DarkGray

Push-Location $BuildDir
try {
    & $python.Source -m http.server $Port --bind 127.0.0.1
}
finally {
    Pop-Location
}
