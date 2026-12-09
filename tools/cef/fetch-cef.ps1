# 拉取 CEF 75 二进制包并编译与本工程 /MD 兼容的 libcef_dll_wrapper
#
# 用法（在仓库根目录执行）：
#   powershell -ExecutionPolicy Bypass -File tools\cef\fetch-cef.ps1
#
# 参数：
#   -Archive <path>   用本地已下载的 cef_binary_*.tar.bz2 / .7z / .zip，不联网
#   -SkipWrapper      只解压，不重编 libcef_dll_wrapper（CI/无 VS 环境）
#   -Force            目录已存在也重新下载解压
#
# 需要：Windows 10+ 自带的 tar（bsdtar），以及 CMake + VS2022（重编 wrapper 用）

[CmdletBinding()]
param(
    [string]$Archive = "",
    [switch]$SkipWrapper,
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$cefVersion = "75.1.14+gc81164e+chromium-75.0.3770.100"
$cefFolder = "cef_binary_${cefVersion}_windows32"
$cefUrl = "https://cef-builds.spotifycdn.com/$cefFolder.tar.bz2"

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$destRoot = Join-Path $repoRoot "frameworks\cocos2d-x\external"
$dest = Join-Path $destRoot $cefFolder

Write-Host "CEF 目标目录: $dest"

if ((Test-Path (Join-Path $dest "include\cef_app.h")) -and -not $Force) {
    Write-Host "已存在，跳过下载。" -ForegroundColor Green
}
else {
    New-Item -ItemType Directory -Force -Path $destRoot | Out-Null
    $tarPath = $null

    if ($Archive -ne "") {
        if (-not (Test-Path $Archive)) { throw "找不到压缩包: $Archive" }
        $tarPath = (Resolve-Path $Archive).Path
        Write-Host "使用本地压缩包: $tarPath"
    }
    else {
        $tarPath = Join-Path $env:TEMP "$cefFolder.tar.bz2"
        if (-not (Test-Path $tarPath) -or $Force) {
            Write-Host "下载 $cefUrl"
            Write-Host "（约 180 MB，也可以用浏览器下载后放到 $tarPath 再执行本脚本）"
            Invoke-WebRequest -Uri $cefUrl -OutFile $tarPath -UseBasicParsing
        }
        else {
            Write-Host "使用已下载的缓存: $tarPath"
        }
    }

    Write-Host "解压到 $destRoot ..."
    # tar 会在 destRoot 下展开 cef_binary_.../ 目录
    & tar -xjf $tarPath -C $destRoot
    if ($LASTEXITCODE -ne 0) { throw "解压失败（需要 Windows 自带的 bsdtar）" }
}

if (-not (Test-Path (Join-Path $dest "include\cef_app.h"))) {
    throw "解压后仍然找不到 $dest\include\cef_app.h，请检查压缩包内容"
}

if ($SkipWrapper) {
    Write-Host "`n已跳过 libcef_dll_wrapper 编译。" -ForegroundColor Yellow
    Write-Host "注意：官方包里的 wrapper 是 /MT，和本工程 /MD 不兼容，直接链接会 LNK2038。"
    exit 0
}

# wrapper 已经存在（比如整个 CEF 目录是从别的机器拷过来的），直接跳过重编
$wrapperLibs = @(
    (Join-Path $dest "build_md\libcef_dll_wrapper\Release\libcef_dll_wrapper.lib"),
    (Join-Path $dest "build_md\libcef_dll_wrapper\Debug\libcef_dll_wrapper.lib")
)
if (-not $Force -and @($wrapperLibs | Where-Object { -not (Test-Path $_) }).Count -eq 0) {
    Write-Host "`nlibcef_dll_wrapper.lib 已存在，跳过重编（要强制重编加 -Force）" -ForegroundColor Green
    foreach ($lib in $wrapperLibs) { Write-Host "  OK $lib" }
    exit 0
}

Write-Host "`n编译 libcef_dll_wrapper（/MD、/MDd）..." -ForegroundColor Cyan

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $guess = "D:\Soft\CMake\bin\cmake.exe"
    if (Test-Path $guess) { $cmake = $guess }
}
if (-not $cmake) {
    throw "找不到 cmake，请安装 CMake 或把它加进 PATH（脚本也接受 D:\Soft\CMake\bin\cmake.exe）"
}

$buildDir = Join-Path $dest "build_md"

# build_md 若是从别的目录整个拷来的，CMakeCache.txt 里记录的仍是老路径，cmake 会直接报错。
# 这种情况把它清掉重新生成。
$cacheFile = Join-Path $buildDir "CMakeCache.txt"
if (Test-Path $cacheFile) {
    $cachedSource = $null
    $match = Select-String -Path $cacheFile -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$' -ErrorAction SilentlyContinue |
             Select-Object -First 1
    if ($match) { $cachedSource = $match.Matches[0].Groups[1].Value.Trim() }

    if ($cachedSource -and $cachedSource.TrimEnd('\', '/') -ne $dest.TrimEnd('\', '/')) {
        Write-Host "build_md 的缓存来自 $cachedSource" -ForegroundColor Yellow
        Write-Host "与当前目录不一致，删除 build_md 后重新生成..." -ForegroundColor Yellow
        Remove-Item $buildDir -Recurse -Force
    }
}

# 注意：不要直接在 CEF 目录里跑 CMake。
# CEF 目录名很长（cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32），
# 再叠加 CMake 的 CMakeScratch\TryCompile-xxxx\....tlog 就会超过 260 字符，
# MSBuild 会报 MSB6003 / DirectoryNotFoundException（找不到 ...\.tlog）。
# 所以先在一个短路径的临时目录里构建，编完再把 .lib 拷回来。
$stagingDir = Join-Path $env:TEMP ("cef_wrapper_" + ($cefVersion -replace '[^0-9a-zA-Z\.]', "_"))
if (Test-Path $stagingDir) { Remove-Item $stagingDir -Recurse -Force }

Write-Host "CMake 构建目录（短路径）: $stagingDir"

& $cmake -S $dest -B $stagingDir -G "Visual Studio 17 2022" -A Win32 -DCEF_RUNTIME_LIBRARY_FLAG=/MD
if ($LASTEXITCODE -ne 0) { throw "cmake configure 失败" }

& $cmake --build $stagingDir --config Release --target libcef_dll_wrapper
if ($LASTEXITCODE -ne 0) { throw "编译 Release wrapper 失败" }

& $cmake --build $stagingDir --config Debug --target libcef_dll_wrapper
if ($LASTEXITCODE -ne 0) { throw "编译 Debug wrapper 失败" }

# 把编好的 wrapper 放回 cef.props 期望的位置
foreach ($cfg in @("Release", "Debug")) {
    $srcLib = Join-Path $stagingDir "libcef_dll_wrapper\$cfg\libcef_dll_wrapper.lib"
    $dstDir = Join-Path $buildDir "libcef_dll_wrapper\$cfg"
    if (-not (Test-Path $srcLib)) { throw "wrapper 没生成: $srcLib" }

    New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
    Copy-Item $srcLib (Join-Path $dstDir "libcef_dll_wrapper.lib") -Force
    Write-Host "OK $(Join-Path $dstDir 'libcef_dll_wrapper.lib')" -ForegroundColor Green
}

Remove-Item $stagingDir -Recurse -Force -ErrorAction SilentlyContinue

Write-Host "`n完成。接下来：" -ForegroundColor Green
Write-Host "  1) 打开 frameworks\runtime-src\proj.win32\cocos2dx_lua.sln 编译（会自动把 CEF 运行时拷到 exe 目录）"
Write-Host "  2) Debug 运行：simulator\win32\cocos2dx_lua.exe -workdir <工程目录>"
