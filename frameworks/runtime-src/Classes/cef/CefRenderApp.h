#pragma once

#include "cocos2d.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include <map>
#include <set>
#include <string>
#include <vector>

#include "include/cef_app.h"
#include "include/cef_render_process_handler.h"
#include "include/cef_v8.h"

namespace cocos2d {
namespace cefview {

/**
 * render 进程侧的 CefApp：负责把 window.native 这个 JS 对象注入每个上下文。
 *
 * 为什么必须在 render 进程：CEF 的 V8 API（CefV8Value / CefV8Handler / CefV8Context）
 * 只有在 render 进程里才有效。浏览器进程通过 CefProcessMessage 和这里通信。
 *
 * 注入的 JS API：
 *   native.call(name, argsArray) -> Promise   // 调 C++/Lua 注册的函数，返回其返回值
 *   native.callRaw(name, argsArray, onOk, onErr)  // 底层回调式
 *   native.has(name) -> bool
 *   native.names() -> string[]
 *   native.<name>(...args)                    // 每个已注册函数的快捷方式（无返回值）
 *
 * C++ -> JS 方向见 CefWindowBrowser::callJS()。
 */
class CefRenderApp : public CefApp, public CefRenderProcessHandler
{
public:
    static CefRefPtr<CefRenderApp> getInstance();

    // ---------------- CefApp ----------------
    CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }

    // ---------------- CefRenderProcessHandler ----------------
    void OnContextCreated(CefRefPtr<CefBrowser> browser,
                          CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefV8Context> context) override;

    void OnContextReleased(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefV8Context> context) override;

    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  CefProcessId source_process,
                                  CefRefPtr<CefProcessMessage> message) override;

    // ---------------- 供 NativeHandler 使用（内部接口） ----------------
    /** JS 调用 C++ 函数：发给浏览器进程，返回值异步回填。 */
    void sendCall(int browserId, const std::string& name, const CefV8ValueList& args,
                  const CefRefPtr<CefV8Context>& context,
                  const CefRefPtr<CefV8Value>& onOk,
                  const CefRefPtr<CefV8Value>& onErr);

    /** 当前浏览器已注册的函数名（由浏览器进程下发）。 */
    std::vector<std::string> getFunctionNames(int browserId) const;

    /** JS -> CefValue 转换（供 handler 复用）。 */
    static CefRefPtr<CefValue> v8ToCefValue(const CefRefPtr<CefV8Value>& value);
    static CefRefPtr<CefV8Value> cefValueToV8(const CefRefPtr<CefValue>& value);

private:
    CefRenderApp();

    void installBridge(int browserId, const CefRefPtr<CefV8Context>& context);
    void applyRegistry(int browserId, const std::vector<std::string>& names);
    void markBridgeReady(int browserId);
    void handleResult(const CefRefPtr<CefProcessMessage>& message);
    void handleInvoke(CefRefPtr<CefBrowser> browser, const CefRefPtr<CefProcessMessage>& message);
    void replyInvoke(CefRefPtr<CefBrowser> browser, int requestId, bool ok,
                     const CefRefPtr<CefValue>& value, const std::string& error);

    struct PendingCall
    {
        CefRefPtr<CefV8Context> context;
        CefRefPtr<CefV8Value> onOk;
        CefRefPtr<CefV8Value> onErr;
    };

    struct BrowserState
    {
        CefRefPtr<CefV8Context> context;
        CefRefPtr<CefV8Value> nativeObject;
        std::set<std::string> names;
        /** 由我们注入到 window 上的同名全局函数（注销/换页时清掉） */
        std::set<std::string> aliases;
    };

    std::map<int, BrowserState> _browsers;
    std::map<int, PendingCall> _pending;
    int _nextRequestId;

    IMPLEMENT_REFCOUNTING(CefRenderApp);
    DISALLOW_COPY_AND_ASSIGN(CefRenderApp);
};

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32
