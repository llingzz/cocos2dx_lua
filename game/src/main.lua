-- Native: FileUtils search path "game" makes "src/..." resolve to game/src.
-- Web: CMake preloads game/src at /src, so "src/..." still works.
package.path = package.path .. ";src/?.lua;game/src/?.lua"
require "config"

-- Web 端把 print 重定向到浏览器 console.log（cc.webLog 由 netplugin 在 Emscripten 下注册）
if CC_WEB_MODE and cc.webLog then
    print = function(...)
        local count = select('#', ...)
        local parts = {}
        for i = 1, count do
            parts[i] = tostring((select(i, ...)))
        end
        cc.webLog(table.concat(parts, "\t"))
    end
end

-- Screen stats (FPS / GL verts / GL calls). Must be enabled on every platform, otherwise
-- the numbers shown in the corner are not refreshed at all.
cc.Director:getInstance():setDisplayStats(CC_SHOW_FPS)

local breakSocketHandle,debugXpCall
-- LuaDebug 依赖原生 TCP(7003)，Web 端不加载
if DEBUG > 0 and not CC_WEB_MODE then
    breakSocketHandle,debugXpCall = require("LuaDebug")("LocalHost", 7003)
    print(breakSocketHandle, debugXpCall)
    cc.Director:getInstance():getScheduler():scheduleScriptFunc(breakSocketHandle, 0.3, false)
end

require "cocos.init"
cc.FileUtils:getInstance():setPopupNotify(false)
cc.exports.FPS = 60.0
cc.exports.LOGIC_FPS = 15
cc.exports.ENTITY_MOVE_SPEED = 15
cc.exports.ENTITY_ROTATE_SPEED = 10
cc.exports.BULLET_MOVE_SPEED = 40
cc.exports.ENTITY_RADIUS = 15
cc.exports.BULLET_RADIUS = 2.5
cc.exports.BULLET_INIT_OFFSET = 15
cc.exports.NUMBER_SCALE = 10000
cc.exports.MAX_PREDICT_FRAME_COUNT = 8
cc.exports.FIRE_BULLET_FRAME_INTERVAL = 5
cc.exports.STATE_VERIFY_FRAME_INTERVAL = 30
cc.exports.ENTITY_ORIGIN_POS = cc.p(400,400)
cc.exports.OrderedTable = require "app.tools.OrderedTable"
cc.exports.HLog = require "app.tools.Log"
cc.exports.StateMachine = require "app.tools.StateMachine"
cc.exports.EventProtocol = require "app.tools.EventProtocol"
cc.exports.SocketNet = require "app.tools.SocketNet"
cc.exports.START_TIME = SocketNet.getTime()
cc.exports.Scheduler = require "app.tools.Scheduler"
cc.exports.HelpTools = require "app.tools.HelpTools"
cc.exports.ResourceManager = require "app.tools.ResourceManager"
cc.exports.BulletRotationToSpeed = require "app.tools.BulletRotationToSpeed"
require "app.common.CommonDef"

cc.load('uiloader')
cc.load('lpack')
cc.load('pb')
local buffer = read_protobuf_file_c("src/app/pbfiles/pb_common.pb")
protobuf.register(buffer)

local function main()
    cc.Director:getInstance():setAnimationInterval(1/FPS)
    cc.FileUtils:getInstance():purgeCachedEntries()
    local list = cc.FileUtils:getInstance():getSearchPaths()
    local HandlerSceneMain = require("src.app.scenes.SceneMain")
    display.runScene(HandlerSceneMain.new())
end

local status, msg = xpcall(main, __G__TRACKBACK__)
if not status then
    print(msg)
end
