#pragma once

#include "cocos2d.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include <string>
#include <vector>

#include "CefBrowserApi.h"
#include "include/cef_app.h"

namespace cocos2d {
namespace cefview {

/**
 * CEF 进程级管理：初始化 / 消息泵 / 关闭。
 *
 *  - runSubProcess() 必须在 WinMain 第一行调用，CEF 会用它派生 renderer/gpu 等子进程；
 *  - initialize() 延迟到第一次创建浏览器时才调用；
 *  - 使用 external message loop（multi_threaded_message_loop=false），
 *    每帧由 cocos2d-x 的 EVENT_BEFORE_UPDATE 驱动 CefDoMessageLoopWork()。
 *
 * 渲染方式：windowed（windowless_rendering_enabled = false）。
 * 网页由 CEF 自己创建的原生窗口渲染，两种形态（独立弹窗 / 游戏窗口的子窗口）
 * 都在同一个进程里共存，互不影响，也不涉及任何离屏贴图。
 */
class CefManager
{
public:
    static CefManager* getInstance();

    /**
     * 必须在 WinMain 的最开始调用。
     * 返回 >= 0 表示当前进程是被 CEF 拉起来的子进程（renderer/gpu/utility…），
     * 调用方应立即用该返回值退出 WinMain。
     */
    static int runSubProcess(void* hInstance);

    /** 初始化 CEF（可重复调用）。 */
    bool initialize();

    /** 关闭所有浏览器并 CefShutdown（进程退出时由 atexit 调用）。 */
    void shutdown();

    /**
     * 主窗口收到 WM_CLOSE 时调用（两阶段关闭）：
     *
     *  - 还有浏览器：先把它们全部关掉并拦住这次关闭（返回 false），
     *    等浏览器真正关完后由 pumpMessageLoop() 重新发一次 WM_CLOSE；
     *  - 没有浏览器/已经放行：返回 true，窗口正常关闭。
     *
     * 这样 CEF 的浏览器（尤其嵌入模式下挂在主窗口里的子窗口）总是在窗口还活着的时候
     * 走完 DoClose -> OnBeforeClose，不会出现「窗口先没了、CEF 再强杀子进程」的日志/异常。
     *
     * @param hwnd 主窗口句柄
     * @return true = 允许关闭；false = 先别关（稍后自动重发 WM_CLOSE）
     */
    bool onMainWindowClose(void* hwnd);

    /**
     * 记录一次「我们自己要关浏览器了」。
     *
     * CEF 关闭 windowed 浏览器时会向父窗口补发一条 WM_CLOSE；
     * 嵌入模式的浏览器窗口就是游戏主窗口的子窗口，于是这条消息会打到主窗口上，
     * 表现成「网页一 close()、整个游戏跟着退出」。
     * close() 之前登记一次，WM_CLOSE 到来时用 consumeSpuriousWindowClose() 吞掉。
     *
     * @param count 预计会收到几条（默认 1）
     */
    void noteBrowserCloseRequest(int count = 1);

    /** WM_CLOSE 里先问：这条是不是刚关浏览器带出来的？是则吞掉（返回 true）。 */
    bool consumeSpuriousWindowClose();

    bool isInitialized() const { return _initialized; }

    /** 进程退出流程中（此时不能再回调 Lua）。 */
    bool isShuttingDown() const { return _shutdown; }

    /** 每帧驱动 CEF 的消息循环，并执行延迟导航。 */
    void pumpMessageLoop();

    void registerBrowser(ICefBrowser* browser);
    void unregisterBrowser(ICefBrowser* browser);
    size_t getBrowserCount() const { return _browsers.size(); }

    void closeAllBrowsers();

    /**
     * 在安全时机（渲染之前、场景遍历之外）把节点从父节点摘掉。
     */
    void deferRemoveFromParent(cocos2d::Node* node);

    const std::string& getExecutableDir() const { return _executableDir; }

    CefRefPtr<CefApp> getApp() const { return _app; }

private:
    CefManager();
    ~CefManager();

    static void exitHandler();
    void flushPendingRemovals();

private:
    CefRefPtr<CefApp> _app;
    bool _initialized;
    bool _shutdown;
    bool _windowClosePending;   // 正在等浏览器关完再关窗口
    bool _allowWindowClose;     // 已放行，下次 WM_CLOSE 直接过
    void* _pendingCloseWindow;
    double _closeDeadline;      // 兜底超时（秒），避免页面卡住时窗口关不掉
    int _spuriousClosePending;  // 预计会被 CEF 带出来的 WM_CLOSE 条数
    double _spuriousCloseDeadline;
    std::string _executableDir;
    std::vector<ICefBrowser*> _browsers;
    std::vector<cocos2d::Node*> _pendingRemovals;
    cocos2d::EventListenerCustom* _pumpListener;
    cocos2d::EventListenerCustom* _removalListener;

    static CefManager* _instance;
};

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32
