--[[
    原生窗口版链接点击测试（用真鼠标在网页窗口里点）

    运行：
        simulator\win32\cocos2dx_lua.exe -workdir D:\Work\Client\Cocos2dx\cocos2dx_lua\cef_link_test

    页面里 6 个色块分别是：
      1 普通同窗口链接  2 target=_blank  3 #hash
      4 alert()         5 confirm()      6 window.open()

    每秒写一行心跳（link_test_result.txt）：
      * 心跳停了         -> 主线程被卡死
      * 心跳还在但没事件 -> 看 URL / loading 字段判断卡在哪
]]

local director = cc.Director:getInstance()
local winSize = director:getWinSize()

local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local label = cc.Label:createWithSystemFont("link test", "Consolas", 16)
label:setAnchorPoint(0, 1)
label:setPosition(16, winSize.height - 10)
scene:addChild(label, 10)

local hint = cc.Label:createWithSystemFont(
    "click the colored blocks in the CEF window with the REAL mouse", "Consolas", 16)
hint:setAnchorPoint(0, 1)
hint:setPosition(16, winSize.height - 36)
scene:addChild(hint, 10)

local elapsed = 0
local logFile = nil

local function log(text)
    print(text)
    if not logFile then
        logFile = io.open("link_test_result.txt", "a")
    end
    if logFile then
        logFile:write(string.format("[%6.2fs] %s\n", elapsed, text))
        logFile:flush()
    end
    if label then
        label:setString(string.format("%.1fs %s", elapsed, text))
    end
end

local function resetLog()
    local f = io.open("link_test_result.txt", "w")
    if f then f:close() end
    logFile = nil
end

resetLog()

local web = cc.CefBrowserView:create("", 1100, 700, true, "CEF link test")
if not web then
    log("create FAILED")
    director:runWithScene(scene)
    return
end

web:addEventListener("created", function() log("created") end)
web:addEventListener("loadstart", function(s, url) log("loadstart " .. url) end)
web:addEventListener("loadend", function(s, url) log("loadend " .. url .. " title=" .. tostring(s:getTitle())) end)
web:addEventListener("loaderror", function(s, url) log("loaderror " .. url) end)
web:addEventListener("address", function(s, url) log("address " .. url) end)
web:addEventListener("popup", function(s, url) log("popup " .. url) end)
web:addEventListener("jsdialog", function(s, msg) log("jsdialog " .. msg) end)
web:addEventListener("console", function(s, msg) log("console " .. msg) end)
web:addEventListener("crash", function(s, msg) log("RENDER_CRASH " .. msg) end)
web:addEventListener("closed", function() log("closed") end)

local html = [[
<html><head><meta charset="utf-8"><style>
body{margin:0;font-family:Consolas,monospace;background:#1b2735;color:#eaeaea}
a.blk{display:block;height:80px;line-height:80px;margin:10px;font-size:20px;
background:#2d4a6b;color:#fff;text-align:center;text-decoration:none}
</style></head><body>
<a class="blk" href="https://www.baidu.com">1 same-window link</a>
<a class="blk" href="https://www.baidu.com" target="_blank">2 target=_blank link</a>
<a class="blk" href="#hash">3 hash link</a>
<a class="blk" href="javascript:alert('ALERT_FROM_PAGE')">4 alert() link</a>
<a class="blk" href="javascript:console.log('CONFIRM_RESULT=' + confirm('CONFIRM_FROM_PAGE'))">5 confirm() link</a>
<a class="blk" href="javascript:window.open('https://www.baidu.com')">6 window.open() link</a>
</body></html>
]]

web:loadString(html, "https://link.test/")

local lastBeat = 0

local function tick(dt)
    elapsed = elapsed + dt

    if elapsed - lastBeat >= 1.0 then
        lastBeat = elapsed
        log(string.format("HB url=%s title=%s loading=%s alive=%s",
            web:getURL(), web:getTitle(), tostring(web:isLoading()), tostring(web:isAlive())))
    end
end

director:getScheduler():scheduleScriptFunc(tick, 0, false)
director:runWithScene(scene)
