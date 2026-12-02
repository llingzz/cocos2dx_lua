#include "CefWindowBrowser.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include "CefBridge.h"
#include "CefManager.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include <windows.h>

#include "cocos2d.h"
#include "platform/desktop/CCGLViewImpl-desktop.h"

#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_dialog_handler.h"
#include "include/cef_display_handler.h"
#include "include/cef_frame.h"
#include "include/cef_jsdialog_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_request.h"
#include "include/cef_request_handler.h"

USING_NS_CC;

namespace cocos2d {
namespace cefview {

namespace {

/** 游戏主窗口（弹窗模式作为 owner，嵌入模式作为父窗口）。 */
HWND getGameWindow()
{
    auto glview = Director::getInstance()->getOpenGLView();
    if (!glview)
        return nullptr;

    GLViewImpl* impl = dynamic_cast<GLViewImpl*>(glview);
    return impl ? impl->getWin32Window() : nullptr;
}

std::wstring utf8ToWide(const std::string& text)
{
    if (text.empty())
        return std::wstring();

    int length = ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    if (length <= 0)
        return std::wstring();

    std::wstring result((size_t)length, L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), &result[0], length);
    return result;
}

}  // namespace

// ---------------------------------------------------------------------------
// CEF 回调实现（windowed 模式：不需要 CefRenderHandler）
// ---------------------------------------------------------------------------

/**
 * 开发者窗口的 CefClient：只需要知道它被关掉了（用来复位 _devToolsOpened）。
 */
class DevToolsClient : public CefClient, public CefLifeSpanHandler
{
public:
    DevToolsClient(CefWindowBrowser* owner, const std::shared_ptr<bool>& alive)
        : _owner(owner)
        , _alive(alive)
    {
    }

    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }

    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override
    {
        if (_owner && _alive && *_alive)
        {
            _owner->onDevToolsClosed();
        }
        _owner = nullptr;
    }

private:
    CefWindowBrowser* _owner;
    std::shared_ptr<bool> _alive;

    IMPLEMENT_REFCOUNTING(DevToolsClient);
    DISALLOW_COPY_AND_ASSIGN(DevToolsClient);
};

class CefWindowBrowserImpl : public CefClient,
                             public CefLifeSpanHandler,
                             public CefLoadHandler,
                             public CefDisplayHandler,
                             public CefRequestHandler,
                             public CefJSDialogHandler,
                             public CefDialogHandler
{
public:
    explicit CefWindowBrowserImpl(CefWindowBrowser* owner)
        : _owner(owner)
        , _closing(false)
        , _deferredReload(false)
        , _rendererCrashes(0)
    {
    }

    void detachOwner() { _owner = nullptr; }

    CefRefPtr<CefBrowser> getBrowser() const { return _browser; }

    /** 执行回调里被延迟的导航（由 CefManager 每帧调用）。 */
    void flushDeferredWork()
    {
        if (!_browser || !_browser->GetMainFrame())
        {
            _deferredUrl.clear();
            _deferredHtml.clear();
            _deferredBaseUrl.clear();
            _deferredReload = false;
            return;
        }

        if (!_deferredHtml.empty())
        {
            const std::string html = _deferredHtml;
            const std::string baseUrl = _deferredBaseUrl;
            _deferredHtml.clear();
            _deferredBaseUrl.clear();
            _browser->GetMainFrame()->LoadString(CefString(html), CefString(baseUrl));
            return;
        }

        if (!_deferredUrl.empty())
        {
            const std::string url = _deferredUrl;
            _deferredUrl.clear();
            _browser->GetMainFrame()->LoadURL(CefString(url));
            return;
        }

        if (_deferredReload)
        {
            _deferredReload = false;
            _browser->Reload();
        }
    }

    // CefClient
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
    CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
    CefRefPtr<CefDialogHandler> GetDialogHandler() override { return this; }

    /** render 进程的 JS 桥消息（window.native 调用 / callJS 回值）。 */
    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  CefProcessId source_process,
                                  CefRefPtr<CefProcessMessage> message) override
    {
        if (!_owner || !message || message->GetName() != bridge::kMessageName)
            return false;

        CefRefPtr<CefListValue> args = message->GetArgumentList();
        if (!args || args->GetSize() < 1)
            return true;

        const std::string type = args->GetString(0).ToString();

        if (type == bridge::kTypeHello)
        {
            _owner->onBridgeReady();
            return true;
        }

        if (type == bridge::kTypeCall && args->GetSize() >= 4)
        {
            _owner->onNativeCall(args->GetInt(1), args->GetString(2).ToString(), args->GetList(3));
            return true;
        }

        if (type == bridge::kTypeReply && args->GetSize() >= 5)
        {
            _owner->onJSCallReply(args->GetInt(1), args->GetBool(2), args->GetValue(3),
                                  args->GetString(4).ToString());
            return true;
        }

        if (type == bridge::kTypeDevTools)
        {
            _owner->showDevTools();
            return true;
        }

        if (type == bridge::kTypeCloseDevTools)
        {
            _owner->closeDevTools();
            return true;
        }

        return true;
    }

    // CefLifeSpanHandler
    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override
    {
        _browser = browser;
        _closing = false;
        if (_owner)
        {
            _owner->onBrowserCreated();
        }
    }

    bool DoClose(CefRefPtr<CefBrowser> browser) override
    {
        // 用户关掉窗口，或者我们调了 CloseBrowser：走默认关闭流程。
        _closing = true;
        return false;
    }

    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override
    {
        _browser = nullptr;
        _closing = true;
        if (_owner)
        {
            _owner->onBrowserClosed();
        }
    }

    bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       const CefString& target_url,
                       const CefString& target_frame_name,
                       CefLifeSpanHandler::WindowOpenDisposition target_disposition,
                       bool user_gesture,
                       const CefPopupFeatures& popupFeatures,
                       CefWindowInfo& windowInfo,
                       CefRefPtr<CefClient>& client,
                       CefBrowserSettings& settings,
                       CefRefPtr<CefDictionaryValue>& extra_info,
                       bool* no_javascript_access) override
    {
        // 不额外弹新窗口（弹出来没人管生命周期），直接在当前窗口打开。
        // 导航延迟到下一帧，避免和 renderer 的同步 IPC 互锁。
        const std::string url = target_url.ToString();
        if (!url.empty())
        {
            if (_owner)
            {
                _owner->onPopupBlocked(url);
            }
            _deferredUrl = url;
            _deferredHtml.clear();
            _deferredBaseUrl.clear();
        }
        return true;
    }

    // CefLoadHandler
    void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                              bool isLoading,
                              bool canGoBack,
                              bool canGoForward) override
    {
        if (_owner)
        {
            _owner->onLoadingStateChange(isLoading);
        }
    }

    void OnLoadStart(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     TransitionType transition_type) override
    {
        if (_owner && frame && frame->IsMain())
        {
            _owner->onLoadStart(frame->GetURL().ToString());
        }
    }

    void OnLoadEnd(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   int httpStatusCode) override
    {
        if (_owner && frame && frame->IsMain())
        {
            _rendererCrashes = 0;
            _owner->onLoadEnd(frame->GetURL().ToString(), httpStatusCode);
        }
    }

    void OnLoadError(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     ErrorCode errorCode,
                     const CefString& errorText,
                     const CefString& failedUrl) override
    {
        if (!_owner || !frame || !frame->IsMain())
            return;

        if (errorCode == ERR_ABORTED)
            return;

        _owner->onLoadError(failedUrl.ToString(), errorText.ToString(), (int)errorCode);

        const std::string failed = failedUrl.ToString();
        if (failed == _lastErrorUrl)
            return;  // 同一个 URL 只刷一次错误页，避免死循环

        _lastErrorUrl = failed;
        _deferredHtml =
            "<html><head><meta charset=\"utf-8\"><style>"
            "body{margin:0;background:#2b2f36;color:#e6e6e6;font-family:Segoe UI,sans-serif;"
            "display:flex;align-items:center;justify-content:center;height:100vh;}"
            ".box{text-align:center;max-width:80%;}.code{color:#ff8a65;font-size:14px;margin-top:12px;}"
            "</style></head><body><div class=\"box\"><h2>load failed</h2><p>" +
            failed + "</p><p class=\"code\">" + errorText.ToString() + " (" +
            std::to_string((int)errorCode) + ")</p></div></body></html>";
        _deferredBaseUrl = failed;
    }

    // CefDisplayHandler
    void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) override
    {
        if (_owner)
        {
            _owner->onTitleChange(title.ToString());
        }
    }

    void OnAddressChange(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefFrame> frame,
                         const CefString& url) override
    {
        if (_owner && frame && frame->IsMain())
        {
            _owner->onAddressChange(url.ToString());
        }
    }

    bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                          cef_log_severity_t level,
                          const CefString& message,
                          const CefString& source,
                          int line) override
    {
        if (_owner)
        {
            _owner->onConsoleMessage(message.ToString());
        }
        return true;
    }

    // CefRequestHandler
    bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefRequest> request,
                        bool user_gesture,
                        bool is_redirect) override
    {
        if (!_owner || !request)
            return false;

        const std::string url = request->GetURL().ToString();
        const size_t pos = url.find(':');
        if (pos != std::string::npos && pos > 0)
        {
            const std::string scheme = url.substr(0, pos);
            if (scheme == "cef2lua" || scheme == "lua")
            {
                _owner->onCustomScheme(url);
                return true;
            }
        }
        return false;
    }

    void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                  TerminationStatus status) override
    {
        ++_rendererCrashes;
        CCLOG("[cef] render process terminated, status=%d (count=%d)", (int)status, _rendererCrashes);
        if (_owner)
        {
            _owner->onRenderProcessTerminated((int)status);
        }
        if (_rendererCrashes <= 3)
        {
            _deferredReload = true;
        }
    }

    // CefJSDialogHandler：不弹原生模态框（会阻塞消息循环），自动应答
    bool OnJSDialog(CefRefPtr<CefBrowser> browser,
                    const CefString& origin_url,
                    JSDialogType dialog_type,
                    const CefString& message_text,
                    const CefString& default_prompt_text,
                    CefRefPtr<CefJSDialogCallback> callback,
                    bool& suppress_message) override
    {
        const std::string message = message_text.ToString();
        CCLOG("[cef] js dialog type=%d message=%s", (int)dialog_type, message.c_str());

        if (_owner)
        {
            _owner->onJSDialog(message);
        }

        if (callback)
        {
            const bool ok = (dialog_type == JSDIALOGTYPE_ALERT);
            callback->Continue(ok, CefString());
        }
        return true;
    }

    bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser,
                              const CefString& message_text,
                              bool is_reload,
                              CefRefPtr<CefJSDialogCallback> callback) override
    {
        if (callback)
        {
            callback->Continue(true, CefString());
        }
        return true;
    }

    // CefDialogHandler：文件选择框直接取消，避免原生模态框
    bool OnFileDialog(CefRefPtr<CefBrowser> browser,
                      FileDialogMode mode,
                      const CefString& title,
                      const CefString& default_file_path,
                      const std::vector<CefString>& accept_filters,
                      int selected_accept_filter,
                      CefRefPtr<CefFileDialogCallback> callback) override
    {
        CCLOG("[cef] file dialog requested, cancelled");
        if (callback)
        {
            callback->Cancel();
        }
        return true;
    }

private:
    CefWindowBrowser* _owner;
    CefRefPtr<CefBrowser> _browser;
    bool _closing;

    std::string _deferredUrl;
    std::string _deferredHtml;
    std::string _deferredBaseUrl;
    bool _deferredReload;
    std::string _lastErrorUrl;
    int _rendererCrashes;

    IMPLEMENT_REFCOUNTING(CefWindowBrowserImpl);
    DISALLOW_COPY_AND_ASSIGN(CefWindowBrowserImpl);
};

// ---------------------------------------------------------------------------
// CefWindowBrowser
// ---------------------------------------------------------------------------

CefWindowBrowser::CefWindowBrowser()
    : _mode(MODE_POPUP)
    , _browserAlive(false)
    , _closed(false)
    , _loading(false)
    , _visible(true)
    , _width(0)
    , _height(0)
    , _embeddedX(0)
    , _embeddedY(0)
    , _nextJSCallId(1)
    , _bridgeReady(false)
    , _devToolsOpened(false)
    , _alive(std::make_shared<bool>(true))
{
}

CefWindowBrowser::~CefWindowBrowser()
{
    if (_alive)
    {
        *_alive = false;  // DevTools 的 client 可能还在，别回调用悬垂指针
    }

    if (_impl)
    {
        _impl->detachOwner();
        CefRefPtr<CefBrowser> browser = _impl->getBrowser();
        if (browser)
        {
            browser->GetHost()->CloseBrowser(true);
        }
        _impl = nullptr;
    }

    CefManager::getInstance()->unregisterBrowser(this);
}

CefWindowBrowser* CefWindowBrowser::create(const std::string& url, int width, int height,
                                           const std::string& title, WindowMode mode)
{
    // 注意：这里故意不调用 autorelease()。
    // 本引擎的 toluafix_pushusertype_ccobject() 只是把指针塞进 Lua（不会 retain C++ 对象），
    // 浏览器对象又不属于场景树，没有别的持有者；一旦 autorelease 池回收，对象就被析构，
    // 析构里的 CloseBrowser() 会把刚建好的窗口关掉（表现为「create 之后窗口一闪就没」）。
    CefWindowBrowser* browser = new (std::nothrow) CefWindowBrowser();
    if (browser && browser->init(url, width, height, title, mode))
    {
        return browser;
    }

    CC_SAFE_DELETE(browser);
    return nullptr;
}

bool CefWindowBrowser::init(const std::string& url, int width, int height, const std::string& title,
                            WindowMode mode)
{
    if (!CefManager::getInstance()->initialize())
    {
        CCLOG("[cef] CefInitialize() failed, cannot create browser window");
        return false;
    }

    _url = url;
    _mode = mode;
    _width = std::max(1, width);
    _height = std::max(1, height);

    _impl = new CefWindowBrowserImpl(this);

    HWND parent = getGameWindow();

    CefWindowInfo windowInfo;
    CefBrowserSettings settings;
    settings.javascript = STATE_ENABLED;
    settings.background_color = CefColorSetARGB(255, 255, 255, 255);

    if (mode == MODE_EMBEDDED)
    {
        // 嵌入模式：CEF 直接在游戏主窗口里创建一个 WS_CHILD 子窗口来渲染网页。
        // 位置/大小由 CefBrowserView 节点每帧通过 setEmbeddedRect() 同步。
        RECT childRect = {_embeddedX, _embeddedY, _embeddedX + _width, _embeddedY + _height};
        windowInfo.SetAsChild(parent, childRect);
    }
    else
    {
        windowInfo.SetAsPopup(parent, CefString(title.empty() ? std::string("CEF") : title));
        windowInfo.style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VISIBLE;
        windowInfo.ex_style = WS_EX_APPWINDOW;

        // 让客户区正好是 width x height（CefWindowInfo 的宽高是窗口外框尺寸）
        RECT frameRect = {0, 0, _width, _height};
        ::AdjustWindowRectEx(&frameRect, (DWORD)windowInfo.style, FALSE, (DWORD)windowInfo.ex_style);
        const int outerWidth = frameRect.right - frameRect.left;
        const int outerHeight = frameRect.bottom - frameRect.top;

        RECT ownerRect = {0, 0, 0, 0};
        if (parent)
        {
            ::GetWindowRect(parent, &ownerRect);
        }
        else
        {
            ownerRect.right = ::GetSystemMetrics(SM_CXSCREEN);
            ownerRect.bottom = ::GetSystemMetrics(SM_CYSCREEN);
        }

        windowInfo.width = outerWidth;
        windowInfo.height = outerHeight;
        windowInfo.x = ownerRect.left + ((ownerRect.right - ownerRect.left) - outerWidth) / 2;
        windowInfo.y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - outerHeight) / 2;
    }

    const std::string initialUrl = url.empty() ? std::string("about:blank") : url;
    if (!CefBrowserHost::CreateBrowser(windowInfo, _impl.get(), CefString(initialUrl), settings,
                                       nullptr, nullptr))
    {
        CCLOG("[cef] CreateBrowser() failed for %s", initialUrl.c_str());
        _impl->detachOwner();
        _impl = nullptr;
        return false;
    }

    CefManager::getInstance()->registerBrowser(this);
    return true;
}

void CefWindowBrowser::flushDeferredWork()
{
    if (_impl)
    {
        _impl->flushDeferredWork();
    }
}

// ---------------------------------------------------------------------------
// 导航
// ---------------------------------------------------------------------------

void CefWindowBrowser::loadURL(const std::string& url)
{
    _url = url;

    if (_impl && _impl->getBrowser() && _impl->getBrowser()->GetMainFrame())
    {
        _impl->getBrowser()->GetMainFrame()->LoadURL(CefString(url));
        return;
    }

    _pendingUrl = url;
    _pendingHtml.clear();
    _pendingBaseUrl.clear();
}

void CefWindowBrowser::loadHTMLString(const std::string& html, const std::string& baseUrl)
{
    if (_impl && _impl->getBrowser() && _impl->getBrowser()->GetMainFrame())
    {
        _impl->getBrowser()->GetMainFrame()->LoadString(CefString(html), CefString(baseUrl));
        return;
    }

    _pendingHtml = html;
    _pendingBaseUrl = baseUrl;
    _pendingUrl.clear();
}

void CefWindowBrowser::reload()
{
    if (_impl && _impl->getBrowser())
        _impl->getBrowser()->ReloadIgnoreCache();
}

void CefWindowBrowser::stopLoading()
{
    if (_impl && _impl->getBrowser())
        _impl->getBrowser()->StopLoad();
}

void CefWindowBrowser::goBack()
{
    if (_impl && _impl->getBrowser())
        _impl->getBrowser()->GoBack();
}

void CefWindowBrowser::goForward()
{
    if (_impl && _impl->getBrowser())
        _impl->getBrowser()->GoForward();
}

bool CefWindowBrowser::canGoBack()
{
    return (_impl && _impl->getBrowser()) ? _impl->getBrowser()->CanGoBack() : false;
}

bool CefWindowBrowser::canGoForward()
{
    return (_impl && _impl->getBrowser()) ? _impl->getBrowser()->CanGoForward() : false;
}

void CefWindowBrowser::evaluateJS(const std::string& js)
{
    if (_impl && _impl->getBrowser())
        _impl->getBrowser()->GetMainFrame()->ExecuteJavaScript(CefString(js), CefString(""), 0);
}

void CefWindowBrowser::setZoomLevel(double level)
{
    if (_impl && _impl->getBrowser())
        _impl->getBrowser()->GetHost()->SetZoomLevel(level);
}

double CefWindowBrowser::getZoomLevel()
{
    if (_impl && _impl->getBrowser())
        return _impl->getBrowser()->GetHost()->GetZoomLevel();
    return 1.0;
}

// ---------------------------------------------------------------------------
// 窗口操作
// ---------------------------------------------------------------------------

void* CefWindowBrowser::getWindowHandle()
{
    if (!_impl || !_impl->getBrowser())
        return nullptr;
    return (void*)_impl->getBrowser()->GetHost()->GetWindowHandle();
}

void CefWindowBrowser::setWindowSize(int width, int height)
{
    _width = std::max(1, width);
    _height = std::max(1, height);

    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
        return;

    if (_mode == MODE_EMBEDDED)
    {
        ::SetWindowPos(hwnd, nullptr, 0, 0, _width, _height,
                       SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }

    RECT rect = {0, 0, _width, _height};
    ::AdjustWindowRectEx(&rect, (DWORD)::GetWindowLongPtr(hwnd, GWL_STYLE), FALSE,
                         (DWORD)::GetWindowLongPtr(hwnd, GWL_EXSTYLE));
    ::SetWindowPos(hwnd, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void CefWindowBrowser::getWindowSize(int& width, int& height)
{
    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
    {
        width = _width;
        height = _height;
        return;
    }

    RECT rect = {0, 0, 0, 0};
    ::GetClientRect(hwnd, &rect);
    width = rect.right - rect.left;
    height = rect.bottom - rect.top;
}

void CefWindowBrowser::setWindowPosition(int x, int y)
{
    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
        return;

    if (_mode == MODE_EMBEDDED)
    {
        _embeddedX = x;
        _embeddedY = y;
    }

    ::SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void CefWindowBrowser::setEmbeddedRect(int x, int y, int width, int height)
{
    _embeddedX = x;
    _embeddedY = y;
    _width = std::max(1, width);
    _height = std::max(1, height);

    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
        return;  // 浏览器还没创建好，onBrowserCreated() 里会再应用一次

    // 子窗口的坐标就是父窗口客户区坐标，位置和大小一起设置以减少闪烁
    ::SetWindowPos(hwnd, nullptr, _embeddedX, _embeddedY, _width, _height,
                   SWP_NOZORDER | SWP_NOACTIVATE);

    if (_visible)
    {
        ::ShowWindow(hwnd, SW_SHOWNA);
    }
}

void CefWindowBrowser::getEmbeddedRect(int& x, int& y, int& width, int& height)
{
    x = _embeddedX;
    y = _embeddedY;
    width = _width;
    height = _height;
}

void CefWindowBrowser::centerOnWindow()
{
    if (_mode == MODE_EMBEDDED)
        return;  // 嵌入模式的矩形由节点决定

    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
        return;

    HWND owner = getGameWindow();
    RECT ownerRect = {0, 0, 0, 0};
    if (owner)
    {
        ::GetWindowRect(owner, &ownerRect);
    }
    else
    {
        ownerRect.right = ::GetSystemMetrics(SM_CXSCREEN);
        ownerRect.bottom = ::GetSystemMetrics(SM_CYSCREEN);
    }

    RECT selfRect = {0, 0, 0, 0};
    ::GetWindowRect(hwnd, &selfRect);
    const int width = selfRect.right - selfRect.left;
    const int height = selfRect.bottom - selfRect.top;

    const int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
    const int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
    ::SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void CefWindowBrowser::show(bool visible)
{
    _visible = visible;

    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
        return;

    // 嵌入模式用 SW_SHOWNA，避免抢走游戏窗口的焦点
    if (visible)
        ::ShowWindow(hwnd, (_mode == MODE_EMBEDDED) ? SW_SHOWNA : SW_SHOW);
    else
        ::ShowWindow(hwnd, SW_HIDE);
}

void CefWindowBrowser::focus()
{
    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
        return;

    if (_mode == MODE_EMBEDDED)
    {
        HWND parent = getGameWindow();
        if (parent)
            ::SetForegroundWindow(parent);
        ::SetFocus(hwnd);
    }
    else
    {
        ::ShowWindow(hwnd, SW_SHOW);
        ::SetForegroundWindow(hwnd);
        ::SetFocus(hwnd);
    }

    if (_impl && _impl->getBrowser())
    {
        _impl->getBrowser()->GetHost()->SetFocus(true);
    }
}

void CefWindowBrowser::setWindowTitle(const std::string& title)
{
    if (_mode == MODE_EMBEDDED)
        return;  // 子窗口没有标题栏

    HWND hwnd = (HWND)getWindowHandle();
    if (!hwnd)
        return;

    ::SetWindowTextW(hwnd, utf8ToWide(title).c_str());
}

void CefWindowBrowser::close()
{
    if (_closed)
        return;

    _closed = true;

    if (_impl && _impl->getBrowser())
    {
        CCLOG("[cef] close() -> CloseBrowser(true) mode=%s",
              (_mode == MODE_EMBEDDED) ? "embedded" : "popup");

        if (_mode == MODE_EMBEDDED)
        {
            // CEF 关闭 windowed 浏览器时会往「浏览器窗口所在的父窗口」补发一条 WM_CLOSE。
            // 嵌入模式的浏览器窗口挂在游戏主窗口上，这条消息会把整个游戏关掉
            // （表现：网页一 close()、主程序跟着退）。
            // 先把子窗口从游戏窗口上摘下来（隐藏 + SetParent(NULL)），让那条 WM_CLOSE
            // 落到这个即将销毁的窗口上，而不是游戏主窗口。
            HWND child = (HWND)getWindowHandle();
            if (child)
            {
                ::ShowWindow(child, SW_HIDE);
                ::SetParent(child, nullptr);
            }

            // 双保险：万一 CEF 还是把消息发到了游戏窗口，由 CefManager 吞掉它
            CefManager::getInstance()->noteBrowserCloseRequest();
        }

        // 强制关闭（不等网页的 beforeunload），关闭完成后会在 OnBeforeClose 里派发 closed 事件
        _impl->getBrowser()->GetHost()->CloseBrowser(true);
        return;
    }

    CCLOG("[cef] close() without browser, cleanup directly");

    if (_impl)
    {
        _impl->detachOwner();
        _impl = nullptr;
    }

    _browserAlive = false;
    dispatch("closed", _url);
    CefManager::getInstance()->unregisterBrowser(this);
}

// ---------------------------------------------------------------------------
// 回调（由 CefWindowBrowserImpl 在 CEF UI 线程调用）
// ---------------------------------------------------------------------------

void CefWindowBrowser::onBrowserCreated()
{
    _browserAlive = true;

    CefRefPtr<CefBrowser> browser = (_impl ? _impl->getBrowser() : nullptr);
    if (browser)
    {
        HWND hwnd = (HWND)browser->GetHost()->GetWindowHandle();
        if (hwnd)
        {
            RECT rect = {0, 0, 0, 0};
            ::GetWindowRect(hwnd, &rect);
            CCLOG("[cef] browser created: mode=%s hwnd=%p parent=%p visible=%d rect=(%d,%d,%d,%d)",
                  (_mode == MODE_EMBEDDED) ? "embedded" : "popup", hwnd, ::GetParent(hwnd),
                  ::IsWindowVisible(hwnd) ? 1 : 0, rect.left, rect.top,
                  rect.right - rect.left, rect.bottom - rect.top);

            if (_mode == MODE_EMBEDDED)
            {
                // 应用节点在这一帧之前算出来的矩形
                setEmbeddedRect(_embeddedX, _embeddedY, _width, _height);
            }
            else if (!_title.empty())
            {
                ::SetWindowTextW(hwnd, utf8ToWide(_title).c_str());
            }
        }
    }

    // 应用创建浏览器之前缓存的导航请求
    if (!_pendingHtml.empty())
    {
        loadHTMLString(_pendingHtml, _pendingBaseUrl);
        _pendingHtml.clear();
        _pendingBaseUrl.clear();
    }
    else if (!_pendingUrl.empty())
    {
        loadURL(_pendingUrl);
        _pendingUrl.clear();
    }

    dispatch("created", _url);
}

void CefWindowBrowser::onBrowserClosed()
{
    _browserAlive = false;
    _closed = true;
    _loading = false;

    CCLOG("[cef] onBrowserClosed mode=%s", (_mode == MODE_EMBEDDED) ? "embedded" : "popup");

    if (_impl)
    {
        _impl->detachOwner();
    }

    dispatch("closed", _url);
    CefManager::getInstance()->unregisterBrowser(this);
}

void CefWindowBrowser::onLoadingStateChange(bool isLoading)
{
    _loading = isLoading;
    dispatch("loadingstate", isLoading ? "1" : "0");
}

void CefWindowBrowser::onLoadStart(const std::string& url)
{
    _loading = true;
    _url = url;
    dispatch("loadstart", url);
}

void CefWindowBrowser::onLoadEnd(const std::string& url, int httpStatus)
{
    _loading = false;
    _url = url;
    dispatch("loadend", url);
    CCLOG("[cef] load end: %s (%d)", url.c_str(), httpStatus);
}

void CefWindowBrowser::onLoadError(const std::string& url, const std::string& errorText, int errorCode)
{
    _loading = false;
    CCLOG("[cef] load error: %s, %s (%d)", url.c_str(), errorText.c_str(), errorCode);
    dispatch("loaderror", url);
}

void CefWindowBrowser::onTitleChange(const std::string& title)
{
    _title = title;

    // 窗口标题跟随网页标题（中文标题用 UTF-8 转 UTF-16 设置）
    if (!title.empty())
    {
        setWindowTitle(title);
    }

    dispatch("title", title);
}

void CefWindowBrowser::onAddressChange(const std::string& url)
{
    _url = url;
    dispatch("address", url);
}

void CefWindowBrowser::onConsoleMessage(const std::string& message)
{
    dispatch("console", message);
}

void CefWindowBrowser::onCustomScheme(const std::string& url)
{
    dispatch("custom", url);
}

void CefWindowBrowser::onPopupBlocked(const std::string& url)
{
    dispatch("popup", url);
}

void CefWindowBrowser::onJSDialog(const std::string& message)
{
    dispatch("jsdialog", message);
}

void CefWindowBrowser::onRenderProcessTerminated(int status)
{
    _loading = false;
    dispatch("crash", std::to_string(status));
}

// ---------------------------------------------------------------------------
// JS <-> C++ 桥
// ---------------------------------------------------------------------------

CefRefPtr<CefProcessMessage> CefWindowBrowser::makeBridgeMessage(const char* type, int argCount)
{
    CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(bridge::kMessageName);
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    args->SetSize((size_t)argCount);
    args->SetString(0, type);
    return message;
}

void CefWindowBrowser::sendRegistry()
{
    if (!_impl || !_impl->getBrowser() || !_impl->getBrowser()->GetMainFrame())
        return;

    CefRefPtr<CefProcessMessage> message = makeBridgeMessage(bridge::kTypeRegistry, 2);
    CefRefPtr<CefListValue> args = message->GetArgumentList();

    CefRefPtr<CefListValue> names = CefListValue::Create();
    names->SetSize(_nativeFunctions.size());

    size_t index = 0;
    for (std::map<std::string, NativeFunction>::const_iterator it = _nativeFunctions.begin();
         it != _nativeFunctions.end(); ++it, ++index)
    {
        names->SetString(index, CefString(it->first));
    }

    args->SetList(1, names);
    _impl->getBrowser()->GetMainFrame()->SendProcessMessage(PID_RENDERER, message);
}

void CefWindowBrowser::registerNativeFunction(const std::string& name, const NativeFunction& fn)
{
    if (name.empty() || !fn)
        return;

    _nativeFunctions[name] = fn;

    if (_bridgeReady)
    {
        sendRegistry();  // 页面已加载：立刻让 JS 能用 native.<name>
    }
}

void CefWindowBrowser::unregisterNativeFunction(const std::string& name)
{
    _nativeFunctions.erase(name);

    if (_bridgeReady)
    {
        sendRegistry();
    }
}

bool CefWindowBrowser::hasNativeFunction(const std::string& name) const
{
    return _nativeFunctions.find(name) != _nativeFunctions.end();
}

void CefWindowBrowser::callJS(const std::string& name, const CefRefPtr<CefListValue>& args,
                              const JSCallCallback& callback)
{
    if (!_impl || !_impl->getBrowser() || !_impl->getBrowser()->GetMainFrame())
    {
        if (callback)
            callback(false, nullptr, "browser not ready");
        return;
    }

    const int requestId = _nextJSCallId++;
    if (callback)
    {
        _pendingJSCalls[requestId] = callback;
    }

    CefRefPtr<CefProcessMessage> message = makeBridgeMessage(bridge::kTypeInvoke, 4);
    CefRefPtr<CefListValue> messageArgs = message->GetArgumentList();
    messageArgs->SetInt(1, requestId);
    messageArgs->SetString(2, CefString(name));
    messageArgs->SetList(3, args ? args : CefListValue::Create());

    _impl->getBrowser()->GetMainFrame()->SendProcessMessage(PID_RENDERER, message);
}

void CefWindowBrowser::onBridgeReady()
{
    _bridgeReady = true;
    sendRegistry();
    dispatch("bridgeready", "");
}

void CefWindowBrowser::onNativeCall(int requestId, const std::string& name,
                                    const CefRefPtr<CefListValue>& args)
{
    CefRefPtr<CefValue> result = CefValue::Create();
    bool ok = true;
    std::string error;

    std::map<std::string, NativeFunction>::const_iterator it = _nativeFunctions.find(name);
    if (it == _nativeFunctions.end())
    {
        ok = false;
        error = "native function not registered: " + name;
    }
    else
    {
        result = it->second(args ? args : CefListValue::Create());
        if (!result)
        {
            result = CefValue::Create();
        }
    }

    if (!_impl || !_impl->getBrowser() || !_impl->getBrowser()->GetMainFrame())
        return;

    CefRefPtr<CefProcessMessage> message = makeBridgeMessage(bridge::kTypeResult, 5);
    CefRefPtr<CefListValue> messageArgs = message->GetArgumentList();
    messageArgs->SetInt(1, requestId);
    messageArgs->SetBool(2, ok);
    messageArgs->SetValue(3, result);
    messageArgs->SetString(4, CefString(error));

    _impl->getBrowser()->GetMainFrame()->SendProcessMessage(PID_RENDERER, message);
}

void CefWindowBrowser::onJSCallReply(int requestId, bool ok, const CefRefPtr<CefValue>& value,
                                     const std::string& error)
{
    std::map<int, JSCallCallback>::iterator it = _pendingJSCalls.find(requestId);
    if (it == _pendingJSCalls.end())
        return;

    JSCallCallback callback = it->second;
    _pendingJSCalls.erase(it);

    if (callback)
    {
        callback(ok, value, error);
    }
}

// ---------------------------------------------------------------------------
// 开发者工具
// ---------------------------------------------------------------------------

void CefWindowBrowser::showDevTools()
{
    if (!_impl || !_impl->getBrowser())
        return;

    CefRefPtr<CefBrowserHost> host = _impl->getBrowser()->GetHost();
    if (!host)
        return;

    if (host->HasDevTools())
    {
        _devToolsOpened = true;
        return;
    }

    CefWindowInfo windowInfo;
    if (getGameWindow())
    {
        windowInfo.SetAsPopup(getGameWindow(), "DevTools");
    }

    CefBrowserSettings settings;
    host->ShowDevTools(windowInfo, new DevToolsClient(this, _alive), settings, CefPoint());

    _devToolsOpened = true;
    dispatch("devtools", "1");
    CCLOG("[cef] devtools opened");
}

void CefWindowBrowser::closeDevTools()
{
    if (!_impl || !_impl->getBrowser())
        return;

    CefRefPtr<CefBrowserHost> host = _impl->getBrowser()->GetHost();
    if (host && host->HasDevTools())
    {
        host->CloseDevTools();
    }

    if (_devToolsOpened)
    {
        _devToolsOpened = false;
        dispatch("devtools", "0");
    }

    CCLOG("[cef] devtools closed");
}

void CefWindowBrowser::onDevToolsClosed()
{
    if (!_devToolsOpened)
        return;

    _devToolsOpened = false;
    dispatch("devtools", "0");
    CCLOG("[cef] devtools window closed");
}

// ---------------------------------------------------------------------------
// 事件
// ---------------------------------------------------------------------------

void CefWindowBrowser::addEventListener(const std::string& name, const EventHandler& handler)
{
    _handlers[name] = handler;
}

void CefWindowBrowser::removeEventListener(const std::string& name)
{
    _handlers.erase(name);
}

void CefWindowBrowser::dispatch(const std::string& name, const std::string& value)
{
    if (CefManager::getInstance()->isShuttingDown())
        return;  // 退出流程里 Lua 可能已经销毁

    EventHandler handler;
    auto it = _handlers.find(name);
    if (it != _handlers.end())
    {
        handler = it->second;
    }

    if (handler)
    {
        handler(value);
    }
}

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32
