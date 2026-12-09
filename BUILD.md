# 编译指南（Windows / Visual Studio 2022）

> 仓库里**不包含** CEF 二进制包（约 1 GB）和任何构建产物，首次拉代码后要先补依赖再编译。
>
> 需要 **Web(Emscripten/WebAssembly)** 版本时，见 [EMSCRIPTEN.md](EMSCRIPTEN.md)：
> 一条命令 `powershell -ExecutionPolicy Bypass -File tools\cef\build_web.ps1` 即可构建，
> 产物在 `emscripten-build\bin\cocos2dx_lua\`。

## 0. 环境要求

- Windows 10 / 11 x64
- Visual Studio 2022：**使用 C++ 的桌面开发** 工作负载 + Windows 10/11 SDK
- CMake 3.13+（只有"自己重编 CEF wrapper"时才需要；从别人机器拷贝现成包则不用）
- 磁盘：源码约 1 GB + CEF 包约 1 GB + 构建产物约 2 GB

## 1. 补 CEF 二进制包（二选一）

### 方式 A：从已有工作副本拷贝（离线、最快，连 wrapper 一起拷）

```bat
robocopy "D:\Work\Client\Cocos2dx\cocos2dx_lua\frameworks\cocos2d-x\external\cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32" ^
         "D:\Work\Client\Cocos2dx\cocos2dx_lua\frameworks\cocos2d-x\external\cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32" /E
```

这样连 `build_md\`（用 `/MD`、`/MDd` 编出来的 wrapper）一起拷过来，直接就能编译，不需要 CMake。

### 方式 B：在线拉取（需要能访问 cef-builds.spotifycdn.com）

在仓库根目录（`...\cocos2dx_lua`，不是它的上一级目录）执行，两种写法都行：

```bat
:: ① 直接双击/执行根目录的 bat（内部会自动 cd，任意目录执行都可以）
tools\cef\fetch-cef.bat

:: ② 或者用 powershell，注意先切到仓库根目录
cd /d D:\Work\Client\Cocos2dx\cocos2dx_lua
powershell -ExecutionPolicy Bypass -File tools\cef\fetch-cef.ps1

:: ③ 或者直接给绝对路径（最不容易出错）
powershell -ExecutionPolicy Bypass -File "D:\Work\Client\Cocos2dx\cocos2dx_lua\tools\cef\fetch-cef.ps1"
```

> `powershell -File` 是按**当前目录**解析相对路径的；如果提示
> `-File 形式参数的实际参数"tools\cef\fetch-cef.ps1"不存在`，就是当前目录不对（常见是少了最后一级 `cocos2dx_lua`）。

脚本行为：
- 目录里已经有 `include\cef_app.h` → 跳过下载；
- `build_md\libcef_dll_wrapper\{Debug,Release}\libcef_dll_wrapper.lib` 都在 → 跳过重编；
- `build_md` 是从别的机器整个拷来的（`CMakeCache.txt` 里记着老路径）→ 自动删掉重建。

脚本会下载 CEF 75 官方包 → 解压 → 用 CMake 重编 `/MD`、`/MDd` 两套 `libcef_dll_wrapper.lib`
（官方包自带的是 `/MT`，和本工程的 `/MD` 不兼容，直接用会 `LNK2038`）。

### 校验（四个都要存在）

```
frameworks\cocos2d-x\external\cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32\
    include\cef_app.h
    Resources\devtools_resources.pak
    build_md\libcef_dll_wrapper\Debug\libcef_dll_wrapper.lib
    build_md\libcef_dll_wrapper\Release\libcef_dll_wrapper.lib
```

## 2. 编译 Debug

**必须用 64 位 MSBuild**：本工程 Debug 的 PDB 有 300+ MB，32 位 MSBuild 会 `LNK1318 / LNK1201`。

```bat
"D:\Soft\VS2022\MSBuild\Current\Bin\amd64\MSBuild.exe" ^
  "<仓库根目录>\frameworks\runtime-src\proj.win32\cocos2dx_lua.sln" ^
  /p:Configuration=Debug /p:Platform=Win32 /p:PreferredToolArchitecture=x64 /m
```

也可以直接双击 `frameworks\runtime-src\proj.win32\cocos2dx_lua.sln`，选 `Debug | Win32`，F7 生成
（VS 本身就是 64 位，不会有 PDB 问题）。

产物（构建结束会自动复制齐）：

```
simulator\win32\cocos2dx_lua.exe      主程序
simulator\win32\libcocos2d.dll        引擎（CopyRuntimeDlls 从 proj.win32\Debug.win32 拷来）
simulator\win32\libcef.dll *.pak ...  CEF 运行时（cef.props 的 CopyCefRuntime 拷来）
```

## 3. 运行

```bat
cd /d <仓库根目录>
simulator\win32\cocos2dx_lua.exe -workdir <仓库根目录>\test\cef_embedded_demo
```

可用的演示工程（都在 `test\` 下）：

| 工程 | 说明 |
| --- | --- |
| `test\cef_demo` | 弹窗模式 |
| `test\cef_embedded_demo` | 嵌入模式（跟随节点移动/缩放/显隐） |
| `test\cef_bridge_demo` | JS ↔ C++ 双向调用（window.native） |
| `test\cef_devtools_check` | DevTools / F12 |
| `test\cef_api_check` | 全部 Lua 接口自检 |
| `test\cef_destroy_check` | 回调里销毁 view 的回归 |
| `test\cef_popup_remove_check` | 弹窗 removeFromParent 回归 |
| `test\cef_link_test` | 网页内链接点击回归 |

## 4. 编译 Release

```bat
"D:\Soft\VS2022\MSBuild\Current\Bin\amd64\MSBuild.exe" ^
  "<仓库根目录>\frameworks\runtime-src\proj.win32\cocos2dx_lua.sln" ^
  /p:Configuration=Release /p:Platform=Win32 /p:PreferredToolArchitecture=x64 /m
```

产物在 `publish\win32\`（exe + 25 个 DLL + CEF 运行时 + locales）。

## 5. 常见问题

| 现象 | 原因 / 处理 |
| --- | --- |
| `-File 形式参数的实际参数"tools\cef\fetch-cef.ps1"不存在` | 当前目录不是仓库根目录（少了最后一级 `cocos2dx_lua`）。用 `tools\cef\fetch-cef.bat`，或给脚本绝对路径 |
| 脚本报 `Unexpected token '}'` / 中文乱码 | `.ps1` 必须带 UTF-8 BOM（PowerShell 5.1 默认按 GBK 读，无 BOM 会把中文注释解成乱码进而破坏语法）。仓库里的脚本已带 BOM，自己改过的话记得保留 |
| CMake 报 `MSB6003 / DirectoryNotFoundException ... .tlog` | CEF 目录名太长，在目录里直接跑 CMake 会超过 260 字符路径限制。脚本已改为在 `%TEMP%\cef_wrapper_*` 短路径构建后拷回，直接跑脚本即可 |
| 构建报「找不到 CEF 二进制包」 | 步骤 1 没做，或放错目录（必须是 `external\cef_binary_...`） |
| 构建报「找不到 libcef_dll_wrapper.lib」 | 拷来的包没带 `build_md\` → 跑 `tools\cef\fetch-cef.ps1` 重编，或从旧机器再拷 `build_md` |
| `LNK2038 RuntimeLibrary 'MT_StaticRelease' doesn't match 'MD_DynamicRelease'` | 用了官方 `/MT` wrapper → 必须用 `build_md\` 里的 `/MD` 版本 |
| exe 双击没反应 / 秒退，没有窗口 | `simulator\win32` 缺 `libcocos2d.dll` 等引擎 DLL → 看构建日志里 `CopyRuntimeDlls` 是否执行；也可手动 `xcopy proj.win32\Debug.win32\*.dll simulator\win32\` |
| 网页白屏 | 缺 `cef.pak` / `locales\` / `icudtl.dat`，或 exe 清单缺 `supportedOS`（`cocos2dx_lua.manifest` 已随工程编译进去） |
| `LNK1201 / LNK1318` 写 PDB 失败 | 用了 32 位 MSBuild → 换 `Bin\amd64\MSBuild.exe` |
| DevTools 打开空白 | 缺 `devtools_resources.pak`（`cef.props` 会从 `Resources\` 拷，检查是否被误删） |
| 关闭时日志出现 `Waited ... for network service` / `Unable to terminate process (0x5)` | CEF 自身关闭时的日志，非崩溃；要静音就设环境变量 `COCOS_CEF_LOG=0` |
