#pragma once

#include "cocos2d.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include <functional>
#include <map>
#include <memory>
#include <string>

#include "include/cef_values.h"

namespace cocos2d {
namespace cefview {

class CefWindowBrowser;

/**
 * Lua 层统一入口：cc.CefBrowserView。
 *
 * 两种窗口形态（都是 CEF 原生渲染，不需要离屏渲染）：
 *
 *   mode = "popup"    独立弹出窗口（有标题栏，浮在游戏窗口上，居中显示）
 *   mode = "embedded" 游戏主窗口的 **子窗口**（WS_CHILD），贴在 cocos 主窗口上，
 *                     位置/大小每帧跟随本节点，看起来就是游戏里的一层原生 UI
 *
 * 嵌入模式用法（本节点要进场景树）：
 *   local web = cc.CefBrowserView:create(url, 900, 560, { mode = "embedded" })
 *   web:setPosition(100, 60)
 *   layer:addChild(web)           -- 位置/缩放/显隐都会同步到子窗口
 *
 * 弹窗模式：
 *   local web = cc.CefBrowserView:create(url, 1100, 760, { mode = "popup", title = "标题" })
 *
 * 嵌入模式的固有限制：Win32 子窗口永远画在父窗口 GL 内容之上，
 * 所以 cocos 其它节点盖不住网页区域，也不能旋转/任意形状裁剪。
 */
class CefBrowserView : public cocos2d::Node
{
public:
    typedef std::function<void(const std::string&)> EventHandler;

    enum WindowMode
    {
        MODE_POPUP = 0,
        MODE_EMBEDDED = 1
    };

    static CefBrowserView* create(const std::string& url, int width, int height,
                                  WindowMode mode, const std::string& title);

    bool init(const std::string& url, int width, int height, WindowMode mode,
              const std::string& title);

    WindowMode getMode() const { return _mode; }
    bool isEmbedded() const { return _mode == MODE_EMBEDDED; }
    bool isAlive() const;

    // ---------------- 通用 ----------------
    void loadURL(const std::string& url);
    void loadHTMLString(const std::string& html, const std::string& baseUrl = "");
    void reload();
    void stopLoading();
    void goBack();
    void goForward();
    bool canGoBack();
    bool canGoForward();
    bool isLoading();
    std::string getURL();
    std::string getTitle();
    void evaluateJS(const std::string& js);
    void setZoomLevel(double level);
    double getZoomLevel();
    void close();

    // ---------------- 窗口 ----------------
    void setWindowSize(int width, int height);
    void getWindowSize(int& width, int& height);
    /** 弹窗：屏幕坐标；嵌入：相对游戏窗口客户区的坐标（一般不需要手动调，跟随节点即可） */
    void setWindowPosition(int x, int y);
    void centerOnWindow();
    void show(bool visible);
    void focus();
    void setWindowTitle(const std::string& title);
    void* getWindowHandle();
    /** 嵌入模式：当前子窗口客户区矩形（相对游戏窗口客户区，左上角原点） */
    void getEmbeddedRect(int& x, int& y, int& width, int& height);

    // ---------------- 事件 ----------------
    void addEventListener(const std::string& name, const EventHandler& handler);
    void removeEventListener(const std::string& name);

    // ---------------- JS <-> C++ 桥 ----------------
    typedef std::function<CefRefPtr<CefValue>(const CefRefPtr<CefListValue>& args)> NativeFunction;
    typedef std::function<void(bool ok, const CefRefPtr<CefValue>& value, const std::string& error)>
        JSCallCallback;

    /** 注册 JS 可调用的函数（JS: native.call("name", [...]) 或直接 name(...)）。 */
    void registerNativeFunction(const std::string& name, const NativeFunction& fn);
    void unregisterNativeFunction(const std::string& name);
    /** C++ 调用 JS 的 window.<name>(...)。 */
    void callJS(const std::string& name, const CefRefPtr<CefListValue>& args,
                const JSCallCallback& callback);
    bool isBridgeReady() const;

    // ---------------- 开发者工具 ----------------
    void showDevTools();
    void closeDevTools();
    bool isDevToolsOpened() const;

    // ---------------- Node ----------------
    void update(float delta) override;
    void setContentSize(const cocos2d::Size& contentSize) override;
    void setVisible(bool visible) override;
    void onEnter() override;
    void onExit() override;

    /**
     * 从父节点移除时一并关闭浏览器。
     * 弹窗模式返回的节点通常根本没加进场景（它不参与渲染），单独调用也会走到这里；
     * 这样「把组件从节点树上摘掉」在两种模式下语义一致：窗口跟着消失。
     */
    void removeFromParent() override;
    void removeFromParentAndCleanup(bool cleanup) override;

    /** 供绑定层做回调保护：节点销毁后其存活标记变 false。 */
    std::shared_ptr<bool> getAliveToken() const { return _alive; }

    /** 绑定层用：节点销毁前回调，用来释放 Lua 侧资源（registerFunction 注册的引用等）。 */
    void setDestroyCallback(const std::function<void()>& callback) { _destroyCallback = callback; }

    CefBrowserView();
    virtual ~CefBrowserView();

private:
    void registerEventForwarding();
    void removeForwardedListeners();
    void dispatch(const std::string& name, const std::string& value);
    void syncEmbeddedWindow();
    bool isNodeVisibleInTree() const;
    void closeOnDetach();

private:
    WindowMode _mode;
    CefWindowBrowser* _native;
    /** 转发给 CEF 的 lambda 共享这个标记：本节点析构后就不再回调，避免野指针。 */
    std::shared_ptr<bool> _alive;
    std::function<void()> _destroyCallback;
    std::map<std::string, EventHandler> _handlers;
};

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32
