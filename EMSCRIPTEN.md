# Web 端（Emscripten / WebAssembly）移植说明

本项目在原有 Windows(CEF) 桌面的基础上，参考 `D:\Work\Client\pc_engine_web`（cocos2dx-minigame）
的移植方案，补齐了 **Emscripten 平台层 + 构建脚本 + 页面模板**，可以把引擎、Lua 绑定和
`src` / `res` 一起编译成在浏览器里运行的 `.wasm`。

> 本文档只描述"怎么编、怎么跑、改了什么、还有什么没做"。
> 具体到某个玩法/协议在 Web 上如何改造，属于业务层移植，见文末"后续待办"。

本仓库上实际验证过的内容：

- `tools\cef\build_web.ps1 -Clean` 从零构建通过（Release/Debug 均可）；
- 产物 `cocos2dx_lua.{html,js,wasm,data}`：Release 下 wasm ≈ 6.6 MB、data ≈ 13 MB；
- 用 Chrome(headless) 打开 `...html?autostart=1`：引擎初始化、Lua 脚本加载、WebGL 渲染正常，
  稳定 **60 FPS**（页面持续出帧时）；
- 引擎 C++ WebSocket（`cc.WebSocket`）与本地 echo 服务器联调通过：open / 二进制收发 / close 均正常，
  详见"网络（重点）"。

---

## 一、环境准备

| 组件 | 版本 | 说明 |
| --- | --- | --- |
| Emscripten (emsdk) | **3.1.74** | 建议与参考项目保持一致，避免 ports/ABI 差异 |
| CMake | 3.13+ | 需要 `target_link_options` / Emscripten 工具链支持 |
| Ninja | 任意 | 构建器（本文命令都用 Ninja） |
| Python | 3.x | 本地起 HTTP 服务；emscripten 自身也要用 |

安装 emsdk（只做一次）：

```bat
git clone https://github.com/emscripten-core/emsdk.git
cd emsdk
emsdk install 3.1.74
emsdk activate 3.1.74
emsdk_env.bat
```

建议把下面这些目录加入 `PATH`，并新建环境变量 `EMSDK_ROOT` 指向 emsdk 根目录：

```
<your_path>\emsdk-3.1.74\
<your_path>\emsdk-3.1.74\upstream\emscripten\
<your_path>\emsdk-3.1.74\upstream\bin\
<your_path>\emsdk-3.1.74\node\20.18.0_64bit\bin\
```

验证：

```bat
emcc --version
emcmake --version
cmake --version
ninja --version
```

---

## 二、构建

### 1. 一键脚本（推荐）

```powershell
# Release（默认）
powershell -ExecutionPolicy Bypass -File tools\cef\build_web.ps1

# Debug（带 -g、ASSERTIONS）
powershell -ExecutionPolicy Bypass -File tools\cef\build_web.ps1 -Configuration Debug

# 清理重编 + 编完直接起本地服务
powershell -ExecutionPolicy Bypass -File tools\cef\build_web.ps1 -Clean -Serve -Port 8080
```

### 2. 手动命令

在 **仓库根目录**（`...\cocos2dx_lua`，不是 `frameworks`）执行：

```bat
emcmake cmake -S . -B emscripten-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DDEBUG_MODE=OFF
#debug
#emcmake cmake -S . -B emscripten-build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DDEBUG_MODE=ON
cd emscripten-build
ninja -j 16
```

> Release 发布时请保持所有第三方库与引擎使用一致的优化级别（`-O2`）。
> `external\Box2D\prebuilt\emscripten\libbox2d.a`、`external\chipmunk\prebuilt\emscripten\libchipmunk.a`
> 是从参考项目带来的、用 emsdk 3.1.74 编好的静态库；换了 emsdk 版本或优化级别时建议重新编译它们。

### 3. 产物

输出目录：`emscripten-build\bin\cocos2dx_lua\`

| 文件 | 说明 |
| --- | --- |
| `cocos2dx_lua.html` | 页面入口（由 `index.html` 模板生成） |
| `cocos2dx_lua.js` | JS 胶水代码 |
| `cocos2dx_lua.wasm` | 引擎 + Lua VM（Release 约 6.5 MB） |
| `cocos2dx_lua.data` | `game/src/` + `game/res/` 预打包资源（约 13 MB） |

---

## 三、本地运行

```powershell
powershell -ExecutionPolicy Bypass -File tools\cef\serve_web.ps1 -Port 8080
# 或：cd emscripten-build\bin\cocos2dx_lua; python -m http.server 8080
```

浏览器访问 `http://127.0.0.1:8080/cocos2dx_lua.html`。

> 不要直接双击打开 `cocos2dx_lua.html`（`file://` 下 `.wasm` / `.data` 会被浏览器拦截），
> 必须通过 HTTP 访问。Nginx / 任意静态服务器都可以，注意 `.wasm` 的 MIME 为 `application/wasm`。

### 调试用参数与接口

| 用法 | 说明 |
| --- | --- |
| `...html?autostart=1` | 跳过"开始游戏"点击（自动化/截图用，也便于 kiosk） |
| `window.__nativeLogs` | 引擎 stdout/stderr 日志缓存（页面里 `#nativeLog`，默认隐藏） |
| `window.cocosPause()` / `cocosResume()` / `cocosStep()` | 暂停 / 恢复 / 单步（`devtools-emscripten.cpp` 导出） |
| `#errorBox` | JS 异常 / 资源加载失败时页面顶部红条显示 |

### 资源与存档

- `game/src/`、`game/res/` 通过 `--preload-file` 打进 `.data`，运行时仍位于 **MEMFS** 的 `/src`、`/res`，
  `FileUtils` 的搜索路径（AppDelegate 里的 `addSearchPath("src"/"res")`）直接可用。
- `FileUtils::getWritablePath()` 返回 `/cocos2dxWritablePath/`，`index.html` 已把 **IDBFS**
  挂载到该目录，并每 10 秒 `FS.syncfs` 一次，写到可写目录的文件可以持久化。
- `UserDefault` 在 Web 端改为读写 `window.localStorage`（见 `cocos/base/CCUserDefault-emscripten.cpp`），
  同步生效，无需 `flush()`。

---

## 四、本次新增/修改清单

### 1. 引擎平台层（新增文件）

```
frameworks/cocos2d-x/cocos/platform/emscripten/
    CCApplication-emscripten.{h,cpp}     # emscripten_set_main_loop 主循环、语言、openURL
    CCCommon-emscripten.cpp              # MessageBox / LuaLog
    CCDevice-emscripten.cpp              # DPI、vibrate、用 Canvas 2D 生成文本纹理
    CCFileUtils-emscripten.{h,cpp}       # MEMFS 路径、writablePath
    CCGL-emscripten.h                    # GLFW3 + GLES2 头 & ETC1 宏
    CCPlatformDefine-emscripten.h
    CCStdC-emscripten.h
    devtools-emscripten.{h,cpp}          # 导出 pause/resume/step 给 JS 控制台

frameworks/cocos2d-x/cocos/audio/emscripten/
    AudioEngine-emscripten.{h,cpp}       # 基于 SDL2_mixer 的 AudioEngineImpl
    SimpleAudioEngine.cpp                # 基于 SDL2_mixer 的 SimpleAudioEngine

frameworks/cocos2d-x/cocos/network/
    HttpClient-emscripten.{h,cpp}        # emscripten_fetch 实现 HttpClient
    CCDownloader-emscripten.{h,cpp}      # emscripten_fetch 实现 Downloader
    WebSocket-emscripten.cpp             # 浏览器 WebSocket 后端的 network::WebSocket（C++/Lua 共用）

frameworks/cocos2d-x/cocos/base/CCUserDefault-emscripten.cpp   # localStorage + base64(Data)
frameworks/cocos2d-x/cocos/storage/local-storage/LocalStorage-emscripten.cpp
frameworks/cocos2d-x/cocos/ui/UIEditBox/UIEditBoxImpl-emscripten.{h,cpp}  # HTML input 覆盖层

frameworks/cocos2d-x/external/Box2D/prebuilt/emscripten/libbox2d.a
frameworks/cocos2d-x/external/chipmunk/prebuilt/emscripten/libchipmunk.a

game/src/app/tools/SocketNet.lua               # Web 端 WebSocket 版 SocketTCP / SocketUDP
tools/ws_echo_server.js                  # 本地 WebSocket echo 服务器（联调/自测）
tools/web_smoke_test.js                  # 基于 CDP 的页面截图/日志冒烟测试脚本
```

### 2. 引擎条件编译/兼容修改

| 文件 | 修改点 |
| --- | --- |
| `cmake/Modules/CocosConfigDefine.cmake` | 识别 `CMAKE_SYSTEM_NAME=Emscripten`，`PLATFORM_FOLDER=emscripten` |
| `cocos/platform/CMakeLists.txt`、`audio/base/network/storage/ui/CMakeLists.txt` | 增加 `EMSCRIPTEN` 分支，编译上面新增的实现替代各平台原生实现 |
| `external/CMakeLists.txt`、`external/cmake/CocosExternalConfig.cmake` | Web 端跳过 freetype/jpeg/png/zlib（改用 emscripten port）、tiff/webp/websockets/uv/openssl/curl/sqlite3/bullet；`platform_spec_path=emscripten` |
| `cocos/scripting/lua-bindings/CMakeLists.txt` | 补上 pbc / lpack 绑定与 pbc 源码（工程 Lua 依赖）；Web 端排除 plugin 绑定 |
| `lua_module_register.cpp` | pbc/lpack 保留；`plugin` / `fairygui` 注册在 Web 端用 `CC_PLATFORM_EMSCRIPTEN` 排除 |
| `cocos/base/ccConfig.h` | Web 端关闭 `CC_USE_TIFF` / `CC_USE_WEBP`（没有对应库） |
| `cocos/base/CCUserDefault.cpp`、`storage/local-storage/LocalStorage.cpp` | 整文件对 `CC_PLATFORM_EMSCRIPTEN` 排除（改由 emscripten 版实现） |
| `cocos/platform/CCApplication.h`、`CCGL.h`、`CCPlatformDefine.h`、`CCStdC.h`、`cocos2d.h` | 增加 emscripten 头文件分发 |
| `cocos/platform/desktop/CCGLViewImpl-desktop.{h,cpp}` | Web 端用 `<GLFW/glfw3.h>`；注册浏览器 touch 事件；WebGL 下跳过 GLEW/GL 版本检查/`GL_VERTEX_PROGRAM_POINT_SIZE` |
| `cocos/2d/CCLayer.cpp` | WebGL 不支持 client-side 顶点数组，`LayerColor` 改用 VBO |
| `cocos/renderer/CCRenderer.cpp`、`CCTextureAtlas.cpp` | WebGL 无 `glMapBuffer`，改为 `glBufferSubData` |
| `cocos/renderer/CCGLProgram.cpp` | Web 端 shader 头部使用 `#version 100`（GLSL ES 1.00） |
| `cocos/base/CCConfiguration.cpp` | `WEBGL_compressed_texture_*` 扩展名；WebGL 强制 VAO 渲染路径 |
| `cocos/audio/AudioEngine.cpp` | 增加 emscripten 实现 include；Web 端不创建 `AudioEngineThreadPool` |
| `cocos/network/HttpClient.h`、`CCDownloader.cpp` | Web 端切换到 emscripten 实现 |
| `cocos/network/WebSocket.h`、`CMakeLists.txt` | 新增 `WebSocket-emscripten.cpp`（浏览器 WebSocket 后端），`-lwebsocket.js` 链接 |
| `Lua_web_socket.{h,cpp}`、`lua_cocos2dx_network_manual.cpp` | `cc.WebSocket` 在 Web 端也注册；新增 `sendBinary` / `setBinaryAsString`；新增 `cc.getTime()` |
| `cocos/base/CCDirector.{h,cpp}`、`cocos/renderer/CCRenderer.cpp` | 修正 FPS 面板 `GL verts/GL calls`：每帧末尾快照并清零，不再只统计有场景时的累计值 |
| `cocos/base/CCController.{h,cpp}` | 平台宏加入 emscripten（提供完整 `Controller` 类型给 `EventListenerController`） |
| `cocos/base/allocator/CCAllocatorMutex.h` | 把 MSVC 专用的 `#message` 改为 `#pragma message`，并给无锁平台 `MUTEX int` |
| `external/json/document.h` | 注释掉 `GenericStringRef::operator=`（const 成员赋值，clang 报错；rapidjson 官方后续版本同样删除） |
| `cocos/2d/libcocos2d.vcxproj`、`lua-bindings/proj.win32/libluacocos2d.vcxproj`、`CocosConfigDefine.cmake` | MSVC 增加 `/utf-8`，避免引擎源码里的中文注释按 GBK 解析后吞掉换行、导致 `C1020: 意外的 #endif` |

### 3. 工程层（新增/修改）

| 文件 | 说明 |
| --- | --- |
| `CMakeLists.txt`（根） | 新增 `EMSCRIPTEN` 段：port 开关、`--preload-file game/src@/src game/res@/res`、`--shell-file index.html`、导出函数、内存/GL 参数、`-lwebsocket.js`、产物后缀 `.html` |
| `index.html`（新增） | emcc 页面模板：加载进度、点击开始（解锁音频）、错误红条、`__nativeLogs`、IDBFS 挂载、autostart |
| `frameworks/runtime-src/proj.emscripten/main.cpp`（新增） | Web 入口，创建 `AppDelegate` 并 `Application::run()` |
| `frameworks/runtime-src/Classes/AppDelegate.cpp` | 视频(FFmpeg)/CEF 绑定只在 `CC_PLATFORM_WIN32` 注册，Web 端不参与编译 |
| `game/src/config.lua` | `CC_WEB_MODE` 开关（Web 平台自动置 true）+ `CC_WS_TCP_URL` / `CC_WS_UDP_URL` |
| `game/src/main.lua` | Web 端统一使用 `SocketNet`（内部 TCP/UDP），跳过 LuaDebug，`START_TIME` 改用 `SocketNet.getTime()` |
| `game/src/app/tools/SocketNet.lua`（新增） | 统一封装 TCP/UDP 的 SocketNet 兼容层（事件名/接口不变） |
| `game/src/app/scenes/SceneMain.lua` | `socket.gettime()` → `SocketTCP.getTime()`；F4 的 CEF 调用在 Web 端屏蔽 |
| `tools\cef\build_web.ps1`、`tools\cef\serve_web.ps1`（新增） | 一键构建 / 一键本地服务 |
| `tools/ws_echo_server.js`、`tools/web_smoke_test.js`（新增） | 本地 WebSocket echo 服务端；CDP 截图/日志冒烟测试 |
| `.gitignore` | 忽略 `/emscripten-build*/`；不再忽略 `external/*/prebuilt/emscripten/` |
| `EMSCRIPTEN.md`（新增） | 本文档 |

---

## 五、Web 端与桌面端的行为差异

| 能力 | Web 端实现 | 说明 |
| --- | --- | --- |
| 主循环 | `emscripten_set_main_loop` | 不能用阻塞 `while`；帧率由 `requestAnimationFrame`（约 60fps）决定 |
| 渲染 | WebGL2（`-sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFULL_ES2=1`） | 只支持 VBO/VAO 路径，已替换 `glMapBuffer` / client-side arrays |
| 音频 | SDL2 + SDL2_mixer port | 浏览器要求**用户手势后**才能出声，所以 `index.html` 有"开始游戏"按钮；`AudioEngineThreadPool` 在 Web 端不创建 |
| 图片 | libpng / libjpeg emscripten port | TIFF / WebP 关闭（`CC_USE_TIFF=0`、`CC_USE_WEBP=0`） |
| 字体 | freetype port + `Device::getTextureDataForText`（Canvas 2D） | `ccui.Text` / `Label` 的系统字体渲染走浏览器 Canvas |
| HTTP | `emscripten_fetch` | 受 CORS 限制；`HttpResponse` 部分响应头可能缺失 |
| WebSocket | `network::WebSocket` + 浏览器 WebSocket 后端 | PC 用 libwebsockets，Web 用 `-lwebsocket.js`；Lua 侧 `cc.WebSocket` 两端一致（见下） |
| UserDefault | `localStorage` | 同步，无 XML 文件 |
| 可写目录 | MEMFS + IDBFS | 见上文"资源与存档" |
| 多线程 | 不启用 | `std::thread` 相关逻辑（音频线程池、部分异步加载）在 Web 端退化/关闭 |
| 视频 / CEF / plugin / fairygui | 不参与 Web 编译 | `AppDelegate`、`lua_module_register`、CMake 中均已排除 |

### 网络（重点）

浏览器里**没有**原生 TCP/UDP socket，所以 Web 端的网络传输层换成 **引擎 C++ WebSocket**，
并且 `CC_WEB_MODE = true` 时不再加载原生 `SocketTCP.lua` / `SocketUDP.lua`（luasocket）。

#### 1. 引擎层：`cc.WebSocket`（C++ 原生 WebSocket）

| 平台 | 实现 |
| --- | --- |
| PC / 移动端 | `cocos/network/WebSocket.cpp`（libwebsockets，原有实现不变） |
| Web(Emscripten) | `cocos/network/WebSocket-emscripten.cpp`（浏览器 WebSocket，链接 `-lwebsocket.js`） |

两端使用同一份公开接口 `network::WebSocket`，并通过 `Lua_web_socket.cpp` 暴露给 Lua：

```lua
local ws = cc.WebSocket:create("ws://127.0.0.1:8898")

-- 二进制帧以 Lua string 回调（默认是字节数组；SocketWS 打开它以避免逐字节 table 开销）
ws:setBinaryAsString(true)

-- 0=open  1=message  2=close  3=error
ws:registerScriptHandler(function()                print("open")     end, 0)
ws:registerScriptHandler(function(data)            print("msg", #data) end, 1)
ws:registerScriptHandler(function()                print("close")    end, 2)
ws:registerScriptHandler(function()                print("error")    end, 3)

ws:sendBinary(data)      -- 发送二进制帧（新增）
ws:sendString("text")    -- 发送文本帧
ws:close()
```

> Web 端回调来自浏览器事件（主线程、在帧之间执行），与引擎主循环是同一线程，可直接操作 Lua。

#### 2. 游戏层：`SocketWS`（替换 SocketTCP / SocketUDP）

`game/src/app/tools/SocketNet.lua` 用 `cc.NetClient` / `cc.NetUdp` 封装出与旧 `SocketTCP` / `SocketUDP` **兼容**的
接口与事件名（`SOCKET_TCP_DATA / CONNECTED / CLOSED / CONNECT_FAILURE`、`SOCKET_UDP_DATA`），
`main.lua` 根据 `config.lua` 的 `CC_WEB_MODE` 选择实现：

```lua
if CC_WEB_MODE then
    cc.exports.SocketTCP = SocketWS.SocketTCP
    cc.exports.SocketUDP = SocketWS.SocketUDP
else
    cc.exports.SocketTCP = require "app.tools.SocketTCP"
    cc.exports.SocketUDP = require "app.tools.SocketUDP"
end
```

- **协议层不变**：TCP 通道仍是「4 字节长度头 + protobuf 二进制帧」，每个 WS 二进制帧追加到接收缓冲；
  UDP 通道一个 WS 二进制帧对应原来一个 UDP 包。
- 服务器地址在 `config.lua`：`CC_WS_TCP_URL` / `CC_WS_UDP_URL`（默认 `ws://127.0.0.1:8898` / `:8899`，
  对应 `assistserver` 的 `--ws` / `--ws-udp` 默认端口）。
- `SocketWS` 自带断线重连（5 秒，`connect(..., true)` 时生效）与 `disconnect()` 主动断开语义。
- 时间接口：Web 端没有 `socket.gettime()`，改用引擎新增的 `cc.getTime()`（秒，含小数）；
  `SocketTCP.getTime()` 两端都可用，`SceneMain` 已改用它。
- CEF / Video 组件在 Web 端不注册，`SceneMain` 里的 F4（打开 CEF 窗口）已按 `CC_WEB_MODE` 屏蔽。

#### 3. 为什么 Web 端不注册 LuaSocket

一旦把 `lua_extensions.c` 里的 `socket.core` 注册到 Web，LuaSocket 的**阻塞式 connect**
（EINPROGRESS 后无限 `select`）会把整个浏览器标签页卡死；而浏览器本来也连不上原生 TCP。
因此：

- `lua_cocos2dx_network_manual.cpp` 的 emscripten 分支**不调用** `luaopen_lua_extensions`；
- `main.lua` 在 `DEBUG > 0 and not CC_WEB_MODE` 时才加载 `LuaDebug`（它要连 7003 调试端口）；
- 需要"当前时间"这类纯计算能力时，用 `cc.getTime()`。

#### 4. 本地联调工具

仓库里的 `assistserver`（与 `frameworks` 同级）已经实现 WebSocket 网关
（`websocket_codec` + `ws_server`，参考原有 `tcp_server`），可以直接替换原来的 TCP/UDP 传输：

```powershell
# 0) 先启动 Redis（assistserver 注册用户 / 房间逻辑使用），再启动服务器
cd assistserver\redis; .\redis-server.exe redis.windows.conf

# 默认：原生 TCP/UDP 8888/8889 + WebSocket 8898/8899 同时监听
assistserver\x64\Release\assistserver.exe --daemon

# 也可以只改端口/地址：
#   --tcp 8888 --udp 8889 --ws 8898 --ws-udp 8899 --ip 127.0.0.1
```

WebSocket 两个端口的分工与客户端 `SocketWS` 一致：

| 端口 | 应用层封装 | 对应客户端 |
| --- | --- | --- |
| `--ws` 8898 | 4 字节小端长度头 + `data_head`（与原生 TCP 的 `session::send` 相同） | `SocketWS.TCP`（Control 通道） |
| `--ws-udp` 8899 | 一条 WS 消息就是一个 `data_head`（与原生 UDP 的 `udp_send` 相同） | `SocketWS.UDP`（帧通道） |

服务器端的 `websocket_codec` 负责握手（RFC 6455）、掩码/分片/控制帧解析和 `(protocol, data)` 协议转换；
`ws_server` 负责连接管理、`token` 分配、服务端主动推送（`ws_send`）。TCP/WS 共用同一个 token 分配器，
业务层回包统一走 `send_tcp_channel` / `send_udp_channel`，因此原生客户端与 WebSocket 客户端可以同时在线。

```powershell
# 无第三方依赖的协议级测试（握手 / 掩码 / 分片 / close / 注册登录房间全流程）
python assistserver\test\ws_test_client.py
```

页面联调（上面第 2 步构建 + 起服务后）：浏览器打开 `http://127.0.0.1:8080/cocos2dx_lua.html?autostart=1`，
按 `F1`（登录 userid=1）即可走通 `login → join_room → ready → begin`，服务器日志会输出
`[room] game start, begin sent to 1 player(s)`。

`tools/web_smoke_test.js` 通过 Chrome DevTools Protocol 截图并抓取页面日志，用于自动化冒烟：

```powershell
# 先起一个带调试端口的 headless Chrome（screencast 会让引擎持续出帧，FPS/GL 统计才会刷新）
chrome --headless=new --use-angle=swiftshader --enable-unsafe-swiftshader ^
       --remote-debugging-port=9333 --user-data-dir=%TEMP%\chrome_cdp about:blank

node tools\web_smoke_test.js --url "http://127.0.0.1:8080/cocos2dx_lua.html?autostart=1" ^
     --port 9333 --wait 25000 --keys "F1@6000" --out shot.png
```

---

## 六、常见问题

| 现象 | 原因 / 处理 |
| --- | --- |
| 打开页面白屏、控制台 404 `.wasm/.data` | 用了 `file://` 或没把 4 个产物放同一目录；必须 HTTP 访问 |
| `.wasm` 加载失败、MIME 警告 | 服务器 `.wasm` 要返回 `application/wasm`；Nginx 加 `types { application/wasm wasm; }` |
| 页面中文乱码 | `index.html` 保持纯 ASCII（中文用 `decodeURIComponent('%E6%AD%A3...')` 生成）。emcc 在非 UTF-8 代码页的 Windows 上压缩 shell 时会按系统编码重写中文，这是绕过办法 |
| 改了 `game/res/` / `game/src/` 但页面没变化 | `--preload-file` 的内容在链接阶段打包，ninja 已把 `game/src`、`game/res` 设为 `LINK_DEPENDS`；**新增文件**需重新跑一次 `emcmake cmake`（glob 在 configure 时执行） |
| 改了 `index.html` 没生效 | 同上，重新链接即可（`tools\cef\build_web.ps1` 会处理） |
| `ninja: error: ... libbox2d.a` | `prebuilt/emscripten` 下的静态库缺失或被 `.gitignore` 忽略，确认这两个 `.a` 存在 |
| 第三方库链接报 ABI/undefined | 静态库与 emsdk 版本/优化级别不一致，用同一 emsdk 重新编译 `libbox2d.a` / `libchipmunk.a` |
| 浏览器提示内存不足 | 调整 `CMakeLists.txt` 中 `-sINITIAL_MEMORY` / `-sMAXIMUM_MEMORY`；大资源建议改成分包/按需加载而不是全量 `--preload-file` |
| Debug 构建很慢/产物很大 | Debug 会带 `-g` 与断言；发版用 `-Configuration Release` |
| 音频没声音 | 浏览器自动播放策略：必须用户点击"开始游戏"（或 `?autostart=1` 后仍需一次交互）才会出声 |
| 左下角 `GL verts` / `GL calls` 一直变大 | **不正常**。它们是"每帧"统计，正常情况下应稳定波动。原因：脚本报错导致没有 running scene，而 `Director::drawScene` 原来只在有场景时才清零计数器。现已改为在每帧末尾快照 + 清零（`Director` / `Renderer`），并修好了 Web 端场景跑不起来的问题 |
| PC 端报 `C1020: 意外的 #endif` | 引擎源码里的 UTF-8 中文注释被 MSVC 按 GBK 解析，注释吞掉了行尾换行。已给 `libcocos2d` / `libluacocos2d` 加 `/utf-8`（CMake 的 MSVC 分支也加了），并把这些引擎注释改成 ASCII |
| PC 端 `LNK1181: 无法打开 libluacocos2d.lib` | 上面的 `C1020` 导致库没编出来，修复编译错误后重新生成即可 |
| WebSocket 连不上 / 一直重连 | 检查 `config.lua` 的 `CC_WS_TCP_URL` / `CC_WS_UDP_URL`（默认 8898/8899）是否与 `assistserver --ws/--ws-udp` 一致；服务端未启动时客户端会每 5 秒重连 |

---

## 七、后续待办（业务层移植）

引擎/构建层已经打通，网络也已切到 WebSocket。要让这个 **联机**demo 真正跑完整流程，还需要：

1. **服务端 WebSocket 网关**：已完成。`assistserver` 新增 `websocket/websocket_codec`（RFC 6455 握手/帧编解码 +
   应用层 `data_head` 协议转换）和 `websocket/ws_server`（参考 `tcp_server` 的连接管理、token、主动推送），
   默认监听 8898（TCP 通道）/ 8899（UDP 通道）；原生 TCP/UDP 与 WebSocket 可以同时在线，
   业务回包按 token 自动路由。详见 `assistserver/Readme.txt` 与 `assistserver/test/ws_test_client.py`。
2. **协议序列化**：pbc 已编进 wasm，`protobuf.register` 可用（启动时已读取 `pb_common.pb`）。
3. **原生插件**：PC 端 `cef`（内嵌浏览器）、`video`（FFmpeg）、`plugin`（渠道 SDK）在 Web 端没有，
   `AppDelegate` 只给 Win32 注册，`SceneMain` 里 F4 打开 CEF 的分支也已按 `CC_WEB_MODE` 屏蔽；
   业务里若有其他调用点，请按同样方式加 `CC_WEB_MODE` 分支或替换为浏览器能力（`<video>` / iframe / JS SDK）。
4. **FairyGUI**：`CC_SHOW_FAIRYUI_SYSTEM=false` 时不注册；如要启用，需要把
   `cocos/editor-support/FairyGUI-cocos2dx` 和 `auto/lua_cocos2dx_fairygui_auto.cpp` 一起加入 CMake。
5. **性能**：`-O2` + `--closure 1` 可进一步缩小 JS；Lua 从 LuaJIT 换成了标准 Lua 5.1.4（WASM 无法 JIT），
   计算密集逻辑需评估。
6. **首包体积**：当前全量 `--preload-file`（约 20 MB）。资源多时建议改成分包 + `FS.syncfs`/IndexedDB
   缓存（参考 `pc_engine_web` 的 `manifest.json` + `jszip` 方案）。
