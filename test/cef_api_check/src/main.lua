-- 一次性跑完 README 里记录的每个 Lua 接口，确认接口和示例都是真实可用的。

local director = cc.Director:getInstance()
local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local file = nil
local function log(text)
    print(text)
    if not file then file = io.open("api_check_result.txt", "w") end
    if file then file:write(text .. "\n"); file:flush() end
end

local function check(name, ok, extra)
    log(string.format("%s %-22s %s", ok and "OK  " or "FAIL", name, extra or ""))
end

local f = io.open("api_check_result.txt", "w"); if f then f:close() end

-- 1) create：空 url + 嵌入 + 稍后加载
local web = cc.CefBrowserView:create("", 900, 560, false)
check("create", web ~= nil)
if not web then director:runWithScene(scene); return end

-- 2) 状态查询
check("getMode", web:getMode() == "embedded", web:getMode())
check("isEmbedded", web:isEmbedded() == true)
check("isAlive(before created)", web:isAlive() == false, "异步创建，created 之前为 false")

-- 3) 事件注册 / 移除
local seen = {}
web:addEventListener("created", function() seen.created = true end)
web:addEventListener("loadend", function(sender, url) seen.loadend = url end)
web:addEventListener("title", function(sender, t) seen.title = t end)
web:addEventListener("console", function(sender, m) seen.console = m end)

-- 4) 加载 HTML 字符串
web:loadString("<html><head><meta charset='utf-8'></head><body style='background:#123'>"
    .. "<h1 id='t'>api check</h1><script>console.log('PING')</script></body></html>",
    "https://local.demo/")

-- 5) 节点接口（嵌入模式同步到子窗口）
web:setPosition(180, 120)
web:addChild(cc.Node:create())
web:setContentSize(900, 560)
scene:addChild(web)     -- 嵌入模式必须进场景：节点没有别的持有者

local elapsed = 0
local step = 1
local function tick(dt)
    elapsed = elapsed + dt
    if step == 1 and elapsed > 2.0 then
        step = 2
        check("isAlive(after created)", web:isAlive() == true)
        local x, y, w, h = web:getEmbeddedRect()
        check("getEmbeddedRect", w > 100 and h > 100, string.format("(%d,%d) %dx%d", x, y, w, h))
        local sw, sh = web:getWindowSize()
        check("getWindowSize", sw > 100 and sh > 100, sw .. "x" .. sh)
        check("isLoading", web:isLoading() == false or web:isLoading() == true)
        check("getURL", type(web:getURL()) == "string", web:getURL())
        check("getTitle", type(web:getTitle()) == "string", web:getTitle())
        check("canGoBack", type(web:canGoBack()) == "boolean", tostring(web:canGoBack()))
        check("canGoForward", type(web:canGoForward()) == "boolean", tostring(web:canGoForward()))
        check("getWindowHandle", web:getWindowHandle() > 0,
              string.format("0x%X", web:getWindowHandle()))

        web:setZoomLevel(1.25)
        check("setZoomLevel/getZoomLevel", math.abs(web:getZoomLevel() - 1.25) < 0.01,
              string.format("%.3f", web:getZoomLevel()))
        web:setZoomLevel(1.0)

        web:evaluateJS("document.body.style.background='#2b2f36';console.log('EVAL_OK')")
        web:setWindowSize(800, 500)
        web:setContentSize(800, 500)
        web:setWindowTitle("ignored in embedded")
        web:centerOnWindow()
        web:focus()
        web:show(false)
    elseif step == 2 and elapsed > 2.5 then
        step = 3
        web:show(true)
        web:show()
    elseif step == 3 and elapsed > 4.0 then
        step = 4
        web:removeEventListener("title")
        check("event created", seen.created == true)
        check("event loadend", seen.loadend == "https://local.demo/", tostring(seen.loadend))
        check("event console", seen.console ~= nil, tostring(seen.console))

        -- 导航接口
        web:reload()
        web:loadURL("https://local.demo/")
        web:stopLoading()
        if web:canGoBack() then web:goBack() end
        if web:canGoForward() then web:goForward() end
    elseif step == 4 and elapsed > 6.0 then
        step = 5
        check("isAlive before close", web:isAlive() == true)
        web:close()
    elseif step == 5 and elapsed > 8.0 then
        step = 6
        check("isAlive after close", web:isAlive() == false)
        log("DONE")
        director:getScheduler():unscheduleScriptFunc(tick)
    end
end

director:getScheduler():scheduleScriptFunc(tick, 0, false)
director:runWithScene(scene)
