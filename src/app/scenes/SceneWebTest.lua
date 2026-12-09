local SceneWebTest = class("SceneWebTest", function()
    local scene = display.newScene("SceneWebTest")
    scene:enableNodeEvents()
    return scene
end)

local WEB_TEST_REQUEST = 990001
local WEB_TEST_RESPONSE = 990002
local ASSIST_WS_PORT = 8898

function SceneWebTest:ctor()
    self.client = nil
    self.sent = false
end

function SceneWebTest:onEnter()
    print("[SceneWebTest] enter, connect assistserver ws://127.0.0.1:" .. ASSIST_WS_PORT)
    self.client = cc.NetClient.create("127.0.0.1", ASSIST_WS_PORT)
    if not self.client then
        print("[SceneWebTest] create NetClient failed")
        return
    end
    self.client:setCallback(function(event)
        if event.name == "connect" then
            print("[SceneWebTest] connected")
        elseif event.name == "data" then
            local dataHead = protobuf.decode("pb_common.data_head", event.data)
            print("[SceneWebTest] recv protocol=" .. tostring(dataHead.protocol_code) .. " data_len=" .. tostring(dataHead.data_len) .. " body=" .. tostring(dataHead.data_str))
            if dataHead.protocol_code == WEB_TEST_RESPONSE then
                print("[SceneWebTest] PASS: assistserver round-trip ok")
            else
                print("[SceneWebTest] unexpected response protocol=" .. tostring(dataHead.protocol_code))
            end
        elseif event.name == "error" then
            print("[SceneWebTest] error graceful=" .. tostring(event.graceful))
        end
    end)
    self.client:connect()
    self.timer = Scheduler:scheduleGlobal(function()
        if not self.client then return end
        local body = "hello-web-" .. tostring(os.time())
        local dataHead = protobuf.encode("pb_common.data_head", {
            protocol_code = WEB_TEST_REQUEST,
            data_len = string.len(body),
            data_str = body,
        })
        local session = self.client:send(WEB_TEST_REQUEST, dataHead, false)
        print("[SceneWebTest] send protocol=" .. tostring(WEB_TEST_REQUEST) .. " session=" .. tostring(session) .. " body=" .. body)
    end,5)
end

function SceneWebTest:onExit()
    if self.timer then
        Scheduler:unscheduleGlobal(self.timer)
        self.timer = nil
    end
    if self.client then
        self.client:close()
        self.client = nil
    end
end

return SceneWebTest
