-- DevTools 自检：Lua 主动打开 / 关闭，再用 JS 模拟 F12 打开

local director = cc.Director:getInstance()
local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local file = nil
local function log(text)
    print(text)
    if not file then file = io.open("devtools_check_result.txt", "w") end
    if file then file:write(text .. "\n"); file:flush() end
end

local f = io.open("devtools_check_result.txt", "w"); if f then f:close() end
file = nil

local web = cc.CefBrowserView:create("", 900, 520, false)
if not web then
    log("create FAILED")
    director:runWithScene(scene)
    return
end

web:setPosition(180, 110)
scene:addChild(web)

web:loadString([[
<html><head><meta charset="utf-8"></head>
<body style="background:#182430;color:#e6e6e6;font-family:sans-serif">
<h1 id="h">devtools test</h1>
<script>
document.getElementById('h').onclick = function () { console.log('CLICKED'); };
</script>
</body></html>
]], "https://local.demo/")

web:addEventListener("loadend", function(sender, url) log("loadend " .. url) end)
web:addEventListener("bridgeready", function() log("bridgeready") end)
web:addEventListener("devtools", function(sender, state)
    log("event devtools state=" .. tostring(state))
end)

local elapsed = 0
local step = 0
local handler = nil

local function tick(dt)
    elapsed = elapsed + dt

    if step == 0 and elapsed > 3.0 then
        step = 1
        log("Lua showDevTools()")
        web:showDevTools()
        log("isDevToolsOpened=" .. tostring(web:isDevToolsOpened()))
    elseif step == 1 and elapsed > 6.0 then
        step = 2
        log("Lua closeDevTools()")
        web:closeDevTools()
        log("isDevToolsOpened=" .. tostring(web:isDevToolsOpened()))
    elseif step == 2 and elapsed > 8.0 then
        step = 3
        log("JS dispatch F12")
        web:evaluateJS("window.dispatchEvent(new KeyboardEvent('keydown', {key:'F12'}))")
    elseif step == 3 and elapsed > 11.0 then
        step = 4
        log("after F12 isDevToolsOpened=" .. tostring(web:isDevToolsOpened()))
        log("done")
        director:getScheduler():unscheduleScriptFunc(handler)
    end
end

handler = director:getScheduler():scheduleScriptFunc(tick, 0, false)
director:runWithScene(scene)
