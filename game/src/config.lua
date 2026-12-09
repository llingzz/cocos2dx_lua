
-- 0 - disable debug info, 1 - less debug info, 2 - verbose debug info
DEBUG = 1

-- use framework, will disable all deprecated API, false - use legacy API
CC_USE_FRAMEWORK = true

-- show FPS on screen
CC_SHOW_FPS = true

-- disable create unexpected global variable
CC_DISABLE_GLOBAL = true

-- self:getPhysicsWorld():setDebugDrawMask(cc.PhysicsWorld.DEBUGDRAW_ALL)
CC_SHOW_PHYSIC_MASK = false

-- use fairygui lib
CC_SHOW_FAIRYUI_SYSTEM = false

-- web mode
CC_WEB_MODE = false
local ok, platform = pcall(function()
    return cc.Application:getInstance():getTargetPlatform()
end)
local PLATFORM_OS_EMSCRIPTEN = cc.PLATFORM_OS_EMSCRIPTEN or 8
if ok and platform == PLATFORM_OS_EMSCRIPTEN then
    CC_WEB_MODE = true
end
CC_WS_TCP_URL = "ws://127.0.0.1:8898"

-- for module display
CC_DESIGN_RESOLUTION = {
    width = 1280,
    height = 720,
    autoscale = "FIXED_HEIGHT",
    callback = function(framesize)
        local ratio = framesize.width / framesize.height
        if ratio <= 1.34 then
            -- iPad 768*1024(1536*2048) is 4:3 screen
            return {autoscale = "FIXED_WIDTH"}
        end
    end
}
