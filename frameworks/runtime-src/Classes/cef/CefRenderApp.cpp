#include "CefRenderApp.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include "CefBridge.h"

#include <algorithm>

#include "include/cef_process_message.h"
#include "include/cef_values.h"

namespace cocos2d {
namespace cefview {

const char* const bridge::kMessageName = "cocosCefBridge";
const char* const bridge::kObjectName = "native";
const char* const bridge::kTypeHello = "hello";
const char* const bridge::kTypeRegistry = "registry";
const char* const bridge::kTypeCall = "call";
const char* const bridge::kTypeResult = "result";
const char* const bridge::kTypeInvoke = "invoke";
const char* const bridge::kTypeReply = "reply";
const char* const bridge::kTypeDevTools = "devtools";
const char* const bridge::kTypeCloseDevTools = "closedevtools";

namespace {

const int kMaxDepth = 8;

// CEF 75 的 CefValue 只有 Create()，具体类型靠 Set*() 设置。
// 注意：必须显式 SetNull()，直接把 Create() 的空值塞进进程间消息会因为类型无效
// 导致 renderer 报 "bad IPC message" 而被杀。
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

CefRefPtr<CefProcessMessage> makeMessage(const char* type, int argCount)
{
    CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(bridge::kMessageName);
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    args->SetSize(argCount);
    args->SetString(0, type);
    return message;
}

std::string toString(const CefString& text)
{
    return text.ToString();
}

}  // namespace

// ---------------------------------------------------------------------------
// 值转换：CefValue <-> CefV8Value
// ---------------------------------------------------------------------------

CefRefPtr<CefV8Value> CefRenderApp::cefValueToV8(const CefRefPtr<CefValue>& value)
{
    if (!value || value->GetType() == VTYPE_INVALID || value->GetType() == VTYPE_NULL)
        return CefV8Value::CreateNull();

    switch (value->GetType())
    {
    case VTYPE_BOOL:
        return CefV8Value::CreateBool(value->GetBool());
    case VTYPE_INT:
        return CefV8Value::CreateInt(value->GetInt());
    case VTYPE_DOUBLE:
        return CefV8Value::CreateDouble(value->GetDouble());
    case VTYPE_STRING:
        return CefV8Value::CreateString(value->GetString());
    case VTYPE_LIST:
    {
        CefRefPtr<CefListValue> list = value->GetList();
        if (!list)
            return CefV8Value::CreateNull();

        const size_t size = list->GetSize();
        CefRefPtr<CefV8Value> array = CefV8Value::CreateArray((int)size);
        for (size_t i = 0; i < size; ++i)
        {
            array->SetValue((int)i, cefValueToV8(list->GetValue(i)));
        }
        return array;
    }
    case VTYPE_DICTIONARY:
    {
        CefRefPtr<CefDictionaryValue> dict = value->GetDictionary();
        if (!dict)
            return CefV8Value::CreateNull();

        CefRefPtr<CefV8Value> object = CefV8Value::CreateObject(nullptr, nullptr);
        std::vector<CefString> keys;
        dict->GetKeys(keys);
        for (size_t i = 0; i < keys.size(); ++i)
        {
            object->SetValue(keys[i], cefValueToV8(dict->GetValue(keys[i])),
                             V8_PROPERTY_ATTRIBUTE_NONE);
        }
        return object;
    }
    default:
        return CefV8Value::CreateNull();
    }
}

CefRefPtr<CefValue> CefRenderApp::v8ToCefValue(const CefRefPtr<CefV8Value>& value)
{
    // 带深度限制的实现（内部递归）
    struct Converter
    {
        static CefRefPtr<CefValue> run(const CefRefPtr<CefV8Value>& v, int depth)
        {
            if (!v || depth > kMaxDepth)
                return makeNullValue();

            if (v->IsNull() || v->IsUndefined())
                return makeNullValue();

            if (v->IsBool())
                return makeBoolValue(v->GetBoolValue());

            if (v->IsInt())
                return makeIntValue(v->GetIntValue());

            if (v->IsUInt())
                return makeIntValue((int)v->GetUIntValue());

            if (v->IsDouble())
                return makeDoubleValue(v->GetDoubleValue());

            if (v->IsString())
                return makeStringValue(v->GetStringValue().ToString());

            if (v->IsArray())
            {
                const int length = v->GetArrayLength();
                CefRefPtr<CefListValue> list = CefListValue::Create();
                list->SetSize((size_t)length);
                for (int i = 0; i < length; ++i)
                {
                    list->SetValue((size_t)i, run(v->GetValue(i), depth + 1));
                }

                CefRefPtr<CefValue> result = makeNullValue();
                result->SetList(list);
                return result;
            }

            if (v->IsFunction())
                return makeNullValue();  // 函数不跨进程传

            if (v->IsObject())
            {
                std::vector<CefString> keys;
                if (!v->GetKeys(keys))
                    return makeNullValue();

                CefRefPtr<CefDictionaryValue> dict = CefDictionaryValue::Create();
                for (size_t i = 0; i < keys.size(); ++i)
                {
                    dict->SetValue(keys[i], run(v->GetValue(keys[i]), depth + 1));
                }

                CefRefPtr<CefValue> result = makeNullValue();
                result->SetDictionary(dict);
                return result;
            }

            return makeNullValue();
        }
    };

    return Converter::run(value, 0);
}

// ---------------------------------------------------------------------------
// JS 侧函数处理（CefV8Handler）
// ---------------------------------------------------------------------------

class NativeHandler : public CefV8Handler
{
public:
    NativeHandler(CefRenderApp* app, int browserId)
        : _app(app)
        , _browserId(browserId)
    {
    }

    bool Execute(const CefString& name,
                 CefRefPtr<CefV8Value> object,
                 const CefV8ValueList& arguments,
                 CefRefPtr<CefV8Value>& retval,
                 CefString& exception) override
    {
        const std::string function = name.ToString();

        if (function == "callRaw")
        {
            // callRaw(name, argsArray, onOk, onErr)
            if (arguments.size() < 1 || !arguments[0]->IsString())
            {
                exception = "native.callRaw(name, args, onOk, onErr): name must be a string";
                return true;
            }

            const std::string target = arguments[0]->GetStringValue().ToString();

            CefV8ValueList args;
            if (arguments.size() >= 2 && arguments[1]->IsArray())
            {
                const int length = arguments[1]->GetArrayLength();
                for (int i = 0; i < length; ++i)
                {
                    args.push_back(arguments[1]->GetValue(i));
                }
            }

            CefRefPtr<CefV8Value> onOk;
            CefRefPtr<CefV8Value> onErr;
            if (arguments.size() >= 3 && arguments[2]->IsFunction())
                onOk = arguments[2];
            if (arguments.size() >= 4 && arguments[3]->IsFunction())
                onErr = arguments[3];

            if (!onOk)
                onOk = CreateNoopFunction();

            _app->sendCall(_browserId, target, args, CefV8Context::GetCurrentContext(), onOk, onErr);

            retval = CefV8Value::CreateUndefined();
            return true;
        }

        if (function == "has")
        {
            const std::vector<std::string> names = _app->getFunctionNames(_browserId);
            bool found = false;
            if (!arguments.empty() && arguments[0]->IsString())
            {
                const std::string wanted = arguments[0]->GetStringValue().ToString();
                found = std::find(names.begin(), names.end(), wanted) != names.end();
            }

            retval = CefV8Value::CreateBool(found);
            return true;
        }

        if (function == "names")
        {
            const std::vector<std::string> names = _app->getFunctionNames(_browserId);
            CefRefPtr<CefV8Value> array = CefV8Value::CreateArray((int)names.size());
            for (size_t i = 0; i < names.size(); ++i)
            {
                array->SetValue((int)i, CefV8Value::CreateString(names[i]));
            }

            retval = array;
            return true;
        }

        // 开发者工具（F12 / Ctrl+Shift+I 由注入的 JS 监听转发到这里）
        if (function == "devTools" || function == "closeDevTools")
        {
            if (auto context = CefV8Context::GetCurrentContext())
            {
                if (auto browser = context->GetBrowser())
                {
                    if (auto frame = browser->GetMainFrame())
                    {
                        CefRefPtr<CefProcessMessage> message = makeMessage(
                            (function == "devTools") ? bridge::kTypeDevTools : bridge::kTypeCloseDevTools, 1);
                        frame->SendProcessMessage(PID_BROWSER, message);
                    }
                }
            }

            retval = CefV8Value::CreateUndefined();
            return true;
        }

        // 其余名字：注册表里每个函数名对应的快捷方式，直接发调用（没有返回值）
        CefV8ValueList args;
        for (size_t i = 0; i < arguments.size(); ++i)
        {
            args.push_back(arguments[i]);
        }

        _app->sendCall(_browserId, function, args, CefV8Context::GetCurrentContext(), nullptr, nullptr);

        retval = CefV8Value::CreateUndefined();
        return true;
    }

private:
    static CefRefPtr<CefV8Value> CreateNoopFunction()
    {
        // 用空的 JS 函数充当默认回调
        static const char* kCode = "(function(){})";
        CefRefPtr<CefV8Context> context = CefV8Context::GetCurrentContext();
        if (!context)
            return nullptr;

        CefRefPtr<CefV8Value> result;
        CefRefPtr<CefV8Exception> exception;
        if (context->Eval(CefString(kCode), CefString(), 0, result, exception))
            return result;

        return nullptr;
    }

    CefRenderApp* _app;
    int _browserId;

    IMPLEMENT_REFCOUNTING(NativeHandler);
    DISALLOW_COPY_AND_ASSIGN(NativeHandler);
};

// ---------------------------------------------------------------------------
// CefRenderApp
// ---------------------------------------------------------------------------

CefRenderApp::CefRenderApp()
    : _nextRequestId(1)
{
}

CefRefPtr<CefRenderApp> CefRenderApp::getInstance()
{
    static CefRefPtr<CefRenderApp> instance;
    if (!instance)
    {
        instance = new CefRenderApp();
    }
    return instance;
}

void CefRenderApp::OnContextCreated(CefRefPtr<CefBrowser> browser,
                                    CefRefPtr<CefFrame> frame,
                                    CefRefPtr<CefV8Context> context)
{
    if (!browser || !frame || !context || !frame->IsMain())
        return;

    const int browserId = browser->GetIdentifier();
    installBridge(browserId, context);

    // 通知浏览器进程：桥已就绪，请下发已注册的函数名
    CefRefPtr<CefProcessMessage> hello = makeMessage(bridge::kTypeHello, 1);
    frame->SendProcessMessage(PID_BROWSER, hello);
}

void CefRenderApp::OnContextReleased(CefRefPtr<CefBrowser> browser,
                                     CefRefPtr<CefFrame> frame,
                                     CefRefPtr<CefV8Context> context)
{
    if (!browser)
        return;

    const int browserId = browser->GetIdentifier();
    auto it = _browsers.find(browserId);
    if (it != _browsers.end() && it->second.context.get() == context.get())
    {
        _browsers.erase(it);
    }

    for (auto pending = _pending.begin(); pending != _pending.end();)
    {
        if (pending->second.context.get() == context.get())
            pending = _pending.erase(pending);
        else
            ++pending;
    }
}

void CefRenderApp::installBridge(int browserId, const CefRefPtr<CefV8Context>& context)
{
    CefRefPtr<CefV8Value> global = context->GetGlobal();
    if (!global)
        return;

    CefRefPtr<NativeHandler> handler = new NativeHandler(this, browserId);

    CefRefPtr<CefV8Value> native = CefV8Value::CreateObject(nullptr, nullptr);
    native->SetValue("callRaw", CefV8Value::CreateFunction("callRaw", handler),
                     V8_PROPERTY_ATTRIBUTE_READONLY);
    native->SetValue("has", CefV8Value::CreateFunction("has", handler),
                     V8_PROPERTY_ATTRIBUTE_READONLY);
    native->SetValue("names", CefV8Value::CreateFunction("names", handler),
                     V8_PROPERTY_ATTRIBUTE_READONLY);
    native->SetValue("devTools", CefV8Value::CreateFunction("devTools", handler),
                     V8_PROPERTY_ATTRIBUTE_READONLY);
    native->SetValue("closeDevTools", CefV8Value::CreateFunction("closeDevTools", handler),
                     V8_PROPERTY_ATTRIBUTE_READONLY);
    native->SetValue("version", CefV8Value::CreateString("1.0"),
                     V8_PROPERTY_ATTRIBUTE_READONLY);

    global->SetValue(bridge::kObjectName, native, V8_PROPERTY_ATTRIBUTE_READONLY);

    // JS 包装：native.call(name, args) -> Promise；native.ready -> 函数名注册表就绪的 Promise
    static const char* kWrapper =
        "(function(){"
        "  var n = window.native;"
        "  if (!n || n.call) return;"
        "  n.call = function (name, args) {"
        "    return new Promise(function (resolve, reject) {"
        "      n.callRaw(name, args || [], resolve, "
        "                 function (e) { reject(new Error(String(e || 'native call failed'))); });"
        "    });"
        "  };"
        "  var markReady = null;"
        "  n.ready = new Promise(function (resolve) { markReady = resolve; });"
        "  n.__markReady = function () {"
        "    if (markReady) { var r = markReady; markReady = null; r(); }"
        "  };"
        // F12 / Ctrl+Shift+I 打开开发者窗口（windowed CEF 不会自己处理这个快捷键）
        "  window.addEventListener('keydown', function (e) {"
        "    var isF12 = (e.key === 'F12' || e.keyCode === 123);"
        "    var isInspect = e.ctrlKey && e.shiftKey &&"
        "                    (e.key === 'I' || e.key === 'i' || e.keyCode === 73);"
        "    if (!isF12 && !isInspect) return;"
        "    if (e.preventDefault) e.preventDefault();"
        "    if (e.stopPropagation) e.stopPropagation();"
        "    if (n.devTools) n.devTools();"
        "  }, true);"
        "})();";

    CefRefPtr<CefV8Value> ignored;
    CefRefPtr<CefV8Exception> exception;
    if (!context->Eval(CefString(kWrapper), CefString(), 0, ignored, exception))
    {
        CCLOG("[cef] bridge wrapper eval failed: %s",
              exception ? exception->GetMessage().ToString().c_str() : "unknown");
    }

    BrowserState& state = _browsers[browserId];
    state.context = context;
    state.nativeObject = native;

    // 上下文变了（导航/刷新）：把已知的函数名重新挂上
    applyRegistry(browserId, std::vector<std::string>(state.names.begin(), state.names.end()));
}

void CefRenderApp::applyRegistry(int browserId, const std::vector<std::string>& names)
{
    auto it = _browsers.find(browserId);
    if (it == _browsers.end() || !it->second.nativeObject || !it->second.context)
        return;

    BrowserState& state = it->second;

    // V8 的值操作必须在对应上下文里进行；OnContextCreated 时已经在上下文内，
    // 从进程消息进来时则要自己 Enter/Exit。
    bool entered = false;
    if (CefV8Context::GetCurrentContext().get() != state.context.get())
    {
        entered = state.context->Enter();
        if (!entered)
            return;
    }

    CefRefPtr<CefV8Value> native = state.nativeObject;
    CefRefPtr<CefV8Value> global = state.context->GetGlobal();

    // 移除已经不在注册表里的函数
    for (auto old = state.names.begin(); old != state.names.end();)
    {
        if (std::find(names.begin(), names.end(), *old) == names.end())
        {
            native->DeleteValue(CefString(*old));

            // 同名全局函数也一并清掉（只清我们自己注入的）
            if (state.aliases.find(*old) != state.aliases.end())
            {
                if (global)
                {
                    global->DeleteValue(CefString(*old));
                }
                state.aliases.erase(*old);
            }

            old = state.names.erase(old);
        }
        else
        {
            ++old;
        }
    }

    CefRefPtr<NativeHandler> handler = new NativeHandler(this, browserId);
    for (size_t i = 0; i < names.size(); ++i)
    {
        if (state.names.find(names[i]) == state.names.end())
        {
            native->SetValue(CefString(names[i]),
                             CefV8Value::CreateFunction(CefString(names[i]), handler),
                             V8_PROPERTY_ATTRIBUTE_READONLY);
            state.names.insert(names[i]);

            // 同时挂一个同名全局函数：页面里直接 BY_jsLoginSuccess(...) 也能调到（无返回值）。
            // 页面自己已经定义的同名函数不覆盖。
            if (global && !global->HasValue(CefString(names[i])))
            {
                global->SetValue(CefString(names[i]),
                                 CefV8Value::CreateFunction(CefString(names[i]), handler),
                                 V8_PROPERTY_ATTRIBUTE_NONE);
                state.aliases.insert(names[i]);
            }
        }
    }

    if (entered)
    {
        state.context->Exit();
    }
}

void CefRenderApp::markBridgeReady(int browserId)
{
    auto it = _browsers.find(browserId);
    if (it == _browsers.end() || !it->second.nativeObject || !it->second.context)
        return;

    BrowserState& state = it->second;

    bool entered = false;
    if (CefV8Context::GetCurrentContext().get() != state.context.get())
    {
        entered = state.context->Enter();
        if (!entered)
            return;
    }

    CefRefPtr<CefV8Value> markReady = state.nativeObject->GetValue("__markReady");
    if (markReady && markReady->IsFunction())
    {
        markReady->ExecuteFunction(state.nativeObject, CefV8ValueList());
    }

    if (entered)
    {
        state.context->Exit();
    }
}

std::vector<std::string> CefRenderApp::getFunctionNames(int browserId) const{
    std::vector<std::string> result;
    auto it = _browsers.find(browserId);
    if (it != _browsers.end())
    {
        result.assign(it->second.names.begin(), it->second.names.end());
    }
    return result;
}

void CefRenderApp::sendCall(int browserId, const std::string& name, const CefV8ValueList& args,
                            const CefRefPtr<CefV8Context>& context,
                            const CefRefPtr<CefV8Value>& onOk,
                            const CefRefPtr<CefV8Value>& onErr)
{
    auto it = _browsers.find(browserId);
    if (it == _browsers.end() || !it->second.context)
        return;

    const int requestId = _nextRequestId++;

    if (onOk || onErr)
    {
        PendingCall pending;
        pending.context = context;
        pending.onOk = onOk;
        pending.onErr = onErr;
        _pending[requestId] = pending;
    }

    CefRefPtr<CefProcessMessage> message = makeMessage(bridge::kTypeCall, 4);
    CefRefPtr<CefListValue> messageArgs = message->GetArgumentList();
    messageArgs->SetInt(1, requestId);
    messageArgs->SetString(2, CefString(name));

    CefRefPtr<CefListValue> list = CefListValue::Create();
    list->SetSize(args.size());
    for (size_t i = 0; i < args.size(); ++i)
    {
        list->SetValue(i, v8ToCefValue(args[i]));
    }
    messageArgs->SetList(3, list);

    if (it->second.context)
    {
        CefRefPtr<CefV8Context> ctx = it->second.context;
        CefRefPtr<CefBrowser> browser = ctx->GetBrowser();
        if (browser && browser->GetMainFrame())
        {
            browser->GetMainFrame()->SendProcessMessage(PID_BROWSER, message);
        }
    }
}

bool CefRenderApp::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                            CefRefPtr<CefFrame> frame,
                                            CefProcessId source_process,
                                            CefRefPtr<CefProcessMessage> message)
{
    if (!message || source_process != PID_BROWSER)
        return false;

    if (message->GetName() != bridge::kMessageName)
        return false;

    CefRefPtr<CefListValue> args = message->GetArgumentList();
    if (!args || args->GetSize() < 1)
        return true;

    const std::string type = args->GetString(0).ToString();

    if (type == bridge::kTypeRegistry)
    {
        std::vector<std::string> names;
        CefRefPtr<CefListValue> list = (args->GetSize() > 1) ? args->GetList(1) : nullptr;
        if (list)
        {
            for (size_t i = 0; i < list->GetSize(); ++i)
            {
                names.push_back(list->GetString(i).ToString());
            }
        }

        if (browser)
        {
            applyRegistry(browser->GetIdentifier(), names);
            markBridgeReady(browser->GetIdentifier());
        }
        return true;
    }

    if (type == bridge::kTypeResult)
    {
        handleResult(message);
        return true;
    }

    if (type == bridge::kTypeInvoke)
    {
        handleInvoke(browser, message);
        return true;
    }

    return true;
}

void CefRenderApp::handleResult(const CefRefPtr<CefProcessMessage>& message)
{
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    const int requestId = args->GetInt(1);

    auto it = _pending.find(requestId);
    if (it == _pending.end())
        return;

    PendingCall pending = it->second;
    _pending.erase(it);

    const bool ok = (args->GetSize() > 2) ? args->GetBool(2) : false;
    CefRefPtr<CefValue> value = (args->GetSize() > 3) ? args->GetValue(3) : nullptr;
    const std::string error = (args->GetSize() > 4) ? args->GetString(4).ToString() : std::string();

    CefRefPtr<CefV8Context> context = pending.context;
    if (!context || !context->Enter())
        return;

    CefRefPtr<CefV8Value> callback = ok ? pending.onOk : pending.onErr;
    if (!callback || !callback->IsFunction())
        callback = ok ? pending.onErr : pending.onOk;  // 兜底：只给了一个回调

    if (callback && callback->IsFunction())
    {
        CefV8ValueList callArgs;
        if (ok)
        {
            callArgs.push_back(cefValueToV8(value));
        }
        else
        {
            callArgs.push_back(CefV8Value::CreateString(error.empty() ? "native call failed" : error));
        }

        callback->ExecuteFunction(context->GetGlobal(), callArgs);
    }

    context->Exit();
}

void CefRenderApp::handleInvoke(CefRefPtr<CefBrowser> browser,
                                const CefRefPtr<CefProcessMessage>& message)
{
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    const int requestId = args->GetInt(1);
    const std::string name = args->GetString(2).ToString();

    CefRefPtr<CefV8Context> context;
    if (browser && browser->GetMainFrame())
    {
        context = browser->GetMainFrame()->GetV8Context();
    }

    if (!context || !context->Enter())
    {
        replyInvoke(browser, requestId, false, nullptr, "no JS context (page not ready)");
        return;
    }

    CefRefPtr<CefV8Value> global = context->GetGlobal();
    if (!global)
    {
        context->Exit();
        replyInvoke(browser, requestId, false, nullptr, "no JS global object");
        return;
    }

    // 支持点路径：console.log / myApp.ui.toast（逐级取属性，最后一级必须是函数）
    std::vector<std::string> segments;
    {
        std::string current;
        for (size_t i = 0; i < name.size(); ++i)
        {
            const char ch = name[i];
            if (ch == '.')
            {
                if (!current.empty())
                {
                    segments.push_back(current);
                    current.clear();
                }
            }
            else
            {
                current.push_back(ch);
            }
        }
        if (!current.empty())
            segments.push_back(current);
    }

    if (segments.empty())
    {
        context->Exit();
        replyInvoke(browser, requestId, false, nullptr, "empty JS function name");
        return;
    }

    CefRefPtr<CefV8Value> receiver = global;   // 调用的 this
    CefRefPtr<CefV8Value> function;

    if (segments.size() == 1)
    {
        function = global->GetValue(CefString(segments[0]));
    }
    else
    {
        CefRefPtr<CefV8Value> current = global;
        for (size_t i = 0; i + 1 < segments.size(); ++i)
        {
            // 只有真正的对象才能继续取属性；undefined/null/函数一律停下
            if (!current || !current->IsObject())
            {
                current = nullptr;
                break;
            }

            current = current->GetValue(CefString(segments[i]));
        }

        if (current && current->IsObject())
        {
            receiver = current;
            function = current->GetValue(CefString(segments.back()));
        }
    }

    if (!function || !function->IsFunction())
    {
        context->Exit();
        replyInvoke(browser, requestId, false, nullptr, "JS function not found: " + name);
        return;
    }

    CefV8ValueList callArgs;
    CefRefPtr<CefListValue> list = (args->GetSize() > 3) ? args->GetList(3) : nullptr;
    if (list)
    {
        for (size_t i = 0; i < list->GetSize(); ++i)
        {
            callArgs.push_back(cefValueToV8(list->GetValue(i)));
        }
    }

    bool ok = true;
    std::string error;
    CefRefPtr<CefValue> result;   // 必须在退出上下文之前转换好
    CefRefPtr<CefV8Value> returned = function->ExecuteFunction(receiver, callArgs);
    if (function->HasException())
    {
        ok = false;
        CefRefPtr<CefV8Exception> exception = function->GetException();
        error = exception ? exception->GetMessage().ToString() : std::string("JS exception");
        function->ClearException();
    }
    else if (returned)
    {
        result = v8ToCefValue(returned);
    }

    context->Exit();

    replyInvoke(browser, requestId, ok, result, error);
}

void CefRenderApp::replyInvoke(CefRefPtr<CefBrowser> browser, int requestId, bool ok,
                               const CefRefPtr<CefValue>& value, const std::string& error)
{
    if (!browser || !browser->GetMainFrame())
        return;

    CefRefPtr<CefProcessMessage> message = makeMessage(bridge::kTypeReply, 5);
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    args->SetInt(1, requestId);
    args->SetBool(2, ok);
    args->SetValue(3, value ? value : makeNullValue());
    args->SetString(4, CefString(error));

    browser->GetMainFrame()->SendProcessMessage(PID_BROWSER, message);
}

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32