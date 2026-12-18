local scheduler = require("app.tools.Scheduler")

local SOCKET_RECONNECT_TIME = 5

-- 一个 SocketNet 只对应一个连接：
--   SocketNet:create("tcp") / SocketNet:create("udp")
--
-- 原生：
--   tcp -> cc.NetClient
--   udp -> cc.NetUdp
-- Web：
--   tcp/udp 都走 cc.NetClient（Emscripten SOCKFS -> WebSocket）
local SocketNet = class("SocketNet")

SocketNet.TCP = "tcp"
SocketNet.UDP = "udp"

SocketNet.EVENT_DATA            = "SOCKET_DATA"
SocketNet.EVENT_CONNECTED       = "SOCKET_CONNECTED"
SocketNet.EVENT_CONNECT_FAILURE = "SOCKET_CONNECT_FAILURE"
SocketNet.EVENT_CLOSE           = "SOCKET_CLOSE"
SocketNet.EVENT_CLOSED          = "SOCKET_CLOSED"

function SocketNet.getTime()
    if cc.getTime then
        return cc.getTime()
    end
    return os.clock()
end

local function littleEndianLength(data)
    local b1, b2, b3, b4 = string.byte(data, 1, 4)
    if not b1 then
        return nil
    end
    return b1 + b2 * 256 + b3 * 65536 + b4 * 16777216
end

local function frameLength(length)
    return string.char(
        length % 256,
        math.floor(length / 256) % 256,
        math.floor(length / 65536) % 256,
        math.floor(length / 16777216) % 256
    )
end

local function resolvePort(port)
    if not CC_WEB_MODE then
        return port
    end
    local url = cc.exports.CC_WS_TCP_URL
    if url then
        local configured = string.match(url, ":(%d+)")
        if configured then
            return tonumber(configured)
        end
    end
    return 8898
end

local function normalizeKind(kind)
    if kind == SocketNet.UDP or kind == false then
        return SocketNet.UDP
    end
    return SocketNet.TCP
end

function SocketNet:ctor(kind)
    self.kind = normalizeKind(kind)
    self.name = self.kind == SocketNet.UDP and "SocketNet(udp)" or "SocketNet(tcp)"

    self.host = nil
    self.port = nil
    self.client = nil
    self.isConnected = false
    self.isRetryConnect = false

    self.reconnectScheduler = nil
    self.onData = nil
    self.onEvent = nil
end

function SocketNet:setName(name)
    self.name = name
    return self
end

-- 收包回调：tcp 收到完整帧（4 字节长度 + data_head）；udp 收到完整 data_head
function SocketNet:setCallback(callback)
    self.onData = callback
    return self
end

-- 连接/错误/关闭回调
function SocketNet:setEventCallback(callback)
    self.onEvent = callback
    return self
end

function SocketNet:getKind()
    return self.kind
end

function SocketNet:isTcp()
    return self.kind == SocketNet.TCP
end

function SocketNet:isUdp()
    return self.kind == SocketNet.UDP
end

function SocketNet:connect(host, port, retryConnectWhenFailure)
    if host then self.host = host end
    if port then self.port = port end
    if retryConnectWhenFailure ~= nil then
        self.isRetryConnect = retryConnectWhenFailure
    end

    self:_cancelReconnect()
    self:_closeClient()

    local connectPort = resolvePort(self.port)
    printInfo("[%s] connect %s:%s", self.name, tostring(self.host), tostring(connectPort))

    local client
    if self.kind == SocketNet.UDP and not CC_WEB_MODE then
        if not cc.NetUdp then
            print("[SocketNet] cc.NetUdp is not available")
            self:_onConnectFailure()
            return
        end
        client = cc.NetUdp.create(self.host, connectPort)
    else
        client = cc.NetClient.create(self.host, connectPort)
    end

    if not client then
        self:_onConnectFailure()
        return
    end

    self.client = client
    client:setCallback(function(event)
        if event.name == "connect" then
            self.isConnected = true
            self:_dispatch(SocketNet.EVENT_CONNECTED)
        elseif event.name == "data" then
            local data = event.data or ""
            if self.kind == SocketNet.TCP then
                data = frameLength(#data) .. data
            end
            if self.onData then
                self.onData(data)
            end
        elseif event.name == "error" then
            self.isConnected = false
            self:_dispatch(SocketNet.EVENT_CONNECT_FAILURE, event.graceful)
            self:_scheduleReconnect()
        end
    end)

    client:connect()
end

function SocketNet:send(data)
    if not self.client or not self.isConnected then
        return false
    end

    local payload = data
    if self.kind == SocketNet.TCP then
        local length = littleEndianLength(data)
        if length and length == #data - 4 then
            payload = string.sub(data, 5)
        end
    end

    self.client:send(0, payload, false)
    return true
end

function SocketNet:close()
    self.isRetryConnect = false
    self:_cancelReconnect()
    self:_closeClient()
    self.isConnected = false
    self:_dispatch(SocketNet.EVENT_CLOSE)
end

function SocketNet:disconnect()
    self.isRetryConnect = false
    self:_cancelReconnect()
    self:_closeClient()
    self.isConnected = false
    self:_dispatch(SocketNet.EVENT_CLOSED)
end

function SocketNet:isClosed()
    return self.client == nil
end

function SocketNet:_dispatch(name, graceful)
    if not self.onEvent then
        return
    end
    self.onEvent({
        name = name,
        kind = self.kind,
        channel = self.kind,
        graceful = graceful,
    })
end

function SocketNet:_closeClient()
    local client = self.client
    self.client = nil
    if client then
        client:close()
    end
end

function SocketNet:_cancelReconnect()
    if self.reconnectScheduler then
        scheduler:unscheduleGlobal(self.reconnectScheduler)
        self.reconnectScheduler = nil
    end
end

function SocketNet:_onConnectFailure()
    self.isConnected = false
    self:_dispatch(SocketNet.EVENT_CONNECT_FAILURE)
    self:_scheduleReconnect()
end

function SocketNet:_scheduleReconnect()
    if not self.isRetryConnect or self.reconnectScheduler then
        return
    end
    printInfo("[%s] reconnect after %d s", self.name, SOCKET_RECONNECT_TIME)
    self.reconnectScheduler = scheduler:performWithDelayGlobal(function()
        self.reconnectScheduler = nil
        if self.isRetryConnect then
            self:connect()
        end
    end, SOCKET_RECONNECT_TIME)
end

return SocketNet
