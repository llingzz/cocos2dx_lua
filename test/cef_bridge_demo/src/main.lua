--[[
    JS <-> C++ 双向桥演示 / 自检（window.native, CefV8Handler）

    JS -> C++（两种调用方式都行）：
        native.call("add", [2, 3]).then(r => ...)     // Promise，resolve 成 Lua 的返回值
        add(2, 3)                                     // 注册后自动挂到 window 上的同名全局函数
    C++ -> JS：
        web:callJS("onGameEvent", { event = "levelUp" }, function(ok, value, err) ... end)

    Lua 回调签名：function(sender, ...)  —— sender 是本 view，后面按顺序展开 JS 参数。

    运行：
        simulator\win32\cocos2dx_lua.exe -workdir D:\Work\Client\Cocos2dx\cocos2dx_lua\cef_bridge_demo
    输出：cef_bridge_result.txt
]]

local director = cc.Director:getInstance()
local winSize = director:getWinSize()

local scene = cc.Scene:create()
scene:addChild(cc.Layer:create(), -1)

local status = cc.Label:createWithSystemFont("bridge demo", "Consolas", 18)
status:setAnchorPoint(0, 1)
status:setPosition(20, winSize.height - 16)
scene:addChild(status, 10)

local file = nil
local function log(text)
    print(text)
    if not file then file = io.open("cef_bridge_result.txt", "w") end
    if file then file:write(text .. "\n"); file:flush() end
    if status then status:setString(text) end
end

local f = io.open("cef_bridge_result.txt", "w"); if f then f:close() end
file = nil

local web = cc.CefBrowserView:create("", 900, 520, false)
if not web then
    log("create FAILED")
    director:runWithScene(scene)
    return
end

web:setPosition(180, 110)
scene:addChild(web)

-- ---------------------------------------------------------------------------
-- C++/Lua 侧：注册 JS 可调用的函数（回调签名 function(sender, ...)）
-- ---------------------------------------------------------------------------

-- 模拟登录成功：页面直接调全局 BY_jsLoginSuccess(jsonString)
web:registerFunction("BY_jsLoginSuccess", function(sender, data)
    log(string.format("JS->Lua BY_jsLoginSuccess data=%s sender=%s",
        tostring(data), tostring(sender and sender.getMode and sender:getMode())))
    return "ok:" .. tostring(data)
end)

web:registerFunction("add", function(sender, a, b)
    local sum = (tonumber(a) or 0) + (tonumber(b) or 0)
    log("JS->Lua add -> " .. tostring(sum))
    return sum
end)

web:registerFunction("echoTable", function(sender, value)
    log(string.format("JS->Lua echoTable a=%s b=%s",
        tostring(value and value.a), tostring(value and value.b)))
    return { ok = true, from = "lua", received = value }
end)

web:registerFunction("noReturn", function(sender)
    log("JS->Lua noReturn (no return value)")
end)

-- ---------------------------------------------------------------------------
-- 页面
-- ---------------------------------------------------------------------------

local html = [[
<html><head><meta charset="utf-8"><style>
body{margin:0;font-family:'Microsoft YaHei',sans-serif;background:#101820;color:#e6e6e6;
display:flex;flex-direction:column;align-items:center;justify-content:center;height:100vh}
h1{font-size:26px;margin:0 0 10px} p{color:#8fa6bb;margin:2px} #log{margin-top:14px;font-size:13px;
color:#7fd1a0;white-space:pre;text-align:left;min-height:80px}
</style></head><body>
<h1>JS &lt;-&gt; C++ bridge</h1>
<p>window.native is injected by CefV8Handler</p>
<p>Lua registered: BY_jsLoginSuccess / add / echoTable / noReturn</p>
<div id="log"></div>
<script>
function show(line) {
  document.getElementById('log').textContent += line + "\n";
  console.log(line);
}

// C++ -> JS 的入口（Lua 用 web:callJS 调它）
window.onGameEvent = function (msg) {
  show('GOT_FROM_LUA ' + JSON.stringify(msg));
  return { ok: true, echo: msg, handledBy: 'js' };
};

// 给点路径调用准备一个嵌套对象：callJS("myApp.ui.toast", "hi")
window.myApp = {
  ui: {
    toast: function (msg) {
      show('TOAST ' + msg);
      return 'toast:' + msg;
    }
  }
};

function runTests() {
  show('NATIVE_READY ' + (typeof window.native) +
       ' has(BY_jsLoginSuccess)=' + window.native.has('BY_jsLoginSuccess') +
       ' names=' + window.native.names().join(','));

  // 1) 全局函数直接调用（注册后自动挂到 window 上）
  show('GLOBAL_TYPE=' + (typeof window.BY_jsLoginSuccess));
  BY_jsLoginSuccess(JSON.stringify({ token: 't1', from: 'global' }));

  // 2) Promise 方式（能拿到 Lua 的返回值）
  native.call('BY_jsLoginSuccess', [JSON.stringify({ token: 't2', from: 'promise' })])
        .then(function (r) { show('LOGIN_RESULT=' + r); });

  // 3) 多个参数 + 数字
  native.call('add', [2, 3]).then(function (r) { show('ADD_RESULT=' + r); });
  if (typeof add === 'function') { add(10, 20); }

  // 4) 对象往返
  native.call('echoTable', [{ a: 1, b: 'x' }]).then(function (r) { show('ECHO_RESULT=' + JSON.stringify(r)); });

  // 5) 无返回值
  native.call('noReturn', []).then(function (r) { show('NO_RETURN=' + String(r)); });

  // 6) 未注册函数 -> reject
  native.call('missingFn', []).then(function (r) { show('UNEXPECTED'); },
                                   function (e) { show('EXPECTED_ERROR=' + e.message); });
}

// native.ready 在浏览器进程把「注册函数名列表」下发后 resolve
(function () {
  function boot() {
    if (!window.native) { setTimeout(boot, 30); return; }
    window.native.ready.then(runTests);
  }
  window.addEventListener('load', boot);
})();
</script>
</body></html>
]]

web:loadString(html, "https://local.demo/")

-- ---------------------------------------------------------------------------
-- 事件 & C++ -> JS 调用
-- ---------------------------------------------------------------------------

web:addEventListener("loadstart", function(sender, url) log("loadstart " .. url) end)
web:addEventListener("loadend", function(sender, url) log("loadend " .. url) end)
web:addEventListener("console", function(sender, msg) log("console " .. msg) end)
web:addEventListener("bridgeready", function() log("bridgeready (window.native injected)") end)
web:addEventListener("closed", function() log("closed") end)

local elapsed = 0
local called = false
local closed = false
local finished = false
local tickHandler = nil

local function tick(dt)
    elapsed = elapsed + dt

    -- 等页面把测试跑完，再演示 C++ -> JS（拿返回值）
    if not called and elapsed > 4.0 and web:isBridgeReady() then
        called = true
        log("Lua->JS callJS(onGameEvent, {...})")

        web:callJS("onGameEvent", { event = "levelUp", level = 3, name = "ue4-game" },
            function(ok, value, err)
                if ok then
                    log(string.format("Lua<-JS ok=%s handledBy=%s echoEvent=%s echoLevel=%s",
                        tostring(ok),
                        tostring(value and value.handledBy),
                        tostring(value and value.echo and value.echo.event),
                        tostring(value and value.echo and value.echo.level)))
                else
                    log("Lua<-JS failed: " .. tostring(err))
                end
            end)

        web:callJS("notExistingFunction", nil, function(ok, value, err)
            log(string.format("callJS missing -> ok=%s err=%s", tostring(ok), tostring(err)))
        end)

        -- 点路径：console.log / JSON.stringify / 嵌套对象方法
        web:callJS("console.log", "hello from lua")
        web:callJS("JSON.stringify", { a = 1, b = "x" }, function(ok, value, err)
            log(string.format("callJS JSON.stringify -> ok=%s value=%s err=%s",
                tostring(ok), tostring(value), tostring(err)))
        end)
        web:callJS("myApp.ui.toast", "hi", function(ok, value, err)
            log(string.format("callJS myApp.ui.toast -> ok=%s value=%s err=%s",
                tostring(ok), tostring(value), tostring(err)))
        end)
        web:callJS("Math.max", { 3, 9 }, function(ok, value, err)
            log(string.format("callJS Math.max(3,9) -> ok=%s value=%s", tostring(ok), tostring(value)))
        end)
        web:callJS("no.such.path", nil, function(ok, value, err)
            log(string.format("callJS no.such.path -> ok=%s err=%s", tostring(ok), tostring(err)))
        end)
    end

    if not closed and elapsed > 9.0 then
        closed = true
        log("closing")
        web:close()
    end

    if closed and elapsed > 12.0 and not finished then
        finished = true
        log("done")
        director:getScheduler():unscheduleScriptFunc(tickHandler)
    end
end

tickHandler = director:getScheduler():scheduleScriptFunc(tick, 0, false)
director:runWithScene(scene)
