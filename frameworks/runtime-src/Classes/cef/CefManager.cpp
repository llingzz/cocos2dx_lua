#include "CefManager.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include "CefRenderApp.h"

#include "CefWindowBrowser.h"
#include "CefSubProcess.h"

#include "cocos2d.h"
#include "base/CCEventCustom.h"
#include "base/CCEventDispatcher.h"
#include "base/ccUtils.h"

#include <windows.h>

#include <cstdlib>
#include <string>

#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_command_line.h"

USING_NS_CC;

namespace cocos2d {
namespace cefview {

namespace {

/** 宽字符路径转 UTF-8（CEF 的 CefString 以 UTF-8 解释 std::string）。 */
std::string wideToUtf8(const wchar_t* text)
{
    if (!text || !*text)
        return std::string();

    int length = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1)
        return std::string();

    std::string result((size_t)length - 1, '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, &result[0], length, nullptr, nullptr);
    return result;
}

/** 当前 exe 所在目录（不带结尾反斜杠），CEF 的运行时文件就放在这里。 */
std::string getModuleDir()
{
    wchar_t path[MAX_PATH * 2] = {0};
    DWORD length = ::GetModuleFileNameW(::GetModuleHandleW(nullptr), path, (DWORD)(MAX_PATH * 2));
    if (length == 0)
        return std::string(".");

    std::string full = wideToUtf8(path);
    size_t pos = full.find_last_of("\\/");
    if (pos == std::string::npos)
        return std::string(".");
    return full.substr(0, pos);
}

/** 浏览器进程与子进程共用的 CefApp。 */
class CocosCefApp : public CefApp
{
public:
    CocosCefApp() {}

    void OnBeforeCommandLineProcessing(const CefString& process_type,
                                       CefRefPtr<CefCommandLine> command_line) override
    {
        if (!process_type.empty())
            return;  // 子进程不需要改开关

        // 游戏窗口失焦时不要让 Chromium 降频，网页里的 JS 动画/倒计时才能继续跑。
        command_line->AppendSwitch("disable-background-timer-throttling");
        command_line->AppendSwitch("disable-renderer-backgrounding");
        command_line->AppendSwitch("disable-backgrounding-occluded-windows");
    }

    /**
     * 只有 render 进程会调用这里：返回注入 window.native 的 V8 桥。
     * （V8 API 只能在 render 进程使用，所以这部分实现放在 CefRenderApp 里。）
     */
    CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override
    {
        return CefRenderApp::getInstance();
    }

private:
    IMPLEMENT_REFCOUNTING(CocosCefApp);
    DISALLOW_COPY_AND_ASSIGN(CocosCefApp);
};

}  // namespace

CefManager* CefManager::_instance = nullptr;

CefManager* CefManager::getInstance()
{
    if (!_instance)
    {
        _instance = new CefManager();
    }
    return _instance;
}

CefManager::CefManager()
    : _initialized(false)
    , _shutdown(false)
    , _windowClosePending(false)
    , _allowWindowClose(false)
    , _pendingCloseWindow(nullptr)
    , _closeDeadline(0.0)
    , _spuriousClosePending(0)
    , _spuriousCloseDeadline(0.0)
    , _pumpListener(nullptr)
    , _removalListener(nullptr)
{
    _app = new CocosCefApp();
    _executableDir = getModuleDir();
}

CefManager::~CefManager()
{
    shutdown();
}

int CefManager::runSubProcess(void* hInstance)
{
    CefManager* manager = getInstance();

    CefMainArgs main_args((HINSTANCE)hInstance);
    // 主进程返回 -1；子进程返回后应立即退出（>= 0）。
    return CefExecuteProcess(main_args, manager->_app.get(), nullptr);
}

bool CefManager::initialize()
{
    if (_initialized)
        return true;
    if (_shutdown)
        return false;

    CefMainArgs main_args(::GetModuleHandleW(nullptr));

    CefSettings settings;
    settings.no_sandbox = true;
    settings.multi_threaded_message_loop = false;   // 由 cocos 主循环驱动
    settings.external_message_pump = false;
    settings.windowless_rendering_enabled = false;  // 原生窗口渲染（windowed）
    settings.command_line_args_disabled = false;
    settings.background_color = CefColorSetARGB(255, 255, 255, 255);

    // CEF 自身日志：默认 WARNING 级写到 exe 目录的 cef_debug.log（排障用）。
    // 不想看到这些日志（例如关闭时 Chromium 的 network service / Mojo 清理提示），
    // 设置环境变量 COCOS_CEF_LOG=0 即可完全关掉。
    bool logEnabled = true;
    if (const char* env = ::getenv("COCOS_CEF_LOG"))
    {
        if (env[0] == '0' || env[0] == 'n' || env[0] == 'N' || env[0] == 'o' || env[0] == 'O')
            logEnabled = false;
    }

    if (logEnabled)
    {
        settings.log_severity = LOGSEVERITY_WARNING;
        CefString(&settings.log_file) = _executableDir + "\\cef_debug.log";
    }
    else
    {
        settings.log_severity = LOGSEVERITY_DISABLE;
    }

    // 可选：开远程调试端口（COCOS_CEF_REMOTE_DEBUG=9222），用 Chrome 打开 chrome://inspect 连
    if (const char* port = ::getenv("COCOS_CEF_REMOTE_DEBUG"))
    {
        const int value = ::atoi(port);
        if (value > 0)
        {
            settings.remote_debugging_port = value;
            CCLOG("[cef] remote debugging enabled on port %d", value);
        }
    }

    // libcef.dll / *.pak / locales 与 exe 放在一起（见工程的 PostBuild 复制）。
    CefString(&settings.resources_dir_path) = _executableDir;
    CefString(&settings.locales_dir_path) = _executableDir + "\\locales";

    // 缓存目录放在 exe 同级（模拟器里是 simulator\win32，发布版是游戏目录）。
    std::string writable = _executableDir;
    if (writable.empty())
    {
        writable = FileUtils::getInstance()->getWritablePath();
    }
    if (!writable.empty() && writable[writable.size() - 1] != '\\' && writable[writable.size() - 1] != '/')
    {
        writable += "\\";
    }
    CefString(&settings.cache_path) = writable + "cef_cache";
    CefString(&settings.user_data_path) = writable + "cef_userdata";

    if (!CefInitialize(main_args, settings, _app.get(), nullptr))
    {
        CCLOG("[cef] CefInitialize failed: check libcef.dll, *.pak and locales next to the exe (%s)",
              _executableDir.c_str());
        return false;
    }

    _initialized = true;
    _shutdown = false;

    // 每帧驱动 CEF 的消息循环（必须在主线程）。
    _pumpListener = EventListenerCustom::create(
        Director::EVENT_BEFORE_UPDATE, [this](EventCustom*) { pumpMessageLoop(); });
    Director::getInstance()->getEventDispatcher()->addEventListenerWithFixedPriority(_pumpListener, 1000);

    // 浏览器关闭后把自绘节点从场景里摘掉：放在渲染之前（不在场景遍历过程中）执行。
    _removalListener = EventListenerCustom::create(
        Director::EVENT_AFTER_UPDATE, [this](EventCustom*) { flushPendingRemovals(); });
    Director::getInstance()->getEventDispatcher()->addEventListenerWithFixedPriority(_removalListener, 1000);

    std::atexit(&CefManager::exitHandler);

    CCLOG("[cef] initialized (windowed mode), runtime dir: %s", _executableDir.c_str());
    return true;
}

void CefManager::pumpMessageLoop()
{
    if (!_initialized || _shutdown)
        return;

    CefDoMessageLoopWork();

    // CEF 回调里不能同步发起导航（会和 renderer 的同步 IPC 互锁），统一在每帧这里执行。
    if (!_browsers.empty())
    {
        std::vector<ICefBrowser*> browsers = _browsers;
        for (size_t i = 0; i < browsers.size(); ++i)
        {
            if (browsers[i])
            {
                browsers[i]->flushDeferredWork();
            }
        }
    }

    // 两阶段关闭：上一轮拦住 WM_CLOSE 后在这里等浏览器真正关完，再重新发一次关闭消息。
    if (_windowClosePending)
    {
        const bool done = _browsers.empty();
        const bool timeout = (utils::gettime() > _closeDeadline);

        if (done || timeout)
        {
            _windowClosePending = false;
            _allowWindowClose = true;

            CCLOG("[cef] browsers closed (remaining=%d, timeout=%d), closing main window",
                  (int)_browsers.size(), timeout ? 1 : 0);

            if (_pendingCloseWindow)
            {
                ::PostMessageW((HWND)_pendingCloseWindow, WM_CLOSE, 0, 0);
            }
        }
    }
}

void CefManager::shutdown()
{
    if (!_initialized || _shutdown)
        return;

    _shutdown = true;

    closeAllBrowsers();

    // 给 CEF 一些时间走完 DoClose -> OnBeforeClose，再 CefShutdown。
    // 有窗口的浏览器需要 Win32 消息真正派发（CEF 会给自己创建的窗口发关闭消息），
    // 所以每轮除了 CefDoMessageLoopWork() 还要 PeekMessage/DispatchMessage。
    for (int i = 0; i < 3000 && !_browsers.empty(); ++i)
    {
        CefDoMessageLoopWork();

        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        ::Sleep(1);
    }

    for (int i = 0; i < 20; ++i)
    {
        // 让已关闭的浏览器的收尾任务（窗口销毁、renderer 退出通知）有机会跑完
        CefDoMessageLoopWork();

        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        ::Sleep(5);
    }

    CefShutdown();

    _initialized = false;
    _browsers.clear();
    _pendingRemovals.clear();

    CCLOG("[cef] shutdown");
}

void CefManager::exitHandler()
{
    if (_instance)
    {
        _instance->shutdown();
    }
}

void CefManager::noteBrowserCloseRequest(int count)
{
    if (count <= 0)
        return;

    _spuriousClosePending += count;
    _spuriousCloseDeadline = utils::gettime() + 3.0;
}

bool CefManager::consumeSpuriousWindowClose()
{
    if (_spuriousClosePending <= 0)
        return false;

    if (utils::gettime() > _spuriousCloseDeadline)
    {
        _spuriousClosePending = 0;
        return false;
    }

    --_spuriousClosePending;

    CCLOG("[cef] ignored WM_CLOSE triggered by browser close (pending=%d)", _spuriousClosePending);
    return true;
}

bool CefManager::onMainWindowClose(void* hwnd)
{
    if (!_initialized || _shutdown)
        return true;   // CEF 没起来，直接放行

    if (_allowWindowClose)
        return true;   // 第二阶段：浏览器都关完了，正常关闭

    if (_browsers.empty())
    {
        _allowWindowClose = true;
        return true;
    }

    // 嵌入模式：浏览器窗口是主窗口的子窗口，只有父窗口销毁后才走得完关闭流程，
    // 在这里等是白等；直接发起关闭并放行（节点侧已经做了防悬垂回调的处理）。
    bool hasPopup = false;
    for (size_t i = 0; i < _browsers.size(); ++i)
    {
        if (_browsers[i] && !_browsers[i]->isEmbeddedWindow())
        {
            hasPopup = true;
            break;
        }
    }

    if (!hasPopup)
    {
        CCLOG("[cef] main window closing: %d embedded browser(s) will close with the window",
              (int)_browsers.size());
        closeAllBrowsers();
        _allowWindowClose = true;
        return true;
    }

    if (!_windowClosePending)
    {
        _windowClosePending = true;
        _pendingCloseWindow = hwnd;
        _closeDeadline = utils::gettime() + 2.0;   // 弹窗正常几十毫秒就关完，2s 兜底

        CCLOG("[cef] main window closing: closing %d browser(s) first", (int)_browsers.size());
        closeAllBrowsers();
    }

    // 先拦住这次 WM_CLOSE，等 pumpMessageLoop() 确认浏览器都关完再重发一次
    return false;
}

int runSubProcess(void* hInstance)
{
    return CefManager::runSubProcess(hInstance);
}

void CefManager::registerBrowser(ICefBrowser* browser)
{
    if (!browser)
        return;

    for (size_t i = 0; i < _browsers.size(); ++i)
    {
        if (_browsers[i] == browser)
            return;
    }
    _browsers.push_back(browser);
}

void CefManager::unregisterBrowser(ICefBrowser* browser)
{
    for (auto it = _browsers.begin(); it != _browsers.end(); ++it)
    {
        if (*it == browser)
        {
            _browsers.erase(it);
            return;
        }
    }
}

void CefManager::deferRemoveFromParent(cocos2d::Node* node)
{
    if (!node)
        return;

    for (size_t i = 0; i < _pendingRemovals.size(); ++i)
    {
        if (_pendingRemovals[i] == node)
            return;
    }

    node->retain();
    _pendingRemovals.push_back(node);
}

void CefManager::flushPendingRemovals()
{
    if (_pendingRemovals.empty())
        return;

    std::vector<cocos2d::Node*> nodes;
    nodes.swap(_pendingRemovals);

    for (size_t i = 0; i < nodes.size(); ++i)
    {
        if (nodes[i])
        {
            if (nodes[i]->getParent())
            {
                nodes[i]->removeFromParent();
            }
            nodes[i]->release();
        }
    }
}

void CefManager::closeAllBrowsers()
{
    // 复制一份，close() 里可能会触发 unregisterBrowser()
    std::vector<ICefBrowser*> browsers = _browsers;
    for (size_t i = 0; i < browsers.size(); ++i)
    {
        if (browsers[i])
        {
            browsers[i]->closeForShutdown();
        }
    }
}

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32
