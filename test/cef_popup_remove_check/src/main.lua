-- 弹窗模式下 removeFromParent 是否关闭窗口的验证

local director = cc.Director:getInstance()
local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local file = nil
local function log(text)
    print(text)
    if not file then file = io.open("popup_remove_result.txt", "w") end
    if file then file:write(text .. "\n"); file:flush() end
end

local f = io.open("popup_remove_result.txt", "w"); if f then f:close() end
file = nil

-- A：加进场景的弹窗
local webA = cc.CefBrowserView:create("", 700, 420, true, "popup-A-added")
webA:loadString("<html><body style='background:#203040;color:#fff'>A</body></html>", "https://local.demo/")
scene:addChild(webA)
log("A created, mode=" .. tostring(webA:getMode()) .. " alive=" .. tostring(webA:isAlive()))

-- B：从没加进场景的弹窗（这是弹窗模式最常见的用法）
local webB = cc.CefBrowserView:create("", 700, 420, true, "popup-B-never-added")
webB:loadString("<html><body style='background:#402030;color:#fff'>B</body></html>", "https://local.demo/")
log("B created, parent=" .. tostring(webB:getParent()))

local elapsed = 0
local step = 0
local handler = nil

local function tick(dt)
    elapsed = elapsed + dt

    if step == 0 and elapsed > 3.0 then
        step = 1
        log("A removeFromParent()  (A 有父节点)")
        webA:removeFromParent()
    elseif step == 1 and elapsed > 4.5 then
        step = 2
        log("A alive=" .. tostring(webA:isAlive()))
        log("B removeFromParent()  (B 没有父节点)")
        webB:removeFromParent()
    elseif step == 2 and elapsed > 6.0 then
        step = 3
        log("B alive=" .. tostring(webB:isAlive()))
        log("done")
        director:getScheduler():unscheduleScriptFunc(handler)
    end
end

handler = director:getScheduler():scheduleScriptFunc(tick, 0, false)
director:runWithScene(scene)
