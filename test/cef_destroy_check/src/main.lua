-- 复现用户场景：JS 回调里 self.cefWebView:removeFromParent() + 置 nil

local director = cc.Director:getInstance()
local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local file = nil
local function log(text)
    print(text)
    if not file then file = io.open("destroy_check_result.txt", "w") end
    if file then file:write(text .. "\n"); file:flush() end
end

local f = io.open("destroy_check_result.txt", "w"); if f then f:close() end
file = nil

local self_ = { cefWebView = nil }

local function pageFor(tag)
    local js = string.format([[
setTimeout(function () {
  if (typeof BY_jsLoginSuccess === 'function') {
    console.log('CALL_JS_%s');
    BY_jsLoginSuccess(JSON.stringify({ token: 'tok-%s', tag: '%s' }));
  } else {
    console.log('NO_GLOBAL_%s');
  }
}, 1200);
]], tag, tag, tag, tag)

    return '<html><head><meta charset="utf-8"></head>'
        .. '<body style="background:#182430;color:#eee;font-family:sans-serif">'
        .. '<h1>' .. tag .. '</h1><script>' .. js .. '</script></body></html>'
end

local function createEmbedded(tag)
    local web = cc.CefBrowserView:create("", 700, 420, false)
    if not web then
        log("create FAILED " .. tag)
        return nil
    end

    web:setPosition(120, 90)
    scene:addChild(web)

    web:addEventListener("console", function(sender, msg) log(tag .. " console " .. msg) end)
    web:addEventListener("bridgeready", function() log(tag .. " bridgeready") end)

    web:registerFunction("BY_jsLoginSuccess", function(NwebView, INdata)
        log(string.format("%s BY_jsLoginSuccess data=%s", tag, tostring(INdata)))
        if self_.cefWebView then
            log(tag .. " -> removeFromParent() inside callback")
            self_.cefWebView:removeFromParent()
            self_.cefWebView = nil
            log(tag .. " -> removed, cefWebView=nil")
        end
    end)

    web:loadString(pageFor(tag), "https://local.demo/")
    return web
end

self_.cefWebView = createEmbedded("A")
log("A created, mode=" .. tostring(self_.cefWebView and self_.cefWebView:getMode()))

-- 弹窗模式同样在回调里 removeFromParent（验证两条路径都不崩）
local popup = nil
local function createPopup(tag)
    local web = cc.CefBrowserView:create("", 700, 420, true, "popup-" .. tag)
    if not web then
        log("create FAILED " .. tag)
        return nil
    end

    web:addEventListener("console", function(sender, msg) log(tag .. " console " .. msg) end)
    web:registerFunction("BY_jsLoginSuccess", function(NwebView, INdata)
        log(string.format("%s BY_jsLoginSuccess data=%s", tag, tostring(INdata)))
        if popup then
            log(tag .. " -> removeFromParent() inside callback (popup)")
            popup:removeFromParent()
            popup = nil
            log(tag .. " -> popup removed")
        end
    end)

    web:loadString(pageFor(tag), "https://local.demo/")
    return web
end

local elapsed = 0
local step = 0
local handler = nil

local function tick(dt)
    elapsed = elapsed + dt

    if step == 0 and elapsed > 5.0 then
        step = 1
        log("--- create second embedded view B ---")
        self_.cefWebView = createEmbedded("B")
        log("B created=" .. tostring(self_.cefWebView ~= nil))
    elseif step == 1 and elapsed > 7.0 then
        step = 2
        log("--- create popup view C ---")
        popup = createPopup("C")
        log("C created=" .. tostring(popup ~= nil))
    elseif step == 2 and elapsed > 13.0 then
        step = 3
        log("--- still alive, no crash; closing ---")
        if self_.cefWebView then
            self_.cefWebView:removeFromParent()
            self_.cefWebView = nil
        end
        if popup then
            popup:removeFromParent()
            popup = nil
        end
        log("done")
        director:getScheduler():unscheduleScriptFunc(handler)
    end
end

handler = director:getScheduler():scheduleScriptFunc(tick, 0, false)
director:runWithScene(scene)
