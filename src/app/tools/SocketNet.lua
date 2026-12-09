local scheduler = require("app.tools.Scheduler")

local SOCKET_RECONNECT_TIME = 5

-- netplugin unified facade:
--   TCP: native TCP / Web WebSocket (cc.NetClient)
--   UDP: native UDP (cc.NetUdp) / Web NetClient over assistserver WS (8898)
local SocketNet = class("SocketNet")

SocketNet.EVENT_DATA                = "SOCKET_DATA"            -- TCP
SocketNet.EVENT_UDP_DATA            = "SOCKET_UDP_DATA"        -- UDP
SocketNet.EVENT_CLOSE               = "SOCKET_CLOSE"
SocketNet.EVENT_CLOSED              = "SOCKET_CLOSED"
SocketNet.EVENT_CONNECTED           = "SOCKET_CONNECTED"       -- TCP
SocketNet.EVENT_UDP_CONNECTED       = "SOCKET_UDP_CONNECTED"   -- UDP
SocketNet.EVENT_CONNECT_FAILURE     = "SOCKET_CONNECT_FAILURE"
SocketNet.EVENT_UDP_CONNECT_FAILURE = "SOCKET_UDP_CONNECT_FAILURE"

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

function SocketNet:ctor(host, port, retryConnectWhenFailure)
    self.eventProtocol = nil
    self.name = "SocketNet"

    -- TCP
    self.host = host
    self.port = port
    self.client = nil
    self.isRetryConnect = retryConnectWhenFailure
    self.isConnected = false
    self.reconnectScheduler = nil

    -- UDP
    self.udpHost = nil
    self.udpPort = nil
    self.udpClient = nil
    self.udpConnected = false
    self.isRetryConnectUdp = false
    self.udpReconnectScheduler = nil
end

function SocketNet:setEventProtocol(eventProtocol)
    self.eventProtocol = eventProtocol
    return self
end

function SocketNet:setName(name)
    self.name = name
    return self
end

function SocketNet:setTickTime(time) return self end
function SocketNet:setReconnTime(time) return self end
function SocketNet:setConnFailTime(time) return self end

--------------------------------------------------------------------
-- TCP
--------------------------------------------------------------------

function SocketNet:connectTcp(host, port, retryConnectWhenFailure)
    if host then self.host = host end
    if port then self.port = port end
    if retryConnectWhenFailure ~= nil then
        self.isRetryConnect = retryConnectWhenFailure
    end

    self:_cancelReconnect()
    self:_closeClient()

    local connectPort = resolvePort(self.port)
    printInfo("[%s] connect tcp %s:%s (netplugin)", self.name, tostring(self.host), tostring(connectPort))

    local client = cc.NetClient.create(self.host, connectPort)
    if not client then
        self:_onConnectFailure()
        return
    end

    self.client = client
    client:setCallback(function(event)
        if event.name == "connect" then
            self.isConnected = true
            if self.eventProtocol then
                self.eventProtocol:dispatchEvent({
                    name = SocketNet.EVENT_CONNECTED,
                    channel = "tcp",
                })
            end
        elseif event.name == "data" then
            local data = event.data or ""
            local frame = frameLength(#data) .. data
            if self.eventProtocol then
                self.eventProtocol:dispatchEvent({
                    name = SocketNet.EVENT_DATA,
                    channel = "tcp",
                    data = frame,
                    partial = nil,
                    body = frame,
                })
            end
        elseif event.name == "error" then
            self.isConnected = false
            if self.eventProtocol then
                self.eventProtocol:dispatchEvent({
                    name = SocketNet.EVENT_CONNECT_FAILURE,
                    channel = "tcp",
                })
            end
            self:_scheduleReconnect()
        end
    end)

    client:connect()
end

-- legacy TCP alias
function SocketNet:connect(host, port, retryConnectWhenFailure)
    return self:connectTcp(host, port, retryConnectWhenFailure)
end

function SocketNet:sendTcp(frame)
    if not self.client or not self.isConnected then
        return false
    end

    local payload = frame
    local length = littleEndianLength(frame)
    if length and length == #frame - 4 then
        payload = string.sub(frame, 5)
    end

    self.client:send(0, payload, false)
    return true
end

-- legacy TCP alias
function SocketNet:send(frame)
    return self:sendTcp(frame)
end

function SocketNet:isTcpConnected()
    return self.isConnected
end

function SocketNet:reconnectTcp()
    return self:connectTcp(self.host, self.port, self.isRetryConnect)
end

function SocketNet:closeTcp()
    self.isRetryConnect = false
    self:_cancelReconnect()
    self:_closeClient()
    self.isConnected = false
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
    if self.eventProtocol then
        self.eventProtocol:dispatchEvent({
            name = SocketNet.EVENT_CONNECT_FAILURE,
            channel = "tcp",
        })
    end
    self:_scheduleReconnect()
end

function SocketNet:_scheduleReconnect()
    if not self.isRetryConnect or self.reconnectScheduler then
        return
    end
    printInfo("[%s] tcp reconnect after %d s", self.name, SOCKET_RECONNECT_TIME)
    self.reconnectScheduler = scheduler:performWithDelayGlobal(function()
        self.reconnectScheduler = nil
        if self.isRetryConnect then
            self:connectTcp()
        end
    end, SOCKET_RECONNECT_TIME)
end

--------------------------------------------------------------------
-- UDP
--------------------------------------------------------------------

local function resolveUdpPort(port)
    if not CC_WEB_MODE then
        return port
    end
    -- Web UDP uses the same WS/TCP port as the reliable channel.
    return resolvePort(port)
end

function SocketNet:connectUdp(host, port, retryConnectWhenFailure)
    if host then self.udpHost = host end
    if port then self.udpPort = port end
    self.isRetryConnectUdp = retryConnectWhenFailure and true or false

    self:_cancelUdpReconnect()
    self:_closeUdpClient()

    local connectPort = resolveUdpPort(self.udpPort)
    printInfo("[%s] connect udp %s:%s (netplugin)", self.name,
        tostring(self.udpHost), tostring(connectPort))

    local client
    if CC_WEB_MODE then
        -- Browser has no UDP: carry UDP payloads over the TCP-translated
        -- WebSocket; assistserver routes protocol_frame/protocol_ping to UDP.
        client = cc.NetClient.create(self.udpHost, connectPort)
    else
        if not cc.NetUdp then
            print("[SocketNet] cc.NetUdp is not available")
            self:_onUdpConnectFailure()
            return
        end
        client = cc.NetUdp.create(self.udpHost, connectPort)
    end

    if not client then
        self:_onUdpConnectFailure()
        return
    end

    self.udpClient = client
    client:setCallback(function(event)
        if event.name == "connect" then
            self.udpConnected = true
            if self.eventProtocol then
                self.eventProtocol:dispatchEvent({
                    name = SocketNet.EVENT_UDP_CONNECTED,
                    channel = "udp",
                })
            end
        elseif event.name == "data" then
            if self.eventProtocol then
                self.eventProtocol:dispatchEvent({
                    name = SocketNet.EVENT_UDP_DATA,
                    channel = "udp",
                    data = event.data or "",
                })
            end
        elseif event.name == "error" then
            self.udpConnected = false
            if self.eventProtocol then
                self.eventProtocol:dispatchEvent({
                    name = SocketNet.EVENT_UDP_CONNECT_FAILURE,
                    channel = "udp",
                })
            end
            self:_scheduleUdpReconnect()
        end
    end)

    client:connect()
end

function SocketNet:sendUdp(data)
    if not self.udpClient or not self.udpConnected then
        return false
    end

    -- Native cc.NetUdp sends one raw datagram.
    -- Web cc.NetClient adds the 4-byte length prefix on TCP/WS.
    self.udpClient:send(0, data, false)
    return true
end

function SocketNet:isUdpConnected()
    return self.udpConnected
end

function SocketNet:reconnectUdp()
    return self:connectUdp(self.udpHost, self.udpPort, self.isRetryConnectUdp)
end

function SocketNet:closeUdp()
    self.isRetryConnectUdp = false
    self:_cancelUdpReconnect()
    self:_closeUdpClient()
    self.udpConnected = false
end

function SocketNet:_closeUdpClient()
    local client = self.udpClient
    self.udpClient = nil
    if client then
        client:close()
    end
end

function SocketNet:_cancelUdpReconnect()
    if self.udpReconnectScheduler then
        scheduler:unscheduleGlobal(self.udpReconnectScheduler)
        self.udpReconnectScheduler = nil
    end
end

function SocketNet:_onUdpConnectFailure()
    self.udpConnected = false
    if self.eventProtocol then
        self.eventProtocol:dispatchEvent({
            name = SocketNet.EVENT_UDP_CONNECT_FAILURE,
            channel = "udp",
        })
    end
    self:_scheduleUdpReconnect()
end

function SocketNet:_scheduleUdpReconnect()
    if not self.isRetryConnectUdp or self.udpReconnectScheduler then
        return
    end
    printInfo("[%s] udp reconnect after %d s", self.name, SOCKET_RECONNECT_TIME)
    self.udpReconnectScheduler = scheduler:performWithDelayGlobal(function()
        self.udpReconnectScheduler = nil
        if self.isRetryConnectUdp then
            self:connectUdp()
        end
    end, SOCKET_RECONNECT_TIME)
end

--------------------------------------------------------------------
-- lifecycle
--------------------------------------------------------------------

function SocketNet:close()
    self:closeTcp()
    self:closeUdp()
    if self.eventProtocol then
        self.eventProtocol:dispatchEvent({ name = SocketNet.EVENT_CLOSE })
    end
end

function SocketNet:disconnect()
    self:closeTcp()
    self:closeUdp()
    if self.eventProtocol then
        self.eventProtocol:dispatchEvent({ name = SocketNet.EVENT_CLOSED })
    end
end

function SocketNet:isClosed()
    return self.client == nil and self.udpClient == nil
end

return SocketNet
