--[[
    cc.CefBrowserView —— 嵌入模式（游戏窗口的子窗口）演示 / 自检

    运行：
        simulator\win32\cocos2dx_lua.exe -workdir D:\Work\Client\Cocos2dx\cocos2dx_lua\cef_embedded_demo

    原理：CEF 用 CefWindowInfo::SetAsChild(游戏窗口HWND, rect) 在游戏主窗口里创建一个
          WS_CHILD 子窗口来渲染网页；本节点每帧把「世界坐标 -> 窗口客户区像素」算出来，
          调用 MoveWindow 同步子窗口的位置和大小。

    自检流程：
        0s   创建嵌入窗口 + 加载本地页面
        3s   把节点从 (60,80) 移到 (200,140) 并放大到 900x480  -> 子窗口应跟着动
        9s   改成 (420,200) 700x380                            -> 再动一次
        15s  加载 https://www.baidu.com
        24s  隐藏节点 3 秒（子窗口应一起消失）再显示
        30s  close()
]]

local director = cc.Director:getInstance()
local winSize = director:getWinSize()

local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local status = cc.Label:createWithSystemFont("status: creating embedded browser...", "Consolas", 18)
status:setAnchorPoint(0, 1)
status:setPosition(24, winSize.height - 20)
scene:addChild(status, 10)

local hint = cc.Label:createWithSystemFont(
    "the web page should sit INSIDE the game window at the node position", "Consolas", 15)
hint:setAnchorPoint(0, 1)
hint:setPosition(24, winSize.height - 48)
scene:addChild(hint, 10)

local elapsed = 0
local logFile = nil

local function log(text)
    print(text)
    if not logFile then
        logFile = io.open("cef_embedded_result.txt", "a")
    end
    if logFile then
        logFile:write(string.format("[%6.2fs] %s\n", elapsed, text))
        logFile:flush()
    end
    if status then
        status:setString(string.format("%.1fs %s", elapsed, text))
    end
end

local function resetLog()
    local f = io.open("cef_embedded_result.txt", "w")
    if f then f:close() end
    logFile = nil
end

resetLog()

-- 关键：第 4 个参数 isPopup = false -> 嵌入游戏窗口的子窗口
local web = cc.CefBrowserView:create("", 800, 460, false)
if not web then
    log("create FAILED")
    director:runWithScene(scene)
    return
end

web:setPosition(60, 80)
scene:addChild(web, 1)

log("window mode = " .. web:getMode() .. " / embedded=" .. tostring(web:isEmbedded()))

web:addEventListener("created", function() log("event created") end)
web:addEventListener("loadstart", function(s, url) log("loadstart " .. url) end)
web:addEventListener("loadend", function(s, url)
    log(string.format("loadend %s title=%s", url, s:getTitle()))
end)
web:addEventListener("loaderror", function(s, url) log("loaderror " .. url) end)
web:addEventListener("console", function(s, msg) log("console " .. msg) end)
web:addEventListener("closed", function() log("closed") end)

local html = [[
<html><head><meta charset="utf-8"><style>
body{margin:0;font-family:'Microsoft YaHei',sans-serif;color:#eaeaea;
background:linear-gradient(135deg,#1b2735,#2d3f56);
display:flex;flex-direction:column;align-items:center;justify-content:center;height:100vh;}
h1{margin:0 0 6px;font-size:32px}
p{margin:3px;color:#9fb3c8}
button{margin-top:14px;padding:10px 22px;font-size:17px;border-radius:8px;border:0;
background:#3d8bfd;color:#fff;cursor:pointer}
</style></head><body>
<h1>embedded native window</h1>
<p>WS_CHILD of the cocos window, rendered by Chromium</p>
<p>move / resize / hide with the node below</p>
<button onclick="console.log('BUTTON_OK')">click me</button>
<script>
document.addEventListener('click', function (e) { console.log('PAGE_CLICK ' + e.clientX + ',' + e.clientY); });
document.addEventListener('keydown', function (e) { console.log('PAGE_KEY ' + e.key); });
</script>
</body></html>
]]

web:loadString(html, "https://local.demo/")

local function dumpRect(tag)
    local x, y, w, h = web:getEmbeddedRect()
    log(string.format("%s embedded rect = (%d,%d,%d,%d) size=%dx%d",
        tag, x, y, w, h, web:getWindowSize()))
end

local actions = {
    { t = 1, fn = function() dumpRect("initial") end },
    { t = 3, fn = function()
        log("move node -> (200,140) 900x480")
        web:setPosition(200, 140)
        web:setContentSize(900, 480)
    end },
    { t = 4, fn = function() dumpRect("after move#1") end },
    { t = 9, fn = function()
        log("move node -> (420,200) 700x380")
        web:setPosition(420, 200)
        web:setContentSize(700, 380)
    end },
    { t = 10, fn = function() dumpRect("after move#2") end },
    { t = 15, fn = function()
        log("loadURL https://www.baidu.com")
        web:loadURL("https://www.baidu.com")
    end },
    { t = 18, fn = function() dumpRect("after nav") end },
    { t = 24, fn = function()
        log("hide node for 3s")
        web:setVisible(false)
    end },
    { t = 27, fn = function()
        log("show node again")
        web:setVisible(true)
    end },
    { t = 30, fn = function()
        log("closing")
        web:close()
    end },
    { t = 33, fn = function()
        log("done alive=" .. tostring(web:isAlive()))
    end },
}

local nextAction = 1

local function tick(dt)
    elapsed = elapsed + dt

    while nextAction <= #actions and elapsed >= actions[nextAction].t do
        local action = actions[nextAction]
        nextAction = nextAction + 1
        action.fn()
    end
end

director:getScheduler():scheduleScriptFunc(tick, 0, false)
director:runWithScene(scene)
