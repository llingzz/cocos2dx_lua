@echo off
chcp 65001 >nul
setlocal enabledelayedexpansion

:: ============================================
:: 配置区（按需修改）
:: ============================================
set "PACK_ID=cocos2dx_lua_test"
set "MAIN_EXE=cocos2dx_lua.exe"
set "CHANNEL=stable"

:: 规范化 ROOT 路径（去掉末尾反斜杠，避免后续路径拼接出现双反斜杠）
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

set "PUBLISH_DIR=%ROOT%\publish\files"
set "OUTPUT_DIR=%ROOT%\publish\update"
set "SIMULATOR_DIR=%ROOT%\simulator\win32"
set "GAME_RES_DIR=%ROOT%\game\res"
set "GAME_SRC_DIR=%ROOT%\game\src"
set "CONFIG_FILE=%ROOT%\game\config.json"

echo ============================================
echo  Cocos2d-x + Velopack 打包脚本
echo ============================================
echo ROOT:    %ROOT%
echo PUBLISH: %PUBLISH_DIR%
echo OUTPUT:  %OUTPUT_DIR%
echo.

:: ============================================
:: 1. 环境检查
:: ============================================
echo [1/5] 检查环境...

where dotnet >nul 2>nul
if errorlevel 1 (
    echo [错误] 未找到 .NET SDK。
    echo 请先安装：https://dotnet.microsoft.com/download/dotnet
    pause & exit /b 1
)

where vpk >nul 2>nul
if errorlevel 1 (
    echo [提示] 未找到 vpk，正在尝试自动安装...
    dotnet tool install -g vpk --source https://api.nuget.org/v3/index.json
    if errorlevel 1 (
        echo [错误] vpk 安装失败，请手动执行：
        echo   dotnet tool install -g vpk --source https://api.nuget.org/v3/index.json
        pause & exit /b 1
    )
    echo [提示] vpk 安装完成。请关闭并重新打开此终端以刷新 PATH，然后重新运行本脚本。
    pause & exit /b 0
)

echo vpk 版本：
vpk --version 2>nul
echo.

:: ============================================
:: 2. 检查源目录
:: ============================================
echo [2/5] 检查源目录...

if not exist "%SIMULATOR_DIR%\" (
    echo [错误] 找不到 simulator\win32 目录：%SIMULATOR_DIR%
    pause & exit /b 1
)
if not exist "%GAME_RES_DIR%\" (
    echo [错误] 找不到 game\res 目录：%GAME_RES_DIR%
    pause & exit /b 1
)
if not exist "%GAME_SRC_DIR%\" (
    echo [错误] 找不到 game\src 目录：%GAME_SRC_DIR%
    pause & exit /b 1
)
if not exist "%CONFIG_FILE%" (
    echo [错误] 找不到 config.json：%CONFIG_FILE%
    pause & exit /b 1
)
if not exist "%SIMULATOR_DIR%\%MAIN_EXE%" (
    echo [错误] 找不到主程序：%SIMULATOR_DIR%\%MAIN_EXE%
    pause & exit /b 1
)
echo 源目录检查通过。
echo.

:: ============================================
:: 3. 准备 publish 目录
:: ============================================
echo [3/5] 准备 publish 目录...

if exist "%PUBLISH_DIR%" (
    rmdir /s /q "%PUBLISH_DIR%"
    if exist "%PUBLISH_DIR%" (
        echo [错误] 无法删除旧的 publish 目录，可能有文件被占用。
        pause & exit /b 1
    )
)
mkdir "%PUBLISH_DIR%"
if errorlevel 1 (
    echo [错误] 无法创建 publish 目录。
    pause & exit /b 1
)

echo 复制 simulator\win32 ...
xcopy "%SIMULATOR_DIR%" "%PUBLISH_DIR%\" /E /I /Y /Q >nul
if errorlevel 2 (
    echo [错误] 复制 simulator 失败。
    pause & exit /b 1
)

echo 复制 game\res ...
xcopy "%GAME_RES_DIR%" "%PUBLISH_DIR%\res\" /E /I /Y /Q >nul
if errorlevel 2 (
    echo [错误] 复制 game\res 失败。
    pause & exit /b 1
)

echo 复制 game\src ...
xcopy "%GAME_SRC_DIR%" "%PUBLISH_DIR%\src\" /E /I /Y /Q >nul
if errorlevel 2 (
    echo [错误] 复制 game\src 失败。
    pause & exit /b 1
)

echo 复制 config.json ...
copy "%CONFIG_FILE%" "%PUBLISH_DIR%\" /Y >nul
if errorlevel 1 (
    echo [错误] 复制 config.json 失败。
    pause & exit /b 1
)

echo publish 目录准备完成。
echo.

:: ============================================
:: 4. 输入版本号并校验
:: ============================================
echo [4/5] 输入版本号...

:input_version
set "VERSION="
set /p "VERSION=请输入打包版本号（如 1.0.0）："

if "%VERSION%"=="" (
    echo [错误] 版本号不能为空。
    goto input_version
)

:: 只允许数字和点
echo %VERSION%| findstr /r /c:"^[0-9][0-9.]*[0-9]$" >nul
if errorlevel 1 (
    echo [错误] 版本号只能包含数字和点，例如 1.0.0。
    goto input_version
)

:: 必须是 x.y.z 三段
for /f "tokens=1,2,3,4 delims=." %%a in ("%VERSION%") do (
    if not "%%d"=="" (
        echo [错误] 版本号最多三段，例如 1.0.0。
        goto input_version
    )
    if "%%c"=="" (
        echo [错误] 版本号必须是 x.y.z 格式，例如 1.0.0。
        goto input_version
    )
)

echo 版本号：%VERSION%
echo.

:: ============================================
:: 5. 执行打包
:: ============================================
echo [5/5] 执行 vpk pack...

if not exist "%OUTPUT_DIR%" mkdir "%OUTPUT_DIR%"

vpk pack ^
    --packId "%PACK_ID%" ^
    --packVersion "%VERSION%" ^
    --packDir "%PUBLISH_DIR%" ^
    --mainExe "%MAIN_EXE%" ^
    --outputDir "%OUTPUT_DIR%" ^
    --channel "%CHANNEL%"

if errorlevel 1 (
    echo.
    echo [错误] vpk pack 失败，请检查上方输出。
    pause & exit /b 1
)

echo.
echo ============================================
echo  打包完成！
echo ============================================
echo 输出目录：%OUTPUT_DIR%
echo 更新索引：%OUTPUT_DIR%\releases.%CHANNEL%.json
echo.
echo 下一步：
echo   1. 将 %OUTPUT_DIR% 下的新增/变动文件上传到文件服务器
echo   2. 客户端 vpkc_new_update_manager 的 URL 指向该服务器目录
echo   3. 首次部署需运行 %OUTPUT_DIR%\%PACK_ID%-win-Setup.exe 完成安装
echo.

pause
exit /b 0