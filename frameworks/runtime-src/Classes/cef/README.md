# CEF 75 集成说明（原生窗口：独立弹窗 / 嵌入游戏窗口）

## 0. 依赖：CEF 二进制包不入库

仓库里**不包含** `cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32`
（整个包约 1 GB，GitHub 单文件上限 100 MB，也不适合放在 git 历史里）。
首次拉代码后执行：

```bat
powershell -ExecutionPolicy Bypass -File tools\cef\fetch-cef.ps1
```

脚本会：下载官方 CEF 75 包 → 解压到 `frameworks\cocos2d-x\external\` →
用 CMake 重编 `/MD`、`/MDd` 两套 `libcef_dll_wrapper.lib`（官方包是 `/MT`，不重编会 `LNK2038`）。

没有网络时，把别人机器上的 `cef_binary_..._windows32` 目录整个拷到同一位置即可：

```
frameworks/cocos2d-x/external/cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32/
    include/ libcef_dll/ Release/ Debug/ Resources/
    build_md/libcef_dll_wrapper/{Release,Debug}/libcef_dll_wrapper.lib
```

缺包时构建会直接报错并提示（`cef.props` 里的 `CheckCefPresence` / `CheckCefWrapper`）。

把代码推送到 GitHub 时，以下内容已在 `.gitignore` 里排除，**变更体积只有几百 KB**：

| 排除项 | 说明 |
| --- | --- |
| `frameworks/cocos2d-x/external/cef_binary_*` | CEF 二进制包（约 1 GB） |
| `simulator/win32/`、`publish/` | exe / dll / *.pak / pdb 等构建与运行产物 |
| `assistserver/**/x64/` | 服务器构建产物（.obj/.pdb/.dll/.tlog） |
| `cef_cache/`、`cef_userdata/`、`cef_debug.log` | CEF 运行缓存 |
| `*.pdb` `*.ilk` `*.tlog` `*.tmp` `*.log` | 编译与日志碎片 |
| `res/video/` | 大体积视频素材（需要入库请 `git add -f` 或改用 Git LFS） |

## 1. 为什么嵌入用「子窗口」而不是离屏渲染

把 `cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32` 接进本工程，
Lua 里 `cc.CefBrowserView:create()` 就能创建网页，两种形态都由 Chromium 原生渲染：

```lua
-- 1) 独立弹出窗口（有标题栏，浮在游戏之上）
local w1 = cc.CefBrowserView:create(url, 1100, 760, true, "标题")

-- 2) 嵌入游戏主窗口的子窗口（WS_CHILD），像一层原生 UI 贴在游戏画面上
local w2 = cc.CefBrowserView:create(url, 900, 560, false)
w2:setPosition(200, 120)
layer:addChild(w2)      -- 位置/大小/显隐都会实时同步到子窗口
```

```
Lua: cc.CefBrowserView:create(url, w, h, isPopup)
        |
        v
CefBrowserView (cc.Node 门面：统一 API / 事件 / 每帧同步子窗口矩形)
        |
        v
CefWindowBrowser (CefClient 全家桶 + 窗口形态)
        |
        +-- isPopup = true  : CefWindowInfo::SetAsPopup(游戏窗口, 标题)
        +-- isPopup = false : CefWindowInfo::SetAsChild(游戏窗口HWND, rect)
        |
        v
libcef.dll —— windowed 模式（windowless_rendering_enabled = false）
```

> 两种形态都是 **windowed** 渲染，同一个进程里可以同时创建，不需要任何离屏/贴图逻辑。
> 之前试过的 OSR（离屏渲染到 Texture2D）实现已删除。

## 1. 为什么嵌入用「子窗口」而不是离屏渲染

| | 子窗口嵌入（当前） | 离屏 OSR（已弃用） |
| --- | --- | --- |
| 渲染 | Chromium 直接画在 `WS_CHILD` 窗口里（D3D/GL） | 位图 → 上传 `Texture2D` → Sprite |
| 输入 | 系统原生：鼠标、滚轮、输入法、右键菜单、拖选 | 全部要自己转发，容易出「点击后画面不刷新」 |
| 稳定性 | 高，窗口/输入交给系统 | 复杂，需要处理脏矩形、IME、焦点、弹层合成 |
| 和 cocos 混排 | **子窗口永远在 GL 内容之上**，cocos 节点盖不住它 | 可被任意 UI 覆盖/裁剪/旋转 |
| 缩放/旋转 | 只能平移+改尺寸（页面会重排） | 可任意变换 |

结论：想要「网页像游戏内一层 UI」且不折腾渲染管线，子窗口嵌入是性价比最高的方案；
代价是网页区域之上不能盖别的 cocos 内容（弹窗/遮罩需要避开这块矩形，或临时 `show(false)`）。

## 2. 目录结构

```
frameworks/runtime-src/Classes/cef/
    CefSubProcess.h          WinMain 用的极轻量头（不依赖 cocos/CEF 头文件）
    CefBrowserApi.h          ICefBrowser 接口（管理器只依赖 close/flush）
    CefManager.h/.cpp        CefExecuteProcess / 每帧消息泵 / 延迟导航 / CefShutdown
    CefBrowserView.h/.cpp    Lua 门面（cc.Node）：选形态、转发 API/事件、每帧同步子窗口矩形
    CefWindowBrowser.h/.cpp  真正干活：CefClient 各 Handler + 弹窗/子窗口的创建与维护
    lua_cef_binding.h/.cpp   把 cc.CefBrowserView 注册进 "cc" 模块
frameworks/runtime-src/proj.win32/
    cef.props                include / lib / 运行时文件复制
    cocos2dx_lua.manifest    Windows 版本声明（CEF 75 必需，见第 6 节）
frameworks/cocos2d-x/external/
    cef_binary_75.1.14+..._windows32/
        include/ libcef_dll/ Release/ Debug/ Resources/
        build_md/            用 /MD、/MDd 重编的 libcef_dll_wrapper.lib
cocos2dx_lua/cef_demo/           弹窗示例
cocos2dx_lua/cef_embedded_demo/  嵌入示例（含移动/缩放/显隐自检）
cocos2dx_lua/cef_bridge_demo/    JS ↔ C++ 双向调用示例（window.native）
cocos2dx_lua/cef_devtools_check/ DevTools（F12）自检
cocos2dx_lua/cef_destroy_check/  JS 回调里销毁 view（嵌入 + 弹窗）回归
cocos2dx_lua/cef_api_check/      全接口自检（把本文每个 Lua 接口跑一遍）
cocos2dx_lua/cef_link_test/      链接点击回归（真鼠标）
```

## 3. 已经接好的部分

1. `main.cpp`：`_tWinMain` 第一行 `cocos2d::cefview::runSubProcess(hInstance)`，
   让 CEF 的 renderer/gpu/utility 子进程走独立分支并立即退出。
2. `AppDelegate.cpp`：`register_all_cef(L)` 注册 `cc.CefBrowserView`。
3. `cocos2dx_lua.vcxproj`：`<Import Project="cef.props" />` + 三个 cef 源文件（加 `/utf-8`）+ manifest。
4. 消息循环：`multi_threaded_message_loop=false`，每帧由 `Director::EVENT_BEFORE_UPDATE`
   驱动 `CefDoMessageLoopWork()`；`atexit` 里关浏览器再 `CefShutdown()`。
5. 嵌入模式的矩形同步：`CefBrowserView::update()` 每帧把节点世界坐标换算成窗口客户区像素，
   调 `setEmbeddedRect()`（内部 `SetWindowPos`）。

## 4. Lua API

模块注册在 `cc` 下，用 `cc.CefBrowserView` 访问（`create` 在类上，其余都是实例方法）。

**接口一览**

| 分类 | 接口 |
| --- | --- |
| 创建 | `cc.CefBrowserView:create(url, w, h[, isPopup[, webTitle]])` |
| 导航 | `loadURL` `loadString` `reload` `stopLoading` `goBack` `goForward` `canGoBack` `canGoForward` `isLoading` `getURL` `getTitle` |
| 脚本 | `evaluateJS` `setZoomLevel` `getZoomLevel` |
| 窗口 | `setWindowSize` `getWindowSize` `setWindowPosition` `centerOnWindow` `getEmbeddedRect` `show` `focus` `setWindowTitle` `getWindowHandle` |
| 状态 | `getMode` `isEmbedded` `isAlive` |
| 事件 | `addEventListener` `removeEventListener` |
| JS 桥 | `registerFunction` `unregisterFunction` `callJS` `isBridgeReady`（见 4.11） |
| 调试 | `showDevTools` `closeDevTools` `isDevToolsOpened`（见 4.12，F12 也能开） |
| 关闭 | `close` |
| Node 继承 | `setPosition` `setContentSize` `setVisible` `setScale` `addChild` `removeFromParent`（嵌入模式会同步到子窗口） |

### 4.1 创建

```lua
cc.CefBrowserView:create(url, width, height[, isPopup[, webTitle]])
```

| 参数 | 说明 |
| --- | --- |
| `isPopup` | `true`（默认）= 独立弹出窗口；`false` = 嵌入游戏主窗口的子窗口 |
| `webTitle` | 弹窗标题，仅 `isPopup = true` 时有意义（默认 `"CEF"`，之后会跟随网页标题） |

```lua
-- 弹窗
local a = cc.CefBrowserView:create("https://www.baidu.com", 1100, 760, true, "我的网页")

-- 嵌入（可以省略 webTitle）
local b = cc.CefBrowserView:create("https://www.baidu.com", 900, 560, false)

-- 只给 url 也行（默认 1024x720 弹窗）
local c = cc.CefBrowserView:create("https://www.baidu.com")
```

> 兼容：第 4 个参数直接给字符串时视为 `webTitle`（弹窗模式）。
> 弹窗和嵌入可以在同一进程里同时创建（都是 windowed 渲染）。

返回值：成功返回 `cc.CefBrowserView`（嵌入模式可直接 `addChild`）；失败返回 `nil`
（一般是 exe 目录缺 `libcef.dll` / `*.pak` / `locales`，或 `CefInitialize` 失败，看 `cef_debug.log`）。

> **嵌入模式必须把节点加入场景**（`addChild`）。引擎的 Lua 绑定不会为 C++ 对象续命，
> 不加进场景的对象会在当前帧结束时被回收，浏览器随之关闭（表现：「创建完窗口一闪就没」）。
> 弹窗模式由模块自己持有一份引用，不需要 `addChild`。

`isAlive()` 在 `created` 事件之前是 `false`（浏览器是异步创建的），需要判断「能用了吗」请监听 `created`。

`url` 可以传 `""` 先建空窗口，之后再 `loadURL()` / `loadString()`：

```lua
local web = cc.CefBrowserView:create("", 900, 560, false)
web:loadString("<html><body>loading...</body></html>", "https://local.demo/")
-- 稍后
web:loadURL("https://www.baidu.com")
```

### 4.2 导航

#### `web:loadURL(url)`
导航到指定地址（主框架）。
```lua
web:loadURL("https://www.baidu.com")
```

#### `web:loadString(html[, baseUrl])`
直接加载一段 HTML 字符串，不依赖网络；`baseUrl` 决定相对路径和 `document.origin`。
```lua
web:loadString("<html><body>hello</body></html>", "https://local.demo/")
```

#### `web:reload()`
重新加载当前页面（忽略缓存）。
```lua
web:reload()
```

#### `web:stopLoading()`
停止当前加载。
```lua
web:stopLoading()
```

#### `web:goBack()` / `web:goForward()`
后退 / 前进一页（历史记录为空时无效果，可先用 `canGoBack()` 判断）。
```lua
if web:canGoBack() then web:goBack() end
```

#### `web:canGoBack()` / `web:canGoForward()`
是否有后退 / 前进历史。
```lua
print(web:canGoBack(), web:canGoForward())
```

#### `web:isLoading()`
当前是否正在加载。
```lua
if web:isLoading() then print("loading...") end
```

#### `web:getURL()` / `web:getTitle()`
当前地址 / 网页标题（标题变化时也会派发 `title` 事件）。
```lua
print(web:getURL(), web:getTitle())
```

### 4.3 页面内容与脚本

#### `web:evaluateJS(js)`
在页面里执行一段 JS（无返回值）。需要拿结果时，用 `console` 或 `cef2lua://` 通道回传。
```lua
web:evaluateJS("document.body.style.background = '#123'")
web:evaluateJS("console.log('TITLE=' + document.title)")   -- 结果走 console 事件
```

#### `web:setZoomLevel(level)` / `web:getZoomLevel()`
页面缩放，`1.0` = 100%。
```lua
web:setZoomLevel(1.25)
print(web:getZoomLevel())
```

### 4.4 窗口控制

#### `web:setWindowSize(width, height)`
改尺寸。弹窗模式改窗口客户区；嵌入模式等价于改节点 `contentSize`（网页会重排）。
```lua
web:setWindowSize(1024, 640)
```

#### `web:getWindowSize()`
返回当前客户区尺寸（两个返回值）。
```lua
local w, h = web:getWindowSize()
print(w, h)
```

#### `web:setWindowPosition(x, y)`
移动窗口。弹窗模式是屏幕坐标；嵌入模式是相对游戏窗口客户区的坐标（一般不用手动调，节点自己会同步）。
```lua
web:setWindowPosition(100, 80)
```

#### `web:centerOnWindow()`
把弹窗居中到游戏窗口（嵌入模式无效果）。
```lua
web:centerOnWindow()
```

#### `web:getEmbeddedRect()`
返回嵌入子窗口实际的客户区矩形 `x, y, w, h`（相对游戏窗口客户区，左上角原点）。排错时很有用。
```lua
local x, y, w, h = web:getEmbeddedRect()
print(string.format("embedded at (%d,%d) %dx%d", x, y, w, h))
```

#### `web:show(visible)`
显示 / 隐藏。参数省略时默认显示。嵌入模式需要临时让游戏 UI 露出时用它。
```lua
web:show(false)   -- 藏起来
web:show(true)    -- 再显示
web:show()        -- 等价 show(true)
```

#### `web:focus()`
激活窗口并把键盘焦点给网页。
```lua
web:focus()
```

#### `web:setWindowTitle(text)`
手动改弹窗标题（默认会跟随网页标题；嵌入模式无标题栏，无效果）。
```lua
web:setWindowTitle("活动页")
```

#### `web:getWindowHandle()`
原生窗口句柄（HWND，数字），需要挂自定义控件或做窗口合作时用。
```lua
local hwnd = web:getWindowHandle()
print(string.format("hwnd=0x%X", hwnd))
```

### 4.5 状态查询

#### `web:getMode()`
当前形态：`"popup"` 或 `"embedded"`。
```lua
print(web:getMode())
```

#### `web:isEmbedded()`
是否是嵌入模式（布尔）。
```lua
if web:isEmbedded() then web:setPosition(200, 120) end
```

#### `web:isAlive()`
浏览器是否还在（`close()` 或用户点 × 之后变为 `false`）。
```lua
if not web:isAlive() then print("browser gone") end
```

### 4.6 关闭

#### `web:close()`
关闭浏览器并销毁窗口（嵌入模式同时移除子窗口），会派发 `closed` 事件。
```lua
web:close()
```
> 嵌入模式下 `web:removeFromParent()` / 场景销毁也会自动关闭它托管的子窗口。
>
> **弹窗模式**下 `web:removeFromParent()` 同样会关闭窗口（对齐「把组件从节点树上摘掉 = 销毁」的语义）；
> 不想动节点只想关窗口时，用 `web:close()` 更直观。
>
> 在 JS 回调（`registerFunction`）里直接销毁是安全的：
> ```lua
> web:registerFunction("BY_jsLoginSuccess", function(sender, data)
>     local view = self.cefWebView
>     self.cefWebView = nil          -- 先摘引用，再销毁，最稳
>     if view then view:removeFromParent() end
> end)
> ```
> 实现上 `removeFromParent()` 会**先关浏览器、再摘节点**——因为嵌入模式下节点只有场景持有引用，
> 摘节点那一步会立刻析构本对象，之后不能再碰它的任何成员。
>
> 嵌入模式的 `close()` **只关网页，不会关游戏**：实现上会先把 CEF 的子窗口从游戏窗口上摘下来
> （`SetParent(NULL)`）再 `CloseBrowser`，避免 CEF 关闭浏览器时向父窗口补发的 `WM_CLOSE`
> 把主程序一起关掉。

### 4.7 嵌入模式下可直接用的 Node 接口

嵌入模式返回的就是普通 `cc.Node`，这些调用会实时同步到子窗口：

| Node 接口 | 效果 |
| --- | --- |
| `web:setPosition(x, y)` | 移动子窗口 |
| `web:setContentSize(w, h)` | 改子窗口大小（网页重排） |
| `web:setVisible(true/false)` | 显示 / 隐藏子窗口 |
| `layer:addChild(web)` / `web:removeFromParent()` | 加入场景 / 移除（**移除会关闭浏览器**，两种模式一致） |
| 父节点的位移、缩放 | 会一起影响（世界坐标换算） |
| `web:setScale(s)` | 按缩放后的尺寸调整子窗口大小（页面重排，不是位图缩放） |
| `web:setRotation()` / 斜切 | **不支持**（Win32 子窗口只能平移+改尺寸） |

```lua
local web = cc.CefBrowserView:create("https://www.baidu.com", 900, 560, false)
web:setPosition(200, 120)
self:addChild(web)

-- 2 秒后放大并挪位置，子窗口会跟着变
web:runAction(cc.Sequence:create(
    cc.DelayTime:create(2),
    cc.CallFunc:create(function()
        web:setPosition(260, 160)
        web:setContentSize(1000, 600)
    end)))
```

### 4.8 事件

#### `web:addEventListener(name, fn)`
注册事件回调，签名 `function(sender, value)`：`sender` 是这个浏览器对象，`value` 见下表。
同一个事件重复注册会覆盖前一个回调。

```lua
web:addEventListener("loadend", function(sender, url)
    print("加载完成:", url, sender:getTitle())
end)
```

#### `web:removeEventListener(name)`
移除某个事件的回调（关闭/销毁前想彻底断开时用，正常关闭会自动断开）。

```lua
web:removeEventListener("loadend")
```

| 事件 | value | 时机 / 用途 |
| --- | --- | --- |
| `created` | `""` | 浏览器窗口创建完成（此时才能 `getWindowHandle()`） |
| `loadingstate` | `"1"` / `"0"` | 加载状态变化（做 loading 动画） |
| `loadstart` | url | 主框架开始加载 |
| `loadend` | url | 主框架加载完成（最常用来注入 JS / 关 loading） |
| `loaderror` | url | 加载失败（已自动显示错误页） |
| `title` | title | 网页标题变化（弹窗模式同时改窗口标题） |
| `address` | url | 地址变化（页面内跳转也会触发） |
| `console` | 文本 | 网页 `console.log(...)`，做网页→Lua 的日志通道 |
| `custom` | url | 网页导航到 `cef2lua://` / `lua://`，被拦截后派发 |
| `popup` | url | `target=_blank` / `window.open`（改为在当前窗口打开） |
| `jsdialog` | 文本 | `alert / confirm / prompt`（已自动应答，这里只做通知） |
| `crash` | status | 渲染进程崩溃（已自动重载，≤3 次） |
| `bridgeready` | `""` | `window.native` 已注入且函数名注册表已下发（每次页面加载/刷新都会来一次） |
| `devtools` | `"1"` / `"0"` | 开发者窗口打开 / 关闭 |
| `closed` | `""` | 浏览器已关闭 |

常用示例：

```lua
-- loading 状态
local loading = cc.Label:createWithSystemFont("loading...", "Arial", 20)
web:addEventListener("loadingstate", function(sender, state)
    loading:setVisible(state == "1")
end)

-- 加载完成后注入 JS / 埋点
web:addEventListener("loadend", function(sender, url)
    sender:evaluateJS("console.log('READY ' + location.href)")
end)

-- 网页标题同步到游戏 UI
web:addEventListener("title", function(sender, title)
    titleLabel:setString(title)
end)

-- 渲染进程崩溃提示
web:addEventListener("crash", function(sender, status)
    print("renderer crashed, status=" .. status)
end)

-- 关闭后清理 Lua 侧引用
web:addEventListener("closed", function()
    web = nil
end)
```

### 4.9 网页 → Lua

两条通道，都靠事件接收：

```js
console.log("LOGIN_OK:" + token);                  // ① 日志通道（简单，单行文本）
location.href = "cef2lua://login?token=" + token;  // ② 协议通道（不会真跳转，适合结构化数据）
```

```lua
web:addEventListener("console", function(sender, msg)
    local token = string.match(msg, "^LOGIN_OK:(.+)$")
    if token then print("token =", token) end
end)

web:addEventListener("custom", function(sender, url)
    local token = string.match(url, "token=([%w_%-]+)")
    if token then print("token =", token) end
end)
```

### 4.10 完整示例

```lua
-- 弹窗：打开百度，加载完成后改背景色，关闭时打印
local web = cc.CefBrowserView:create("https://www.baidu.com", 1100, 760, true, "我的网页")
if not web then return end

web:addEventListener("loadend", function(sender, url)
    print("loaded:", url, sender:getTitle())
    sender:evaluateJS("document.body.style.background = '#101820'")
end)
web:addEventListener("console", function(sender, msg) print("[web]", msg) end)

-- 5 秒后关闭
self:runAction(cc.Sequence:create(cc.DelayTime:create(5), cc.CallFunc:create(function()
    web:close()
end)))
```

```lua
-- 嵌入：游戏里的一块「网页面板」，跟随节点移动/缩放
local panel = cc.CefBrowserView:create("https://www.baidu.com", 900, 560, false)
panel:setPosition(200, 120)
self:addChild(panel)

local w, h = panel:getWindowSize()                    -- 实际客户区尺寸
print(string.format("panel %dx%d at %s", w, h, panel:getMode()))

-- 需要露出游戏 UI 时先藏起来（子窗口永远在游戏画面之上）
-- panel:show(false) ... panel:show(true)
```

### 4.11 JS ↔ C++ 双向桥（`window.native`）

CEF 的 V8 API（`CefV8Handler` / `CefV8Value` / `CefV8Context`）**只能在 render 进程使用**，
所以桥分两侧，中间用 `CefProcessMessage` 走 IPC：

```
[render 进程]                                      [browser 进程（游戏主线程 / Lua）]
window.native（CefV8Handler 注入）                    CefWindowBrowser
     │  native.call("onLogin", ["abc"])                  │
     ├────── "cocosCefBridge"/call ────────────────────> │ 查注册表 → 调 Lua 函数
     │<───── "cocosCefBridge"/result ───────────────────┤ 回传返回值（Promise resolve）
     │                                                   │
     │<───── "cocosCefBridge"/invoke ───────────────────┤ web:callJS("onGameEvent", ...)
     ├────── "cocosCefBridge"/reply ────────────────────> │ callback(ok, value, err)
```

#### JS 侧 API（render 进程自动注入）

| API | 说明 |
| --- | --- |
| `native.call(name, args)` | 调 Lua 注册的函数，返回 **Promise**（resolve 成 Lua 的返回值，reject 成错误） |
| `native.callRaw(name, args, onOk, onErr)` | 底层回调式（`native.call` 就是用它在 JS 里包的 Promise） |
| `native.has(name)` | 该函数是否已注册（布尔） |
| `native.names()` | 所有已注册函数名（数组） |
| `native.ready` | Promise：函数名注册表下发完成，`has()` / `names()` / 快捷方式可用 |
| `native.<name>(...args)` | 每个已注册函数的**快捷方式**（直接调用，无返回值） |
| `window.<name>(...args)` | **同名全局函数**：注册后自动挂到 `window` 上（无返回值，页面里直接叫即可） |
| `native.devTools()` / `native.closeDevTools()` | 开关开发者窗口（见 4.12） |

```js
// 有返回值
native.call('add', [2, 3]).then(function (sum) { console.log('sum=' + sum); });
// 注册后也会挂一个同名全局函数，页面里可以直接调（无返回值）
BY_jsLoginSuccess(JSON.stringify({ token: 't1' }));
// 等注册表就绪（页面刚加载时）
native.ready.then(function () { console.log(native.names().join(',')); });
```

#### Lua 侧 API

##### `web:registerFunction(name, fn)`
注册一个 JS 可调用的函数。注册后：

- 页面里可以直接调用**同名全局函数**：`BY_jsLoginSuccess(data)`；
- 也可以用 `native.call("BY_jsLoginSuccess", [data])`，这种能拿到返回值（Promise）。

`fn` 的签名是 **`function(sender, ...)`**：第一个参数是 `cc.CefBrowserView`（sender，
跟 cocos 其它 Lua 回调一致），后面按顺序展开 JS 传进来的参数；返回值
（`nil / boolean / number / string / table`）会作为 Promise 的结果回给 JS。

```lua
-- 页面：BY_jsLoginSuccess(JSON.stringify({ token = 'xxx' }))
web:registerFunction("BY_jsLoginSuccess", function(sender, data)
    local decodeData = json.decode(data)
    print("[cefwebview] login success", decodeData.token)
end)

-- 多个参数：页面 native.call("add", [2, 3])
web:registerFunction("add", function(sender, a, b)
    return (tonumber(a) or 0) + (tonumber(b) or 0)
end)

-- 对象参数 + 返回对象
web:registerFunction("echoTable", function(sender, value)
    return { ok = true, received = value }
end)
```

> 小提示：`print("..." .. x or "nil")` 这种写法在 Lua 里会被解析成 `("..." .. x) or "nil"`，
> 想兜底空值请写 `print("..." .. tostring(x))` 或 `local s = x and tostring(x) or "nil"`。

##### `web:unregisterFunction(name)`
注销函数（JS 再调用会 reject：`native function not registered: xxx`）。

```lua
web:unregisterFunction("onLogin")
```

##### `web:callJS(name, args[, callback])`
调用 JS 函数。`name` 支持点路径（逐级取属性，最后一级必须是函数），`this` 会自动绑定到父对象，
所以 `console.log` / `JSON.stringify` / `myApp.ui.toast` 这种都能直接调。
`args` 是参数数组（也可以直接给一个对象/值）。`callback(ok, value, error)` 拿到 JS 的返回值；
不传 callback 就是只管调用。

```lua
-- 传对象参数，拿返回值
web:callJS("onGameEvent", { event = "levelUp", level = 3 }, function(ok, value, err)
    if ok then
        print("JS 返回:", value.handledBy, value.echo.event)   -- js / levelUp
    else
        print("调用失败:", err)
    end
end)

-- 传多个参数
web:callJS("setUser", { "tom", 18 })

-- 点路径（this 自动绑定到 console）
web:callJS("console.log", "hello from lua")

-- 任意嵌套对象上的方法
web:callJS("myApp.ui.toast", "hi")
web:callJS("JSON.stringify", { a = 1 })   -- 返回 '{"a":1}'

-- 只调用，不关心结果
web:callJS("toast", { "hello" })
```

> 点路径里的对象不存在时返回错误：`JS function not found: a.b.c`。

##### `web:isBridgeReady()`
`window.native` 是否已注入且注册表已下发（等价于收到过 `bridgeready` 事件）。

```lua
if web:isBridgeReady() then web:callJS("ping", nil) end
```

#### 值转换规则

| Lua | JS | 备注 |
| --- | --- | --- |
| `nil` | `null` | `undefined` 也按 `null` 处理 |
| `true` / `false` | `true` / `false` | |
| 整数 `5` | `5` | 在 int 范围内按整数传 |
| 小数 `1.5` | `1.5` | |
| `"abc"` | `"abc"` | UTF-8 |
| 数组表 `{1, 2, 3}` | `[1, 2, 3]` | key 必须是 1..n |
| 字典表 `{a = 1}` | `{a: 1}` | 字符串 key；可嵌套 |

#### 限制（都是跨进程/安全的必然结果）

1. **异步**：JS 侧用 Promise，Lua 侧用 callback，没有同步返回。
2. **只传纯数据**：函数、Promise、Date、DOM 对象都会被丢成 `null`；嵌套深度上限 8。
3. `callJS` 调的 JS 函数如果返回 Promise，会被当成普通对象（不支持 await 它）。
4. `onGameEvent` 这类被调用的函数必须挂在 **`window` 上**（暂不支持 `a.b.c` 点路径）。
5. 页面导航/刷新后上下文会重建，`window.native` 会重新注入，`bridgeready` 会再派发一次。
6. render 进程崩溃后 CEF 会自动重载页面（≤3 次），重载后桥会自动重建。

#### 完整示例

见 `cocos2dx_lua/cef_bridge_demo`（JS 调 Lua 四个函数 + Lua 调 JS 并拿返回值 + 错误路径），
运行后输出 `cef_bridge_result.txt`。

```js
// 页面侧
window.onGameEvent = function (msg) {
  return { ok: true, echo: msg, handledBy: 'js' };
};
// 注册后会挂一个同名全局函数，直接调即可
BY_jsLoginSuccess(JSON.stringify({ token: 't1' }));
// 需要返回值就用 native.call（Promise）
native.call('add', [2, 3]).then(function (r) { console.log('ADD_RESULT=' + r); });
```

```lua
-- Lua 侧（回调签名：sender 在前，后面按顺序展开 JS 参数）
web:registerFunction("BY_jsLoginSuccess", function(sender, data)
    print("[cefwebview] login success", data)
end)
web:registerFunction("add", function(sender, a, b) return (a or 0) + (b or 0) end)

web:callJS("onGameEvent", { event = "levelUp", level = 3 }, function(ok, value, err)
    print(ok, value.handledBy, value.echo.level)
end)
```

### 4.12 开发者工具（F12）

windowed CEF **不会**自己处理 F12，所以由 render 进程注入的脚本监听 `F12` / `Ctrl+Shift+I`，
转发成一条桥消息，再由浏览器进程调 `CefBrowserHost::ShowDevTools()` 打开 Chromium 原生 DevTools 窗口
（Elements / Console / Network / Performance 等全都有）。

| 接口 / 快捷键 | 说明 |
| --- | --- |
| `web:showDevTools()` | 打开开发者窗口（独立窗口，不影响游戏） |
| `web:closeDevTools()` | 关闭开发者窗口 |
| `web:isDevToolsOpened()` | 当前是否开着 |
| 页面内按 `F12` | 网页有焦点时直接弹出 |
| 页面内按 `Ctrl+Shift+I` | 同上 |
| 事件 `devtools` | `"1"` 打开 / `"0"` 关闭 |

```lua
web:showDevTools()
print(web:isDevToolsOpened())   -- true

web:addEventListener("devtools", function(sender, state)
    print("devtools:", state)   -- "1" / "0"
end)

web:closeDevTools()
```

页面里也能主动开：`native.devTools()` / `native.closeDevTools()`。

> **焦点注意**：F12 需要网页（浏览器窗口/嵌入子窗口）拿到键盘焦点才会触发。
> 嵌入模式下如果焦点在游戏上，请自己在游戏里绑热键再调 `web:showDevTools()`，例如：
> ```lua
> local listener = cc.EventListenerKeyboard:create()
> listener:registerScriptHandler(function(keyCode, event)
>     if keyCode == cc.KeyCode.KEY_F12 then web:showDevTools() end
> end, cc.Handler.EVENT_KEYBOARD_PRESSED)
> cc.Director:getInstance():getEventDispatcher():addEventListenerWithSceneGraphPriority(listener, layer)
> ```

DevTools 窗口实拍（`cef_devtools_check/devtools_window.png`）：

![DevTools](cef_devtools_check/devtools_window.png)

**远程调试**（不想弹窗、或要看发布包）：设置环境变量端口，然后用本机/另一台机器的 Chrome 打开
`chrome://inspect` 或 `http://127.0.0.1:9222`：

```bat
set COCOS_CEF_REMOTE_DEBUG=9222
```

前提：`devtools_resources.pak` 必须和 exe 在同一目录（`cef.props` 复制运行库时已经包含它）。




## 5. 已验证

**嵌入模式**（`cef_embedded_demo`，Debug + Release）：

```
window mode = embedded / embedded=true
[cef] browser created: mode=embedded hwnd=00101CF8 parent=001C1B16 visible=1 rect=(60,83,800,460)
event created
loadend https://local.demo/
initial embedded rect = (60,180,800,460) size=800x460
console BUTTON_OK / PAGE_CLICK 404,288          <- 真鼠标点击网页按钮
after move#1 embedded rect = (200,100,900,480)  <- 节点移动/放大，子窗口跟着变
after move#2 embedded rect = (420,140,700,380)
loadend https://www.baidu.com/ title=百度一下，你就知道
hide node for 3s   -> 子窗口 visible=False
show node again    -> 子窗口 visible=True
closing / closed
```

窗口树（`EnumWindows`/`EnumChildWindows` 抓到）确认是**游戏窗口的子窗口**：

```
top GLFW30 (Cocos Simulator - cef_embedded_demo)
    child CefBrowserWindow 900x480
        child Chrome_WidgetWin_0
            child Chrome_RenderWidgetHostHWND [Chrome Legacy Window]
            child Intermediate D3D Window
```

游戏窗口截图（网页确实嵌在游戏画面里，cocos 的文字标签在网页上方正常显示）：

![嵌入效果](cef_embedded_demo/embedded_in_game.png)

**弹窗模式**（`cef_demo`）：独立窗口 1116x799，真实鼠标/键盘输入、`evaluateJS`、关闭都正常。

![弹窗效果](cef_demo/native_window.png)

**Lua 接口自检**（`cef_api_check`，把本文 4.2–4.9 的每个接口都调一遍）：

```
OK   create                 / getMode: embedded / isEmbedded
OK   isAlive(before created)    异步创建，created 之前为 false
OK   isAlive(after created)
OK   getEmbeddedRect        (180,40) 900x560
OK   getWindowSize          900x560
OK   getURL https://local.demo/   getTitle https://local.demo
OK   canGoBack true  /  canGoForward false
OK   getWindowHandle        0x87105C
OK   setZoomLevel/getZoomLevel 1.250
OK   event created / event loadend / event console EVAL_OK
OK   isAlive before close / isAlive after close
DONE
```

**JS ↔ C++ 双向桥**（`cef_bridge_demo`，Debug + Release）：

```
bridgeready (window.native injected)
console NATIVE_READY object has(BY_jsLoginSuccess)=true names=BY_jsLoginSuccess,add,echoTable,noReturn
console GLOBAL_TYPE=function                       <- 注册后自动挂到 window 上
JS->Lua BY_jsLoginSuccess data={"token":"t1","from":"global"} sender=embedded   <- 页面直接叫全局函数
JS->Lua BY_jsLoginSuccess data={"token":"t2","from":"promise"} sender=embedded
JS->Lua add -> 5
JS->Lua add -> 30                                  <- 页面里 add(10,20) 全局调用
JS->Lua echoTable a=1 b=x
JS->Lua noReturn (no return value)
console LOGIN_RESULT=ok:{"token":"t2","from":"promise"}   <- Promise 拿到 Lua 返回值
console ADD_RESULT=5
console ECHO_RESULT={"from":"lua","ok":true,"received":{"a":1,"b":"x"}}
console NO_RETURN=null
console EXPECTED_ERROR=native function not registered: missingFn
Lua->JS callJS(onGameEvent, {...})
console GOT_FROM_LUA {"event":"levelUp","level":3,"name":"ue4-game"}
Lua<-JS ok=true handledBy=js echoEvent=levelUp echoLevel=3   <- 拿到 JS 返回值
callJS missing -> ok=false err=JS function not found: notExistingFunction
console hello from lua                                       <- callJS("console.log", "hello")
callJS JSON.stringify -> ok=true value={"a":1,"b":"x"}        <- 点路径 + 返回值
callJS myApp.ui.toast -> ok=true value=toast:hi               <- 嵌套对象方法（this 已绑定）
callJS Math.max(3,9) -> ok=true value=9
callJS no.such.path -> ok=false err=JS function not found: no.such.path
```

关闭路径（`WM_CLOSE` 关闭主程序，Debug + Release 各跑多次）：

| 场景 | 退出耗时 | 崩溃 |
| --- | --- | --- |
| 弹窗打开时关程序 | 0.5s | 无 |
| 嵌入窗口打开时关程序 | 0.5s | 无 |
| 嵌入网页自己 `close()` 后继续玩 | 不退出，`closed` 正常派发 | 无 |

## 6. 构建注意（换机器/换 CEF 版本必看）

### 6.1 libcef_dll_wrapper 必须和工程 CRT 一致

官方包是 `/MT`，本工程是 `/MD`，直接链接会 `LNK2038`。已在 `build_md/` 用 `/MD`、`/MDd` 重编：

```bat
cd frameworks\cocos2d-x\external\cef_binary_75.1.14+gc81164e+chromium-75.0.3770.100_windows32
cmake -S . -B build_md -G "Visual Studio 17 2022" -A Win32 -DCEF_RUNTIME_LIBRARY_FLAG=/MD
cmake --build build_md --config Release --target libcef_dll_wrapper
cmake --build build_md --config Debug   --target libcef_dll_wrapper
```

### 6.2 运行时文件

`cef.props` 的 `CopyCefRuntime` 会把 `libcef.dll / chrome_elf.dll / d3dcompiler_47.dll /
libEGL.dll / libGLESv2.dll / *.bin / *.pak / icudtl.dat / locales / swiftshader` 复制到 exe 目录
（Debug → `simulator\win32`，Release → `publish\win32`）。

### 6.3 清单（manifest）

Chromium 75 的 renderer 用 `GetVersion()` 判断系统版本，清单里没有 `supportedOS`（Win8.1/10）
会直接 FATAL，表现为「窗口空白 / 不渲染」。工程已通过 `cocos2dx_lua.manifest` 处理。

### 6.4 Debug 链接

本工程 Debug PDB 有 400MB+，默认 `/ZI` 会 `LNK1201`。已改 `/Z7` + `DebugFastLink` +
`LinkIncremental=false`，并用 64 位 MSBuild：

```bat
"D:\Soft\VS2022\MSBuild\Current\Bin\amd64\MSBuild.exe" cocos2dx_lua.sln ^
    /p:Configuration=Debug /p:Platform=Win32 /p:PreferredToolArchitecture=x64
```

### 6.5 源码编码

`Classes/cef/*.cpp` 含中文注释，工程给它们加了 `/utf-8`；新增文件请保存为 UTF-8（建议带 BOM）。

## 7. 常见问题

### 7.1 关闭游戏时日志出现 network service / Unable to terminate process

```
ERROR:browser_process_sub_thread.cc(221)] Waited 75 ms for network service
WARNING:discardable_shared_memory_manager.cc(410)] Some MojoDiscardableSharedMemoryManagerImpls are still alive. They will be leaked.
ERROR:process_win.cc(168)] Unable to terminate process: 拒绝访问。 (0x5)
```

这是 **CEF 75 在 `CefShutdown()` 里拆自己的子进程**时打的日志，不是崩溃，也不是我们的代码出错：

| 日志 | 含义 |
| --- | --- |
| `Waited 75 ms for network service` | 关停时等 network service 进程退出（等不到就继续，所以只有几十毫秒） |
| `Some MojoDiscardableSharedMemoryManagerImpls are still alive` | Mojo 共享内存清理时的警告，进程退出后由系统回收 |
| `Unable to terminate process: 拒绝访问 (0x5)` | CEF 对已经在退出的子进程调 `TerminateProcess`，句柄没有权限 → 拒绝访问 |

已经做的处理（能缩短窗口期、让退出更快，但不能完全消除上面三行，因为它们由 CEF 内部产生）：

1. **两阶段关闭**（`SimulatorWin.cpp` → `CefManager::onMainWindowClose()`）：
   主窗口收到 `WM_CLOSE` 时先拦住这次关闭、把所有浏览器关掉，等浏览器真正关完
   （`_browsers` 为空，最多等 2s）再重发一次 `WM_CLOSE` 放行；
2. **嵌入模式不等**：CEF 的子窗口只有父窗口销毁后才走得完关闭流程，所以嵌入模式直接发起关闭
   并放行（不再白等），实测退出 **0.5s**；
3. `CefShutdown()` 前再泵 ~100ms，让收尾任务跑完。

### 7.2 关闭时崩溃：`0xC000041D`（用户回调期间遇到未经处理的异常）

**原因**：节点和 CEF 浏览器的生命周期不一致。嵌入模式下节点会随场景销毁，但 CEF 浏览器还活着；
它在关闭完成后回调 `OnBeforeClose` → 转发 lambda → 打到已经析构的 `CefBrowserView`
（崩溃点通常落在 `CefBrowserView::dispatch()`），访问已释放的 `_handlers`。

**修复**（两个都做了，双保险）：

1. `CefBrowserView::~CefBrowserView()` 里先把共享的 `_alive` 标记置 false，
   再 `removeForwardedListeners()` 把注册到 `CefWindowBrowser` 上的 12 个事件转发全部摘掉；
2. 转发 lambda 捕获 `std::shared_ptr<bool> _alive`，进入 `dispatch` 前判空/判活，
   即使漏摘也不会访问野指针；
3. 嵌入模式的节点析构时会主动 `close()` 掉它托管的子窗口，避免留下孤儿窗口。

实测（Debug/Release，各模式连跑多次）：退出 0.5–0.6s，`0xC000041D` 未再出现；
默认日志模式下 `cef_debug.log` 里仍会有上面那三行，属于 CEF 自身收尾日志。

**如果不想看到这些日志**（发布版通常如此），设置环境变量即可：

```
set COCOS_CEF_LOG=0
```

默认是 `WARNING` 级并写到 exe 旁的 `cef_debug.log`（排障用，比如空白页是缺 manifest 还是缺 pak 文件）；
设了 `COCOS_CEF_LOG=0` 之后既不写日志文件，那条 stderr 也不会再出现（实测退出 0.5s、零噪音）。

实测关闭耗时：弹窗模式 ~0.2–0.5s，嵌入模式 ~1–5s（嵌入的子窗口要等父窗口销毁后才走完关闭流程）。

| 现象 | 原因 / 处理 |
| --- | --- |
| `create()` 返回 nil | exe 目录缺 `libcef.dll` / `*.pak` / `locales`，或 `CefInitialize` 失败（看 `cef_debug.log`） |
| 创建完窗口一闪就没 | 嵌入模式的节点没 `addChild`（帧末被回收）→ 浏览器跟着关闭；先 `addChild` 再加场景 |
| 网页一 `close()` 整个游戏跟着退出 | 旧版本问题，已修：嵌入模式 `close()` 前会把子窗口从游戏窗口上摘下来，见 4.6 |
| `removeFromParent()` 之后弹窗还在 | 旧版本问题，已修：现在两种模式下移除节点都会关闭浏览器；也可以直接用 `web:close()` |
| 在 JS 回调里 `removeFromParent()` 崩溃（`this=0xDDDDDDDD`，栈在 `isClosed()`） | 旧版本问题，已修：`removeFromParent` 现在先关浏览器再摘节点，不会在对象析构后继续访问成员 |
| 窗口空白 | 缺 manifest 的 `supportedOS`（6.3），或缺 `icudtl.dat`/`*.pak` |
| 嵌入的网页位置偏了 / 大小不对 | 检查是否在会被缩放/旋转的父节点里；旋转无法同步（子窗口只能平移+改尺寸） |
| 网页盖住了游戏 UI | 子窗口天然在 GL 之上；用 `show(false)` 临时隐藏，或把 UI 挪到网页矩形之外 |
| 点链接卡死 | 已处理：`target=_blank` 延迟导航、JS 对话框自动应答、渲染进程崩溃自动重载（`crash` 事件） |
| 窗口不在任务栏 / 抢焦点 | 弹窗是 owner 窗口（跟随游戏窗口）；嵌入用 `SW_SHOWNA` 不抢焦点 |
| JS 里 `window.native` 是 `undefined` | 页面还没注入桥：等 `bridgeready` 事件，或先 `native.ready`；确认页面是 http(s)/data 而不是 `chrome://` 之类特权页 |
| `Uncaught ReferenceError: xxx is not defined` | ① 名字拼错；② `registerFunction` 之后页面**还没收到注册表**（等 `bridgeready` 或 `native.ready`）；③ 页面自己定义了同名函数时我们不覆盖，检查是否被页面逻辑删了 |
| `native.call(...)` 一直不 resolve | Lua 侧没有 `registerFunction` 同名函数（会 reject，看 `EXPECTED_ERROR` 日志）；或 render 进程刚崩溃正在重载 |
| `callJS` 报 `JS function not found` | 函数必须挂在 `window` 上且**已定义**；页面还没加载完就先等 `bridgeready` |
| 按 F12 没反应 | 焦点不在网页上（先点一下网页）；或页面是 `chrome://` 之类特权页。游戏侧热键请调 `web:showDevTools()` |
| DevTools 打开是空白 | exe 目录缺 `devtools_resources.pak`（`cef.props` 会自动复制，检查构建产物） |
