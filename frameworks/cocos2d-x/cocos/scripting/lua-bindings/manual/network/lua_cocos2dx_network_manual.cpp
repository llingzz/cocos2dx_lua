/****************************************************************************
 Copyright (c) 2013-2016 Chukong Technologies Inc.
 Copyright (c) 2017-2018 Xiamen Yaji Software Co., Ltd.
 
 http://www.cocos2d-x.org
 
 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:
 
 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.
 
 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
 ****************************************************************************/
#include "scripting/lua-bindings/manual/network/lua_cocos2dx_network_manual.h"
extern "C" {
// Do not register luasocket on the web: browsers have no native TCP/UDP and LuaSocket's
// blocking connect would freeze the page. Use a JS bridge / WebSocket implementation instead.
#if (CC_TARGET_PLATFORM == CC_PLATFORM_IOS || CC_TARGET_PLATFORM == CC_PLATFORM_ANDROID || CC_TARGET_PLATFORM == CC_PLATFORM_WIN32 || CC_TARGET_PLATFORM == CC_PLATFORM_MAC)
#include "scripting/lua-bindings/manual/network/lua_extensions.h"
#endif
}
#if (CC_TARGET_PLATFORM == CC_PLATFORM_IOS || CC_TARGET_PLATFORM == CC_PLATFORM_ANDROID || CC_TARGET_PLATFORM == CC_PLATFORM_WIN32 || CC_TARGET_PLATFORM == CC_PLATFORM_MAC || CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN)
#include "scripting/lua-bindings/manual/network/Lua_web_socket.h"
#endif

#include "scripting/lua-bindings/manual/network/lua_xml_http_request.h"
#include "scripting/lua-bindings/manual/network/lua_downloader.h"
#include "scripting/lua-bindings/manual/CCLuaEngine.h"
#include "base/ccUtils.h"

// cc.getTime(): seconds since the Epoch with sub-millisecond precision.
// The web build has no luasocket, so scripts must not rely on socket.gettime() there.
static int lua_cocos2dx_get_time(lua_State* tolua_S)
{
    lua_pushnumber(tolua_S, cocos2d::utils::gettime());
    return 1;
}


int register_network_module(lua_State* L)
{
    lua_getglobal(L, "_G");
    if (lua_istable(L,-1))//stack:...,_G,
    {
#if (CC_TARGET_PLATFORM == CC_PLATFORM_IOS || CC_TARGET_PLATFORM == CC_PLATFORM_ANDROID || CC_TARGET_PLATFORM == CC_PLATFORM_WIN32 || CC_TARGET_PLATFORM == CC_PLATFORM_MAC)
        luaopen_lua_extensions(L);
#endif
        
#if (CC_TARGET_PLATFORM == CC_PLATFORM_IOS || CC_TARGET_PLATFORM == CC_PLATFORM_ANDROID || CC_TARGET_PLATFORM == CC_PLATFORM_WIN32 || CC_TARGET_PLATFORM == CC_PLATFORM_MAC || CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN)
        tolua_web_socket_open(L);
        register_web_socket_manual(L);
#endif
        
        register_xml_http_request(L);
        register_downloader(L);

        // cc.getTime(): engine-side wall clock, available on every platform (incl. web)
        lua_getglobal(L, "cc");
        if (lua_istable(L, -1))
        {
            lua_pushcfunction(L, lua_cocos2dx_get_time);
            lua_setfield(L, -2, "getTime");
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    
    return 1;
}
