--[[
    cc.CefBrowserView（原生窗口版）演示 / 自检

    运行：
        simulator\win32\cocos2dx_lua.exe -workdir D:\Work\Client\Cocos2dx\cocos2dx_lua\cef_demo

    说明：网页显示在 CEF 自己创建的原生 Windows 窗口里（不贴 cocos 纹理），
          游戏窗口这边只显示状态文字，方便观察事件是否正常。
]]

local director = cc.Director:getInstance()
local winSize = director:getWinSize()

local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local title = cc.Label:createWithSystemFont("cc.CefBrowserView demo (native window)", "Consolas", 22)
title:setPosition(winSize.width * 0.5, winSize.height - 40)
scene:addChild(title, 10)

local status = cc.Label:createWithSystemFont("status: creating browser window...", "Consolas", 18)
status:setAnchorPoint(0, 1)
status:setPosition(24, winSize.height - 90)
scene:addChild(status, 10)

local status2 = cc.Label:createWithSystemFont("events: (none)", "Consolas", 15)
status2:setAnchorPoint(0, 1)
status2:setPosition(24, winSize.height - 120)
scene:addChild(status2, 10)

local hint = cc.Label:createWithSystemFont(
    "the web page is shown in a native window; click / type there directly", "Consolas", 15)
hint:setAnchorPoint(0, 1)
hint:setPosition(24, winSize.height - 150)
scene:addChild(hint, 10)

local elapsed = 0
local events = {}
local logFile = nil

local function log(text)
    print(text)
    if not logFile then
        logFile = io.open("cef_demo_result.txt", "a")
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
    local f = io.open("cef_demo_result.txt", "w")
    if f then f:close() end
    logFile = nil
end

resetLog()

local function pushEvent(name, value)
    events[#events + 1] = string.format("%s(%s)", name, tostring(value))
    if #events > 4 then
        table.remove(events, 1)
    end
    status2:setString("events: " .. table.concat(events, " | "))
    log(string.format("event %s -> %s", name, tostring(value)))
end

-- 创建浏览器：url, 宽, 高, isPopup, webTitle
--   isPopup = true   独立弹出窗口（默认）
--   isPopup = false  贴在游戏主窗口里的子窗口（见 cef_embedded_demo）
local web = cc.CefBrowserView:create("", 1100, 760, true, "CEF 75 in cocos2d-x")
if not web then
    log("create FAILED (check libcef.dll / *.pak next to the exe)")
    director:runWithScene(scene)
    return
end

log("window mode = " .. web:getMode() .. " / embedded=" .. tostring(web:isEmbedded()))

web:addEventListener("created", function(sender) pushEvent("created", "") end)
web:addEventListener("loadstart", function(sender, url) pushEvent("loadstart", url) end)
web:addEventListener("loadend", function(sender, url)
    pushEvent("loadend", url)
    status:setString(string.format("status: loaded %s | title=%s", url, sender:getTitle()))
end)
web:addEventListener("loaderror", function(sender, url) pushEvent("loaderror", url) end)
web:addEventListener("title", function(sender, value) pushEvent("title", value) end)
web:addEventListener("console", function(sender, msg) pushEvent("console", msg) end)
web:addEventListener("custom", function(sender, url) pushEvent("custom", url) end)
web:addEventListener("jsdialog", function(sender, msg) pushEvent("jsdialog", msg) end)
web:addEventListener("closed", function(sender)
    pushEvent("closed", "")
    status:setString("status: browser window closed")
end)

local html = [[
<html><head><meta charset="utf-8"><style>
body{margin:0;font-family:'Microsoft YaHei',sans-serif;color:#eaeaea;
background:linear-gradient(135deg,#1b2735,#2d3f56);
display:flex;flex-direction:column;align-items:center;justify-content:center;height:100vh;}
h1{margin:0 0 6px;font-size:34px}
p{margin:3px;color:#9fb3c8}
input{margin-top:16px;padding:10px 14px;width:420px;font-size:17px;border-radius:8px;
border:1px solid #4a6180;background:#0e1621;color:#8ff;}
button{margin-top:12px;padding:10px 22px;font-size:17px;border-radius:8px;border:0;
background:#3d8bfd;color:#fff;cursor:pointer}
</style></head><body>
<h1>CEF 75 in cocos2d-x</h1>
<p>native window rendering, no texture upload</p>
<p>click the input, type something, press the button</p>
<input id="t" placeholder="type here..." />
<button onclick="console.log('BUTTON_CLICKED:' + document.getElementById('t').value)">Send to Lua</button>
<script>
document.addEventListener('click', function (e) { console.log('PAGE_CLICK ' + e.clientX + ',' + e.clientY); });
document.addEventListener('keydown', function (e) { console.log('PAGE_KEY ' + e.key + '/' + e.keyCode); });
</script>
</body></html>
]]

web:loadString(html, "https://local.demo/")

local actions = {
    { t = 10, fn = function()
        log("loadURL https://www.baidu.com")
        web:loadURL("https://www.baidu.com")
    end },
    { t = 22, fn = function()
        log("evaluateJS console.log")
        web:evaluateJS("console.log('EVAL_OK title=' + document.title)")
    end },
    { t = 30, fn = function()
        local w, h = web:getWindowSize()
        log(string.format("window size=%dx%d handle=%d", w, h, web:getWindowHandle()))
    end },
    { t = 36, fn = function()
        log("closing")
        web:close()
    end },
    { t = 40, fn = function()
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
