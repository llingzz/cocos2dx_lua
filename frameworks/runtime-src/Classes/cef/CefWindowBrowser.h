#pragma once

#include "cocos2d.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include "CefBrowserApi.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "include/cef_base.h"
#include "include/cef_process_message.h"
#include "include/cef_values.h"

namespace cocos2d {
namespace cefview {

class CefWindowBrowserImpl;

/**
 * 原生窗口版 CEF 浏览器（windowed 模式），支持两种窗口形态：
 *
 *  - MODE_POPUP   ：独立的弹出窗口（有标题栏/边框，浮在游戏窗口之上，居中显示）；
 *  - MODE_EMBEDDED：**游戏主窗口的子窗口**（WS_CHILD），贴在 cocos 主窗口上，
 *                   位置/大小由 CefBrowserView 节点每帧同步，看起来就像游戏内的一层 UI。
 *
 * 两种形态都是 Chromium 原生渲染、原生输入（鼠标/键盘/输入法/右键菜单），
 * 都不需要离屏渲染，同一个进程里可以同时使用（windowless_rendering_enabled = false）。
 *
 * 嵌入模式的限制（Win32 子窗口固有）：子窗口永远画在父窗口 GL 内容之上，
 * 所以 cocos 的其它节点无法覆盖在网页区域上面；也不能被旋转/任意形状裁剪。
 */
class CefWindowBrowser : public cocos2d::Ref, public ICefBrowser
{
public:
    typedef std::function<void(const std::string&)> EventHandler;

    enum WindowMode
    {
        MODE_POPUP = 0,
        MODE_EMBEDDED = 1
    };

    /**
     * @param url     初始地址（空字符串则加载 about:blank）
     * @param width   宽（像素，嵌入模式是子窗口客户区宽）
     * @param height  高（像素）
     * @param title   窗口标题（仅弹窗模式）
     * @param mode    窗口形态
     */
    static CefWindowBrowser* create(const std::string& url, int width, int height,
                                    const std::string& title, WindowMode mode);

    bool init(const std::string& url, int width, int height, const std::string& title, WindowMode mode);

    WindowMode getWindowMode() const { return _mode; }
    bool isEmbedded() const { return _mode == MODE_EMBEDDED; }

    bool isAlive() const { return _browserAlive; }
    bool isClosed() const { return _closed; }

    // 导航
    void loadURL(const std::string& url);
    void loadHTMLString(const std::string& html, const std::string& baseUrl = "");
    void reload();
    void stopLoading();
    void goBack();
    void goForward();
    bool canGoBack();
    bool canGoForward();
    bool isLoading() const { return _loading; }
    std::string getURL() const { return _url; }
    std::string getTitle() const { return _title; }
    void evaluateJS(const std::string& js);
    void setZoomLevel(double level);
    double getZoomLevel();

    // 窗口
    void setWindowSize(int width, int height);
    void getWindowSize(int& width, int& height);
    /** 弹窗模式：屏幕坐标；嵌入模式：相对游戏窗口客户区的坐标 */
    void setWindowPosition(int x, int y);
    /** 嵌入模式专用：一次性设置客户区矩形（相对游戏窗口客户区，左上角原点） */
    void setEmbeddedRect(int x, int y, int width, int height);
    void getEmbeddedRect(int& x, int& y, int& width, int& height);
    void centerOnWindow();
    void show(bool visible);
    void focus();
    void setWindowTitle(const std::string& title);
    void* getWindowHandle();

    // 关闭（会触发 closed 事件）
    void close();

    /** 执行 CEF 回调里被延迟的导航（由 CefManager 每帧驱动）。 */
    void flushDeferredWork() override;

    /** ICefBrowser：进程退出时关闭。 */
    void closeForShutdown() override { close(); }

    /** ICefBrowser：嵌在游戏窗口里的子窗口。 */
    bool isEmbeddedWindow() const override { return _mode == MODE_EMBEDDED; }

    void addEventListener(const std::string& name, const EventHandler& handler);
    void removeEventListener(const std::string& name);

    // ---------------- JS <-> C++ 桥（render 进程注入 window.native） ----------------

    /**
     * 注册一个 JS 可调用的函数：JS 里 native.call("name", [...]) 会回调到这里。
     * @param fn 收到参数列表，返回一个 CefValue（会转成 JS 值回给 Promise）
     */
    typedef std::function<CefRefPtr<CefValue>(const CefRefPtr<CefListValue>& args)> NativeFunction;
    void registerNativeFunction(const std::string& name, const NativeFunction& fn);
    void unregisterNativeFunction(const std::string& name);
    bool hasNativeFunction(const std::string& name) const;

    /**
     * C++ 调用 JS 函数（window.<name>）。
     * @param callback 可选，拿到 JS 的返回值 / 错误
     */
    typedef std::function<void(bool ok, const CefRefPtr<CefValue>& value, const std::string& error)>
        JSCallCallback;
    void callJS(const std::string& name, const CefRefPtr<CefListValue>& args,
                const JSCallCallback& callback);

    /** render 进程是否已经注入好 window.native（每次页面加载完都会重新就绪）。 */
    bool isBridgeReady() const { return _bridgeReady; }

    // ---------------- 开发者工具（DevTools） ----------------

    /** 打开开发者窗口（独立窗口，F12 / Ctrl+Shift+I 也会走这里）。 */
    void showDevTools();

    /** 关闭开发者窗口。 */
    void closeDevTools();

    bool isDevToolsOpened() const { return _devToolsOpened; }

    /** DevTools 窗口自己关掉时由它的 CefClient 回调。 */
    void onDevToolsClosed();

    // 供 CefWindowBrowserImpl 转发消息
    void onBridgeReady();
    void onNativeCall(int requestId, const std::string& name, const CefRefPtr<CefListValue>& args);
    void onJSCallReply(int requestId, bool ok, const CefRefPtr<CefValue>& value,
                       const std::string& error);

    // 供 CefWindowBrowserImpl 回调
    void onBrowserCreated();
    void onBrowserClosed();
    void onLoadStart(const std::string& url);
    void onLoadEnd(const std::string& url, int httpStatus);
    void onLoadError(const std::string& url, const std::string& errorText, int errorCode);
    void onLoadingStateChange(bool isLoading);
    void onTitleChange(const std::string& title);
    void onAddressChange(const std::string& url);
    void onConsoleMessage(const std::string& message);
    void onCustomScheme(const std::string& url);
    void onPopupBlocked(const std::string& url);
    void onJSDialog(const std::string& message);
    void onRenderProcessTerminated(int status);

    CefWindowBrowser();
    virtual ~CefWindowBrowser();

private:
    void dispatch(const std::string& name, const std::string& value);
    void sendRegistry();
    CefRefPtr<CefProcessMessage> makeBridgeMessage(const char* type, int argCount);

    CefRefPtr<CefWindowBrowserImpl> _impl;

    WindowMode _mode;
    bool _browserAlive;
    bool _closed;
    bool _loading;
    bool _visible;
    std::string _url;
    std::string _title;
    int _width;
    int _height;
    int _embeddedX;
    int _embeddedY;
    std::string _pendingUrl;
    std::string _pendingHtml;
    std::string _pendingBaseUrl;

    std::map<std::string, EventHandler> _handlers;

    // JS <-> C++ 桥
    std::map<std::string, NativeFunction> _nativeFunctions;
    std::map<int, JSCallCallback> _pendingJSCalls;
    int _nextJSCallId;
    bool _bridgeReady;

    // DevTools
    bool _devToolsOpened;
    /** 共享存活标记：DevTools 的 CefClient 可能比本对象活得久。 */
    std::shared_ptr<bool> _alive;
};

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32
