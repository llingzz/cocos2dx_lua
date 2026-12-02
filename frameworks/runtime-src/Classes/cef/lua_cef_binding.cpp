#include "lua_cef_binding.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include "CefBrowserView.h"

#include "cocos2d.h"
#include "scripting/lua-bindings/manual/CCLuaEngine.h"
#include "scripting/lua-bindings/manual/CCLuaStack.h"
#include "scripting/lua-bindings/manual/tolua_fix.h"

USING_NS_CC;
using namespace cocos2d::cefview;

namespace
{

CefBrowserView* viewFromStack(lua_State* L)
{
    return static_cast<CefBrowserView*>(tolua_tousertype(L, 1, nullptr));
}

// ---------------------------------------------------------------------------
// Lua <-> CefValue 转换
// ---------------------------------------------------------------------------

const int kMaxBridgeDepth = 8;

// CEF 75 的 CefValue 只有 Create()，具体类型靠 Set*() 设置
// CEF 75 的 CefValue 只有 Create()，具体类型靠 Set*() 设置。
// 注意：必须显式 SetNull()，否则空值类型无效，放进进程间消息会导致 renderer
// 报 "bad IPC message" 被杀掉。
CefRefPtr<CefValue> makeNullValue()
{
    CefRefPtr<CefValue> result = CefValue::Create();
    result->SetNull();
    return result;
}

CefRefPtr<CefValue> makeBoolValue(bool value)
{
    CefRefPtr<CefValue> result = CefValue::Create();
    result->SetBool(value);
    return result;
}

CefRefPtr<CefValue> makeIntValue(int value)
{
    CefRefPtr<CefValue> result = CefValue::Create();
    result->SetInt(value);
    return result;
}

CefRefPtr<CefValue> makeDoubleValue(double value)
{
    CefRefPtr<CefValue> result = CefValue::Create();
    result->SetDouble(value);
    return result;
}

CefRefPtr<CefValue> makeStringValue(const std::string& value)
{
    CefRefPtr<CefValue> result = CefValue::Create();
    result->SetString(CefString(value));
    return result;
}

/** 判断一个 table 是否当作数组（key 恰好是 1..n）。 */
bool isArrayTable(lua_State* L, int index)
{
    const size_t len = lua_objlen(L, index);
    if (len == 0)
        return false;

    size_t count = 0;
    lua_pushnil(L);
    while (lua_next(L, index) != 0)
    {
        if (lua_type(L, -2) != LUA_TNUMBER)
        {
            lua_pop(L, 2);
            return false;
        }
        ++count;
        lua_pop(L, 1);
    }

    return count == len;
}

CefRefPtr<CefValue> luaToCefValue(lua_State* L, int index, int depth)
{
    if (depth > kMaxBridgeDepth)
        return makeNullValue();

    switch (lua_type(L, index))
    {
    case LUA_TNIL:
        return makeNullValue();

    case LUA_TBOOLEAN:
        return makeBoolValue(lua_toboolean(L, index) != 0);

    case LUA_TNUMBER:
    {
        const double number = lua_tonumber(L, index);
        const double rounded = (double)(int)number;
        if (number == rounded && number >= -2147483648.0 && number <= 2147483647.0)
            return makeIntValue((int)number);
        return makeDoubleValue(number);
    }

    case LUA_TSTRING:
    {
        size_t length = 0;
        const char* text = lua_tolstring(L, index, &length);
        return makeStringValue(std::string(text, length));
    }

    case LUA_TTABLE:
    {
        if (isArrayTable(L, index))
        {
            const size_t length = lua_objlen(L, index);
            CefRefPtr<CefListValue> list = CefListValue::Create();
            list->SetSize(length);
            for (size_t i = 1; i <= length; ++i)
            {
                lua_rawgeti(L, index, (int)i);
                list->SetValue(i - 1, luaToCefValue(L, lua_gettop(L), depth + 1));
                lua_pop(L, 1);
            }

            CefRefPtr<CefValue> result = CefValue::Create();
            result->SetList(list);
            return result;
        }

        CefRefPtr<CefDictionaryValue> dict = CefDictionaryValue::Create();
        lua_pushnil(L);
        while (lua_next(L, index) != 0)
        {
            // key 在 -2，value 在 -1
            if (lua_type(L, -2) == LUA_TSTRING)
            {
                dict->SetValue(CefString(lua_tostring(L, -2)), luaToCefValue(L, lua_gettop(L), depth + 1));
            }
            lua_pop(L, 1);
        }

        CefRefPtr<CefValue> result = CefValue::Create();
        result->SetDictionary(dict);
        return result;
    }

    default:
        return makeNullValue();
    }
}

void cefValueToLua(lua_State* L, const CefRefPtr<CefValue>& value)
{
    if (!value || value->GetType() == VTYPE_INVALID || value->GetType() == VTYPE_NULL)
    {
        lua_pushnil(L);
        return;
    }

    switch (value->GetType())
    {
    case VTYPE_BOOL:
        lua_pushboolean(L, value->GetBool() ? 1 : 0);
        break;

    case VTYPE_INT:
        lua_pushnumber(L, (lua_Number)value->GetInt());
        break;

    case VTYPE_DOUBLE:
        lua_pushnumber(L, (lua_Number)value->GetDouble());
        break;

    case VTYPE_STRING:
    {
        const std::string text = value->GetString().ToString();
        lua_pushlstring(L, text.c_str(), text.size());
        break;
    }

    case VTYPE_LIST:
    {
        CefRefPtr<CefListValue> list = value->GetList();
        lua_newtable(L);
        if (list)
        {
            for (size_t i = 0; i < list->GetSize(); ++i)
            {
                cefValueToLua(L, list->GetValue(i));
                lua_rawseti(L, -2, (int)i + 1);
            }
        }
        break;
    }

    case VTYPE_DICTIONARY:
    {
        CefRefPtr<CefDictionaryValue> dict = value->GetDictionary();
        lua_newtable(L);
        if (dict)
        {
            std::vector<CefString> keys;
            dict->GetKeys(keys);
            for (size_t i = 0; i < keys.size(); ++i)
            {
                const std::string key = keys[i].ToString();
                cefValueToLua(L, dict->GetValue(keys[i]));
                lua_setfield(L, -2, key.c_str());
            }
        }
        break;
    }

    default:
        lua_pushnil(L);
        break;
    }
}

/** Lua 注册给 JS 的回调（按 browser view 记录，便于注销时解除引用）。 */
std::map<CefBrowserView*, std::map<std::string, int> > s_scriptHandlers;

/** 调用 Lua 回调：第一个参数是 view（sender），后面是展开的 JS 参数；返回值转成 CefValue。 */
CefRefPtr<CefValue> callLuaHandler(CefBrowserView* view, int handler,
                                   const CefRefPtr<CefListValue>& args)
{
    CefRefPtr<CefValue> result = makeNullValue();

    auto engine = LuaEngine::getInstance();
    if (!engine || !engine->getLuaStack())
        return result;

    LuaStack* stack = engine->getLuaStack();
    lua_State* L = stack->getLuaState();
    const int top = lua_gettop(L);

    toluafix_get_function_by_refid(L, handler);
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, top);
        return result;
    }

    // sender 在前（cocos 的 Lua 回调惯例），后面按顺序展开 JS 参数
    if (view)
    {
        stack->pushObject(view, "cc.CefBrowserView");
    }
    else
    {
        lua_pushnil(L);
    }

    int argCount = 1;
    if (args)
    {
        for (size_t i = 0; i < args->GetSize(); ++i)
        {
            cefValueToLua(L, args->GetValue(i));
            ++argCount;
        }
    }

    if (lua_pcall(L, argCount, 1, 0) == 0)
    {
        result = luaToCefValue(L, lua_gettop(L), 0);
    }
    else
    {
        const char* message = lua_tostring(L, -1);
        CCLOG("[cef] native function (Lua) error: %s", message ? message : "unknown");
    }

    lua_settop(L, top);
    return result;
}

/**
 * cc.CefBrowserView:create(url, width, height[, isPopup[, webTitle]])
 * cc.CefBrowserView.create(url, width, height[, isPopup[, webTitle]])
 *
 *   isPopup  true（默认）= 独立弹出窗口（有标题栏，浮在游戏之上）
 *            false       = 贴在游戏主窗口里的子窗口（WS_CHILD，像一层原生 UI）
 *   webTitle 弹窗标题，仅 isPopup = true 时有意义（默认 "CEF"，之后会跟随网页标题）
 *
 * 两种形态都是 CEF 原生渲染，同一个进程里可以同时创建。
 */
int lua_cef_create(lua_State* L)
{
    // 第一个参数是类表时跳过它
    const int base = lua_istable(L, 1) || lua_isuserdata(L, 1) ? 1 : 0;

    std::string url;
    if (lua_isstring(L, base + 1))
    {
        size_t len = 0;
        const char* text = lua_tolstring(L, base + 1, &len);
        url.assign(text, len);
    }

    int width = 1024;
    int height = 720;
    if (lua_isnumber(L, base + 2))
        width = (int)lua_tonumber(L, base + 2);
    if (lua_isnumber(L, base + 3))
        height = (int)lua_tonumber(L, base + 3);

    bool isPopup = true;
    std::string webTitle = "CEF";

    // 第 4 个参数：isPopup（布尔）。为了兼容老写法，给字符串时当作 webTitle（弹窗模式）。
    if (lua_isboolean(L, base + 4))
    {
        isPopup = (lua_toboolean(L, base + 4) != 0);

        if (lua_isstring(L, base + 5))
        {
            size_t len = 0;
            const char* text = lua_tolstring(L, base + 5, &len);
            webTitle.assign(text, len);
        }
    }
    else if (lua_isstring(L, base + 4))
    {
        size_t len = 0;
        const char* text = lua_tolstring(L, base + 4, &len);
        webTitle.assign(text, len);
    }

    CefBrowserView* view = CefBrowserView::create(
        url, width, height,
        isPopup ? CefBrowserView::MODE_POPUP : CefBrowserView::MODE_EMBEDDED,
        webTitle);
    if (!view)
    {
        lua_pushnil(L);
        return 1;
    }

    toluafix_pushusertype_ccobject(L, view->_ID, &view->_luaID, static_cast<void*>(view),
                                   "cc.CefBrowserView");
    return 1;
}

/** "popup" / "embedded" */
int lua_cef_getMode(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushstring(L, (self && self->isEmbedded()) ? "embedded" : "popup");
    return 1;
}

int lua_cef_isEmbedded(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushboolean(L, self && self->isEmbedded());
    return 1;
}

int lua_cef_close(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->close();
    return 0;
}

int lua_cef_loadURL(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    size_t len = 0;
    const char* url = luaL_checklstring(L, 2, &len);
    self->loadURL(std::string(url, len));
    return 0;
}

int lua_cef_loadString(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    size_t len = 0;
    const char* html = luaL_checklstring(L, 2, &len);

    std::string baseUrl;
    if (lua_isstring(L, 3))
        baseUrl = lua_tostring(L, 3);

    self->loadHTMLString(std::string(html, len), baseUrl);
    return 0;
}

int lua_cef_reload(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->reload();
    return 0;
}

int lua_cef_stopLoading(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->stopLoading();
    return 0;
}

int lua_cef_goBack(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->goBack();
    return 0;
}

int lua_cef_goForward(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->goForward();
    return 0;
}

int lua_cef_canGoBack(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushboolean(L, self && self->canGoBack());
    return 1;
}

int lua_cef_canGoForward(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushboolean(L, self && self->canGoForward());
    return 1;
}

int lua_cef_isLoading(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushboolean(L, self && self->isLoading());
    return 1;
}

int lua_cef_isAlive(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushboolean(L, self && self->isAlive());
    return 1;
}

int lua_cef_getURL(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    const std::string url = self ? self->getURL() : std::string();
    lua_pushlstring(L, url.c_str(), url.size());
    return 1;
}

int lua_cef_getTitle(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    const std::string title = self ? self->getTitle() : std::string();
    lua_pushlstring(L, title.c_str(), title.size());
    return 1;
}

int lua_cef_evaluateJS(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    size_t len = 0;
    const char* js = luaL_checklstring(L, 2, &len);
    self->evaluateJS(std::string(js, len));
    return 0;
}

int lua_cef_setZoomLevel(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    self->setZoomLevel(luaL_checknumber(L, 2));
    return 0;
}

int lua_cef_getZoomLevel(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushnumber(L, self ? self->getZoomLevel() : 1.0);
    return 1;
}

int lua_cef_setWindowSize(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    self->setWindowSize((int)luaL_checknumber(L, 2), (int)luaL_checknumber(L, 3));
    return 0;
}

int lua_cef_getWindowSize(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    int width = 0;
    int height = 0;
    if (self)
        self->getWindowSize(width, height);

    lua_pushnumber(L, width);
    lua_pushnumber(L, height);
    return 2;
}

int lua_cef_setWindowPosition(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    self->setWindowPosition((int)luaL_checknumber(L, 2), (int)luaL_checknumber(L, 3));
    return 0;
}

int lua_cef_getEmbeddedRect(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    if (self)
        self->getEmbeddedRect(x, y, width, height);

    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    lua_pushnumber(L, width);
    lua_pushnumber(L, height);
    return 4;
}

int lua_cef_centerOnWindow(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->centerOnWindow();
    return 0;
}

int lua_cef_show(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    const bool visible = lua_isboolean(L, 2) ? (lua_toboolean(L, 2) != 0) : true;
    self->show(visible);
    return 0;
}

int lua_cef_focus(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->focus();
    return 0;
}

int lua_cef_setWindowTitle(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    size_t len = 0;
    const char* title = luaL_checklstring(L, 2, &len);
    self->setWindowTitle(std::string(title, len));
    return 0;
}

int lua_cef_getWindowHandle(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    const uintptr_t handle = self ? (uintptr_t)self->getWindowHandle() : 0;
    lua_pushnumber(L, (lua_Number)handle);
    return 1;
}

int lua_cef_addEventListener(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    const char* name = luaL_checkstring(L, 2);

    tolua_Error error;
    if (!toluafix_isfunction(L, 3, "LUA_FUNCTION", 0, &error))
    {
        tolua_error(L, "#ferror in function 'addEventListener'.", &error);
        return 0;
    }

    const LUA_FUNCTION handler = toluafix_ref_function(L, 3, 0);

    self->addEventListener(std::string(name), [self, handler](const std::string& value) {
        LuaStack* stack = LuaEngine::getInstance()->getLuaStack();
        if (!stack)
            return;

        stack->pushObject(self, "cc.CefBrowserView");
        stack->pushString(value.c_str(), (int)value.size());
        stack->executeFunctionByHandler(handler, 2);
    });

    return 0;
}

int lua_cef_removeEventListener(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    self->removeEventListener(luaL_checkstring(L, 2));
    return 0;
}

// ---------------------------------------------------------------------------
// JS <-> C++ 桥
// ---------------------------------------------------------------------------

/**
 * web:registerFunction(name, fn)
 * JS 里 native.call("name", [args...]) -> Promise，resolve 的值就是 fn 的返回值。
 * fn 收到一个参数 table（参数数组），返回值支持 nil/bool/number/string/table。
 */
int lua_cef_registerFunction(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    const char* name = luaL_checkstring(L, 2);

    tolua_Error error;
    if (!toluafix_isfunction(L, 3, "LUA_FUNCTION", 0, &error))
    {
        tolua_error(L, "#ferror in function 'registerFunction'.", &error);
        return 0;
    }

    const LUA_FUNCTION handler = toluafix_ref_function(L, 3, 0);

    std::map<std::string, int>& handlers = s_scriptHandlers[self];
    std::map<std::string, int>::iterator old = handlers.find(name);
    if (old != handlers.end() && old->second != handler)
    {
        toluafix_remove_function_by_refid(L, old->second);
    }
    handlers[name] = handler;

    std::shared_ptr<bool> alive = self->getAliveToken();

    // 节点销毁时把 Lua 侧注册过的引用一起释放（否则 s_scriptHandlers 会按已释放的指针累积）
    self->setDestroyCallback([self]() {
        std::map<CefBrowserView*, std::map<std::string, int> >::iterator it =
            s_scriptHandlers.find(self);
        if (it == s_scriptHandlers.end())
            return;

        auto engine = LuaEngine::getInstance();
        if (engine && engine->getLuaStack())
        {
            lua_State* L = engine->getLuaStack()->getLuaState();
            for (std::map<std::string, int>::iterator handler = it->second.begin();
                 handler != it->second.end(); ++handler)
            {
                toluafix_remove_function_by_refid(L, handler->second);
            }
        }

        s_scriptHandlers.erase(it);
        CCLOG("[cef] released lua native function refs of a destroyed view");
    });

    self->registerNativeFunction(
        std::string(name), [self, alive, handler](const CefRefPtr<CefListValue>& args) {
            if (!alive || !*alive)
                return makeNullValue();  // view 已销毁，丢掉这次回调

            return callLuaHandler(self, handler, args);
        });

    return 0;
}

int lua_cef_unregisterFunction(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    const std::string name = luaL_checkstring(L, 2);

    std::map<CefBrowserView*, std::map<std::string, int> >::iterator viewHandlers =
        s_scriptHandlers.find(self);
    if (viewHandlers != s_scriptHandlers.end())
    {
        std::map<std::string, int>::iterator it = viewHandlers->second.find(name);
        if (it != viewHandlers->second.end())
        {
            toluafix_remove_function_by_refid(L, it->second);
            viewHandlers->second.erase(it);
        }
    }

    self->unregisterNativeFunction(name);
    return 0;
}

/**
 * web:callJS(name, args[, callback])
 * 调用 JS 的 window.<name>(...)，callback(ok, value, error) 拿返回值。
 */
int lua_cef_callJS(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (!self)
        return 0;

    const std::string name = luaL_checkstring(L, 2);

    CefRefPtr<CefListValue> args = CefListValue::Create();
    if (lua_istable(L, 3))
    {
        if (isArrayTable(L, 3))
        {
            const size_t length = lua_objlen(L, 3);
            args->SetSize(length);
            for (size_t i = 1; i <= length; ++i)
            {
                lua_rawgeti(L, 3, (int)i);
                args->SetValue(i - 1, luaToCefValue(L, lua_gettop(L), 0));
                lua_pop(L, 1);
            }
        }
        else
        {
            // 单个对象参数：callJS("fn", { a = 1 })
            args->SetSize(1);
            args->SetValue(0, luaToCefValue(L, 3, 0));
        }
    }
    else if (!lua_isnil(L, 3))
    {
        args->SetSize(1);
        args->SetValue(0, luaToCefValue(L, 3, 0));
    }

    LUA_FUNCTION callback = 0;
    tolua_Error error;
    if (toluafix_isfunction(L, 4, "LUA_FUNCTION", 0, &error))
    {
        callback = toluafix_ref_function(L, 4, 0);
    }

    self->callJS(name, args, [callback](bool ok, const CefRefPtr<CefValue>& value,
                                        const std::string& errorText) {
        if (callback == 0)
            return;

        auto engine = LuaEngine::getInstance();
        if (!engine || !engine->getLuaStack())
            return;

        lua_State* state = engine->getLuaStack()->getLuaState();
        const int top = lua_gettop(state);

        toluafix_get_function_by_refid(state, callback);
        if (lua_isfunction(state, -1))
        {
            lua_pushboolean(state, ok ? 1 : 0);
            cefValueToLua(state, value);
            if (ok)
                lua_pushnil(state);
            else
                lua_pushlstring(state, errorText.c_str(), errorText.size());

            if (lua_pcall(state, 3, 0, 0) != 0)
            {
                const char* message = lua_tostring(state, -1);
                CCLOG("[cef] callJS callback error: %s", message ? message : "unknown");
            }
        }

        lua_settop(state, top);
        toluafix_remove_function_by_refid(state, callback);
    });

    return 0;
}

int lua_cef_isBridgeReady(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushboolean(L, self && self->isBridgeReady());
    return 1;
}

// ---------------------------------------------------------------------------
// 开发者工具
// ---------------------------------------------------------------------------

int lua_cef_showDevTools(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->showDevTools();
    return 0;
}

int lua_cef_closeDevTools(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    if (self)
        self->closeDevTools();
    return 0;
}

int lua_cef_isDevToolsOpened(lua_State* L)
{
    CefBrowserView* self = viewFromStack(L);
    lua_pushboolean(L, self && self->isDevToolsOpened());
    return 1;
}

}  // namespace

int register_all_cef(lua_State* L)
{
    if (!L)
        return 0;

    // 本引擎的 tolua 被改造过：tolua_module / tolua_beginmodule 需要父表在栈上，
    // 各 register_xxx_module 都是先把 _G 压栈再注册。
    lua_getglobal(L, "_G");
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        return 0;
    }

    tolua_open(L);
    tolua_module(L, "cc", 0);
    tolua_beginmodule(L, "cc");
    tolua_usertype(L, "cc.CefBrowserView");
    tolua_cclass(L, "CefBrowserView", "cc.CefBrowserView", "cc.Node", nullptr);
    tolua_beginmodule(L, "CefBrowserView");
    tolua_function(L, "create", lua_cef_create);
    tolua_function(L, "getMode", lua_cef_getMode);
    tolua_function(L, "isEmbedded", lua_cef_isEmbedded);
    tolua_function(L, "close", lua_cef_close);
    tolua_function(L, "loadURL", lua_cef_loadURL);
    tolua_function(L, "loadString", lua_cef_loadString);
    tolua_function(L, "reload", lua_cef_reload);
    tolua_function(L, "stopLoading", lua_cef_stopLoading);
    tolua_function(L, "goBack", lua_cef_goBack);
    tolua_function(L, "goForward", lua_cef_goForward);
    tolua_function(L, "canGoBack", lua_cef_canGoBack);
    tolua_function(L, "canGoForward", lua_cef_canGoForward);
    tolua_function(L, "isLoading", lua_cef_isLoading);
    tolua_function(L, "isAlive", lua_cef_isAlive);
    tolua_function(L, "getURL", lua_cef_getURL);
    tolua_function(L, "getTitle", lua_cef_getTitle);
    tolua_function(L, "evaluateJS", lua_cef_evaluateJS);
    tolua_function(L, "setZoomLevel", lua_cef_setZoomLevel);
    tolua_function(L, "getZoomLevel", lua_cef_getZoomLevel);
    tolua_function(L, "setWindowSize", lua_cef_setWindowSize);
    tolua_function(L, "getWindowSize", lua_cef_getWindowSize);
    tolua_function(L, "setWindowPosition", lua_cef_setWindowPosition);
    tolua_function(L, "getEmbeddedRect", lua_cef_getEmbeddedRect);
    tolua_function(L, "centerOnWindow", lua_cef_centerOnWindow);
    tolua_function(L, "show", lua_cef_show);
    tolua_function(L, "focus", lua_cef_focus);
    tolua_function(L, "setWindowTitle", lua_cef_setWindowTitle);
    tolua_function(L, "getWindowHandle", lua_cef_getWindowHandle);
    tolua_function(L, "addEventListener", lua_cef_addEventListener);
    tolua_function(L, "removeEventListener", lua_cef_removeEventListener);
    tolua_function(L, "registerFunction", lua_cef_registerFunction);
    tolua_function(L, "unregisterFunction", lua_cef_unregisterFunction);
    tolua_function(L, "callJS", lua_cef_callJS);
    tolua_function(L, "isBridgeReady", lua_cef_isBridgeReady);
    tolua_function(L, "showDevTools", lua_cef_showDevTools);
    tolua_function(L, "closeDevTools", lua_cef_closeDevTools);
    tolua_function(L, "isDevToolsOpened", lua_cef_isDevToolsOpened);
    tolua_endmodule(L);
    tolua_endmodule(L);

    lua_pop(L, 1);  // 弹出 _G

    return 1;
}

#endif  // CC_PLATFORM_WIN32