--[[
    SocketWS —— Web(wasm) 端的网络传输层，用引擎 C++ WebSocket 替换原生 SocketTCP / SocketUDP

    引擎侧：
      * cc.WebSocket 由 cocos2d::network::WebSocket 暴露（tolua 绑定）
      * PC / 移动端：WebSocket.cpp（libwebsockets）
      * Web(Emscripten)：WebSocket-emscripten.cpp（浏览器 WebSocket，链接 -lwebsocket.js）

    本文件只做 Lua 侧封装，保持与 app/tools/SocketTCP.lua、app/tools/SocketUDP.lua
    完全一致的接口和事件名，业务层（SceneMain 等）无需改代码：

        local tcp = SocketTCP:create()
        tcp:setEventProtocol(eventProtocol)
        tcp:connect(host, port, true)
        tcp:send(data)          -- 二进制帧
        tcp:disconnect() / tcp:close()

        local udp = SocketUDP:create(host, port, eventProtocol)
        udp:send(data)
        udp:close()

    协议层保持不变：SocketTCP 通道仍是「4 字节长度头 + protobuf 二进制帧」的字节流，
    这里把每个 WebSocket 二进制帧追加到接收缓冲即可；UDP 通道一个 WebSocket 二进制帧
    对应原来一个 UDP 包。

    服务器地址在 config.lua：CC_WS_TCP_URL / CC_WS_UDP_URL
]]

local scheduler = require("app.tools.Scheduler")

local SOCKET_RECONNECT_TIME = 5

local SocketWSBase = class("SocketWSBase")

-- cc.WebSocket 的 registerScriptHandler 类型下标
-- （C++ 侧 ScriptHandlerMgr::HandlerType 的 WEBSOCKET_OPEN + n）
local WS_HANDLER_OPEN    = 0
local WS_HANDLER_MESSAGE = 1
local WS_HANDLER_CLOSE   = 2
local WS_HANDLER_ERROR   = 3

--- 精确到秒的当前时间（替代 socket.gettime()，Web 端没有 luasocket）
function SocketWSBase.getTime()
    if cc.getTime then
        return cc.getTime()
    end
    return os.clock()
end

local function dispatchEvent(self, name, payload)
    if not self.eventProtocol or not name then
        return
    end
    payload = payload or {}
    payload.name = name
    self.eventProtocol:dispatchEvent(payload)
end

--- 兜底：把 cc.WebSocket 以字节数组形式给出的数据转成 Lua string
local function byteArrayToString(t)
    local parts = {}
    local chunk = {}
    local n = 0
    for i = 1, #t do
        n = n + 1
        chunk[n] = string.char(t[i])
        if n >= 512 then
            parts[#parts + 1] = table.concat(chunk)
            chunk = {}
            n = 0
        end
    end
    if n > 0 then
        parts[#parts + 1] = table.concat(chunk)
    end
    return table.concat(parts)
end

function SocketWSBase:ctor(host, port, retryConnect, channel)
    self.host = host
    self.port = port
    self.channel = channel or "tcp"
    self.isRetryConnect = retryConnect
    self.isConnected = false
    self.isClosedByUser = false
    self.eventProtocol = nil
    self.ws = nil
    self.url = nil
    self.reconnectScheduler = nil
    self.name = (self.channel == "udp") and "SocketWS(UDP)" or "SocketWS(TCP)"
end

function SocketWSBase:setEventProtocol(__eventProtocol)
    self.eventProtocol = __eventProtocol
    return self
end

function SocketWSBase:setName(__name)
    self.name = __name
    return self
end

--- 兼容 SocketTCP 的 setTickTime / setReconnTime / setConnFailTime（WS 由浏览器管理心跳）
function SocketWSBase:setTickTime(__time) return self end
function SocketWSBase:setReconnTime(__time) return self end
function SocketWSBase:setConnFailTime(__time) return self end

--- 连接地址：优先用显式设置的 url，其次 config.lua 里的 WS 地址，最后按 host:port 拼
function SocketWSBase:getUrl()
    if self.url and #self.url > 0 then
        return self.url
    end
    local configured = (self.channel == "udp") and cc.exports.CC_WS_UDP_URL or cc.exports.CC_WS_TCP_URL
    if configured and #configured > 0 then
        return configured
    end
    local defaultPort = (self.channel == "udp") and 8889 or 8888
    return string.format("ws://%s:%d", self.host or "127.0.0.1", self.port or defaultPort)
end

function SocketWSBase:connect(__host, __port, __retryConnectWhenFailure)
    if __host then self.host = __host end
    if __port then self.port = __port end
    if __retryConnectWhenFailure ~= nil then self.isRetryConnect = __retryConnectWhenFailure end
    self.isClosedByUser = false
    self:_open()
end

function SocketWSBase:_open()
    self:_closeSocket(false)

    if self.reconnectScheduler then
        scheduler:unscheduleGlobal(self.reconnectScheduler)
        self.reconnectScheduler = nil
    end

    local url = self:getUrl()
    printInfo("[%s] connect %s", self.name, url)

    local ws = cc.WebSocket:create(url)
    if not ws then
        dispatchEvent(self, self.EVENT_CONNECT_FAILURE)
        self:_scheduleReconnect()
        return
    end

    self.ws = ws
    -- 二进制帧直接交给 Lua string，避免逐字节 table 的开销
    ws:setBinaryAsString(true)
    ws:registerScriptHandler(handler(self, self._onOpen), WS_HANDLER_OPEN)
    ws:registerScriptHandler(handler(self, self._onMessage), WS_HANDLER_MESSAGE)
    ws:registerScriptHandler(handler(self, self._onClose), WS_HANDLER_CLOSE)
    ws:registerScriptHandler(handler(self, self._onError), WS_HANDLER_ERROR)
end

function SocketWSBase:_onOpen()
    self.isConnected = true
    dispatchEvent(self, self.EVENT_CONNECTED)
end

function SocketWSBase:_onMessage(data)
    if type(data) == "table" then
        data = byteArrayToString(data)
    end
    if not data or #data == 0 then
        return
    end
    dispatchEvent(self, self.EVENT_DATA, { data = data, partial = data, body = data })
end

function SocketWSBase:_onClose()
    local wasConnected = self.isConnected
    self.isConnected = false
    self.ws = nil
    dispatchEvent(self, self.EVENT_CLOSED)
    if wasConnected then
        printInfo("[%s] connection closed", self.name)
    end
    self:_scheduleReconnect()
end

function SocketWSBase:_onError()
    self.isConnected = false
    dispatchEvent(self, self.EVENT_CONNECT_FAILURE)
    self:_scheduleReconnect()
end

function SocketWSBase:_scheduleReconnect()
    if self.isClosedByUser or not self.isRetryConnect then
        return
    end
    if self.reconnectScheduler then
        return
    end
    printInfo("[%s] reconnect after %d s", self.name, SOCKET_RECONNECT_TIME)
    self.reconnectScheduler = scheduler:performWithDelayGlobal(function()
        self.reconnectScheduler = nil
        if self.isClosedByUser then
            return
        end
        self:_open()
    end, SOCKET_RECONNECT_TIME)
end

function SocketWSBase:send(__data)
    if not self.ws or not self.isConnected then
        return false
    end
    self.ws:sendBinary(__data)
    return true
end

function SocketWSBase:_closeSocket(notify)
    local ws = self.ws
    self.ws = nil
    self.isConnected = false
    if ws then
        -- close 会触发 onClose（异步），这里不再重复派发事件
        pcall(function() ws:close() end)
    end
    if notify then
        dispatchEvent(self, self.EVENT_CLOSE)
    end
end

function SocketWSBase:close()
    self.isClosedByUser = true
    if self.reconnectScheduler then
        scheduler:unscheduleGlobal(self.reconnectScheduler)
        self.reconnectScheduler = nil
    end
    self:_closeSocket(true)
end

--- 主动断开：不再自动重连（与 SocketTCP:disconnect 语义一致）
function SocketWSBase:disconnect()
    self.isRetryConnect = false
    self:close()
end

-------------------------------------------------------------------------------
-- SocketTCP（WebSocket 版本）
-------------------------------------------------------------------------------
local SocketTCP = class("SocketWS.TCP", SocketWSBase)

SocketTCP.EVENT_DATA            = "SOCKET_TCP_DATA"
SocketTCP.EVENT_CLOSE           = "SOCKET_TCP_CLOSE"
SocketTCP.EVENT_CLOSED          = "SOCKET_TCP_CLOSED"
SocketTCP.EVENT_CONNECTED       = "SOCKET_TCP_CONNECTED"
SocketTCP.EVENT_CONNECT_FAILURE = "SOCKET_TCP_CONNECT_FAILURE"

function SocketTCP:ctor(host, port, retryConnect)
    SocketWSBase.ctor(self, host, port, retryConnect, "tcp")
end

-------------------------------------------------------------------------------
-- SocketUDP（WebSocket 版本）：一个 WS 二进制帧对应原来的一个 UDP 包
-------------------------------------------------------------------------------
local SocketUDP = class("SocketWS.UDP", SocketWSBase)

SocketUDP.EVENT_DATA            = "SOCKET_UDP_DATA"
SocketUDP.EVENT_CLOSED          = "SOCKET_UDP_CLOSED"
SocketUDP.EVENT_CONNECTED       = "SOCKET_UDP_CONNECTED"
SocketUDP.EVENT_CONNECT_FAILURE = "SOCKET_UDP_CONNECT_FAILURE"

function SocketUDP:ctor(host, port, eventProtocol)
    SocketWSBase.ctor(self, host, port, true, "udp")
    self.eventProtocol = eventProtocol
    self:connect(host, port)
end

return {
    SocketTCP = SocketTCP,
    SocketUDP = SocketUDP,
    getTime   = SocketWSBase.getTime,
}
