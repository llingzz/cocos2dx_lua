#include "lua_netplugin_binding.h"

#include "cocos2d.h"
#include "scripting/lua-bindings/manual/CCLuaEngine.h"
#include "scripting/lua-bindings/manual/CCLuaStack.h"

#include "netplugin.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include <cstdio>
#include <map>
#include <string>

USING_NS_CC;
using namespace cocos2d::plugin;

namespace
{

const char* const NET_CLIENT_META = "cc.NetClient";

struct LuaClient
{
    MCClientDelegate* client;
    int callbackRef;

    LuaClient() : client(nullptr), callbackRef(LUA_NOREF) {}
};

std::map<MCClientDelegate*, LuaClient*> s_clients;

LuaClient* checkClient(lua_State* L)
{
    return *static_cast<LuaClient**>(luaL_checkudata(L, 1, NET_CLIENT_META));
}

void unrefCallback(lua_State* L, LuaClient* lc)
{
    if (lc != nullptr && lc->callbackRef != LUA_NOREF)
    {
        luaL_unref(L, LUA_REGISTRYINDEX, lc->callbackRef);
        lc->callbackRef = LUA_NOREF;
    }
}

void pushRequest(lua_State* L, MCRequect* request)
{
    const char* name = "data";
    const int req = request != nullptr ? request->nRequest : 0;

    if (req == UR_SOCKET_CONNECT)
    {
        name = "connect";
    }
    else if (req == UR_SOCKET_ERROR || req == UR_SOCKET_GRACEFULLY_ERROR)
    {
        name = "error";
    }

    lua_newtable(L);
    lua_pushstring(L, name);
    lua_setfield(L, -2, "name");
    lua_pushinteger(L, req);
    lua_setfield(L, -2, "request");
    lua_pushinteger(L, request != nullptr ? request->nSessionId : 0);
    lua_setfield(L, -2, "session");
    lua_pushinteger(L, request != nullptr ? request->nMsgType : 0);
    lua_setfield(L, -2, "msgtype");
    lua_pushinteger(L, request != nullptr ? request->nMillSecondSpec : 0);
    lua_setfield(L, -2, "cost_ms");
    lua_pushboolean(L, req == UR_SOCKET_GRACEFULLY_ERROR ? 1 : 0);
    lua_setfield(L, -2, "graceful");

    if (request != nullptr && request->pDataPtr != nullptr && request->nDataLen > 0)
    {
        lua_pushlstring(L, request->pDataPtr, static_cast<size_t>(request->nDataLen));
    }
    else
    {
        lua_pushnil(L);
    }
    lua_setfield(L, -2, "data");
}

void dispatchEvent(LuaClient* lc, MCRequect* request)
{
    if (lc == nullptr || lc->callbackRef == LUA_NOREF)
    {
        return;
    }

    LuaEngine* engine = LuaEngine::getInstance();
    LuaStack* stack = engine != nullptr ? engine->getLuaStack() : nullptr;
    lua_State* L = stack != nullptr ? stack->getLuaState() : nullptr;
    if (L == nullptr)
    {
        return;
    }

    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, lc->callbackRef);
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, top);
        return;
    }

    pushRequest(L, request);

    if (lua_pcall(L, 1, 0, 0) != 0)
    {
        const char* message = lua_tostring(L, -1);
        CCLOG("[NetClient] lua callback failed: %s", message != nullptr ? message : "unknown error");
        lua_pop(L, 1);
    }

    lua_settop(L, top);
}

void onClientEvent(MCClientDelegate* client, MCRequect* request, void*)
{
    std::map<MCClientDelegate*, LuaClient*>::iterator it = s_clients.find(client);
    if (it == s_clients.end())
    {
        return;
    }

    dispatchEvent(it->second, request);
}

void closeClient(lua_State* L, LuaClient* lc)
{
    if (lc == nullptr || lc->client == nullptr)
    {
        return;
    }

    unrefCallback(L, lc);

    MCClientDelegate* client = lc->client;
    lc->client = nullptr;
    s_clients.erase(client);
    client->destroyAndRelease();
}

int lua_netclient_create(lua_State* L)
{
    // Accept both cc.NetClient.create(...) and cc.NetClient:create(...).
    const int index = lua_istable(L, 1) ? 2 : 1;

    const char* host = luaL_checkstring(L, index);

    std::string port;
    if (lua_isnumber(L, index + 1))
    {
        char buffer[16] = { 0 };
        snprintf(buffer, sizeof(buffer), "%d", static_cast<int>(lua_tointeger(L, index + 1)));
        port = buffer;
    }
    else
    {
        port = luaL_checkstring(L, index + 1);
    }

    NetClient* manager = NetClient::create();
    if (manager == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    MCClientDelegate* client = manager->createClient(host, port.c_str());
    if (client == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    LuaClient* lc = new LuaClient();
    lc->client = client;
    s_clients[client] = lc;

    MCClientDelegate::DataReceivedCallback callback = &onClientEvent;
    client->setCallback(callback, nullptr);

    LuaClient** userdata = static_cast<LuaClient**>(lua_newuserdata(L, sizeof(LuaClient*)));
    *userdata = lc;
    luaL_getmetatable(L, NET_CLIENT_META);
    lua_setmetatable(L, -2);
    return 1;
}

int lua_netudp_create(lua_State* L)
{
    const int index = lua_istable(L, 1) ? 2 : 1;
    const char* host = luaL_checkstring(L, index);

    std::string port;
    if (lua_isnumber(L, index + 1))
    {
        char buffer[16] = { 0 };
        snprintf(buffer, sizeof(buffer), "%d", static_cast<int>(lua_tointeger(L, index + 1)));
        port = buffer;
    }
    else
    {
        port = luaL_checkstring(L, index + 1);
    }

    MCClientDelegate* client = MCUdpClientFactory::createClient(host, port.c_str());
    if (client == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    LuaClient* lc = new LuaClient();
    lc->client = client;
    s_clients[client] = lc;

    MCClientDelegate::DataReceivedCallback callback = &onClientEvent;
    client->setCallback(callback, nullptr);

    LuaClient** userdata = static_cast<LuaClient**>(lua_newuserdata(L, sizeof(LuaClient*)));
    *userdata = lc;
    luaL_getmetatable(L, NET_CLIENT_META);
    lua_setmetatable(L, -2);
    return 1;
}
int lua_netclient_gc(lua_State* L)
{
    if (!lua_isuserdata(L, 1))
    {
        return 0;
    }

    LuaClient** userdata = static_cast<LuaClient**>(lua_touserdata(L, 1));
    if (userdata != nullptr && *userdata != nullptr)
    {
        closeClient(L, *userdata);
        delete *userdata;
        *userdata = nullptr;
    }
    return 0;
}

int lua_netclient_setCallback(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    if (lc->client == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    if (lua_isnil(L, 2))
    {
        unrefCallback(L, lc);
        lua_pushboolean(L, 1);
        return 1;
    }

    if (!lua_isfunction(L, 2))
    {
        return luaL_error(L, "cc.NetClient:setCallback expects a function or nil");
    }

    unrefCallback(L, lc);

    lua_pushvalue(L, 2);
    lc->callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_pushboolean(L, 1);
    return 1;
}

int lua_netclient_connect(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    if (lc->client == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    lc->client->connect();
    lua_pushboolean(L, 1);
    return 1;
}

int lua_netclient_reconnect(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    if (lc->client == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    lc->client->reconnection();
    lua_pushboolean(L, 1);
    return 1;
}

int lua_netclient_disconnect(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    if (lc->client == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    lc->client->disconnect(0);
    lua_pushboolean(L, 1);
    return 1;
}

int lua_netclient_close(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    closeClient(L, lc);
    lua_pushboolean(L, 1);
    return 1;
}

int lua_netclient_send(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    if (lc->client == nullptr)
    {
        lua_pushinteger(L, -1);
        return 1;
    }

    const int requestId = static_cast<int>(luaL_checkinteger(L, 2));

    size_t length = 0;
    const char* data = luaL_checklstring(L, 3, &length);
    const bool echoWait = lua_toboolean(L, 4) != 0;

    const int session = lc->client->sendRequest(requestId, data, static_cast<int>(length), echoWait);
    lua_pushinteger(L, session);
    return 1;
}

int lua_netclient_isClosed(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    lua_pushboolean(L, lc->client == nullptr ? 1 : 0);
    return 1;
}

int lua_netclient_getClientId(lua_State* L)
{
    LuaClient* lc = checkClient(L);
    lua_pushinteger(L, lc->client != nullptr ? lc->client->getClientId() : -1);
    return 1;
}

void registerNetClientMethods(lua_State* L)
{
    luaL_newmetatable(L, NET_CLIENT_META);
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");

    lua_pushcfunction(L, lua_netclient_gc);
    lua_setfield(L, -2, "__gc");

    lua_pushcfunction(L, lua_netclient_setCallback);
    lua_setfield(L, -2, "setCallback");
    lua_pushcfunction(L, lua_netclient_connect);
    lua_setfield(L, -2, "connect");
    lua_pushcfunction(L, lua_netclient_reconnect);
    lua_setfield(L, -2, "reconnect");
    lua_pushcfunction(L, lua_netclient_disconnect);
    lua_setfield(L, -2, "disconnect");
    lua_pushcfunction(L, lua_netclient_close);
    lua_setfield(L, -2, "close");
    lua_pushcfunction(L, lua_netclient_send);
    lua_setfield(L, -2, "send");
    lua_pushcfunction(L, lua_netclient_isClosed);
    lua_setfield(L, -2, "isClosed");
    lua_pushcfunction(L, lua_netclient_getClientId);
    lua_setfield(L, -2, "getClientId");

    lua_pop(L, 1);
}

}  // namespace

#if defined(__EMSCRIPTEN__)
int lua_web_log(lua_State* L)
{
    size_t length = 0;
    const char* text = luaL_checklstring(L, 1, &length);
    EM_ASM({
        console.log(UTF8ToString($0, $1));
    }, text, static_cast<int>(length));
    return 0;
}

// cc.webQuery(name): 读取浏览器 URL 的 query 参数（Web 端调试/自动化入口使用）
int lua_web_query(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    char buffer[1024] = {0};
    EM_ASM({
        var key = UTF8ToString($0);
        var match = new RegExp('[?&]' + key + '=([^&]*)').exec(window.location.search);
        if (match) {
            stringToUTF8(decodeURIComponent(match[1]), $1, $2);
        }
    }, name, buffer, static_cast<int>(sizeof(buffer)));

    if (buffer[0] != '\0')
        lua_pushstring(L, buffer);
    else
        lua_pushnil(L);
    return 1;
}
#endif

int register_all_netplugin(lua_State* L)
{
    if (L == nullptr)
    {
        return 0;
    }

    registerNetClientMethods(L);

    lua_getglobal(L, "cc");
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setglobal(L, "cc");
    }

#if defined(__EMSCRIPTEN__)
    // cc.webLog(text): write directly to browser console (used to override Lua print in Web mode).
    lua_pushcfunction(L, lua_web_log);
    lua_setfield(L, -2, "webLog");

    // cc.webQuery(name): read URL query parameter (debug / automation entry on Web).
    lua_pushcfunction(L, lua_web_query);
    lua_setfield(L, -2, "webQuery");
#endif

    lua_newtable(L);

    lua_pushcfunction(L, lua_netclient_create);
    lua_setfield(L, -2, "create");
    lua_pushcfunction(L, lua_netclient_create);
    lua_setfield(L, -2, "createClient");

    lua_setfield(L, -2, "NetClient");

#if !defined(__EMSCRIPTEN__)
    lua_newtable(L);
    lua_pushcfunction(L, lua_netudp_create);
    lua_setfield(L, -2, "create");
    lua_pushcfunction(L, lua_netudp_create);
    lua_setfield(L, -2, "createClient");
    lua_setfield(L, -2, "NetUdp");
#endif

    lua_pop(L, 1);

    return 1;
}
