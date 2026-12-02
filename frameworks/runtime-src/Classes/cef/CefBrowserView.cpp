#include "CefBrowserView.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

#include "CefManager.h"
#include "CefWindowBrowser.h"

#include <algorithm>
#include <cmath>

#include <windows.h>

#include "platform/desktop/CCGLViewImpl-desktop.h"

USING_NS_CC;

namespace cocos2d {
namespace cefview {

namespace {

/** 两种形态都要转发给 Lua 的事件名。 */
const char* const kForwardedEvents[] = {
    "created",   "loadingstate", "loadstart", "loadend",  "loaderror", "title",
    "address",   "console",      "custom",    "popup",    "jsdialog",  "crash",
    "closed",    "bridgeready",  "devtools",
};

HWND getGameWindow()
{
    auto glview = Director::getInstance()->getOpenGLView();
    if (!glview)
        return nullptr;

    GLViewImpl* impl = dynamic_cast<GLViewImpl*>(glview);
    return impl ? impl->getWin32Window() : nullptr;
}

}  // namespace

CefBrowserView::CefBrowserView()
    : _mode(MODE_POPUP)
    , _native(nullptr)
{
}

CefBrowserView::~CefBrowserView()
{
    // 关键：本节点可能先于 CEF 浏览器销毁（例如场景在窗口关闭时被清掉），
    // 必须让还在 CEF 那边排队的回调（OnBeforeClose / OnLoadEnd …）不再打到 this。
    if (_alive)
    {
        *_alive = false;
    }

    removeForwardedListeners();

    // 让绑定层释放 Lua 侧资源（registerFunction 的引用等）
    if (_destroyCallback)
    {
        std::function<void()> callback = _destroyCallback;
        _destroyCallback = nullptr;
        callback();
    }

    if (_native)
    {
        // 嵌入模式的窗口是我们托管在游戏窗口里的子窗口，节点没了就要把它关掉，
        // 否则会留下一个没人管的子窗口。
        if (_mode == MODE_EMBEDDED)
        {
            _native->close();
        }

        _native = nullptr;
    }
}

CefBrowserView* CefBrowserView::create(const std::string& url, int width, int height,
                                       WindowMode mode, const std::string& title)
{
    CefBrowserView* view = new (std::nothrow) CefBrowserView();
    if (view && view->init(url, width, height, mode, title))
    {
        // 弹窗模式没有父节点持有本节点（Lua 的 userdata 不会 retain C++ 对象），
        // 这里多留一份引用，避免帧末 autorelease 把它回收。
        if (mode == MODE_POPUP)
        {
            view->retain();
        }

        view->autorelease();
        return view;
    }

    CC_SAFE_DELETE(view);
    return nullptr;
}

bool CefBrowserView::init(const std::string& url, int width, int height, WindowMode mode,
                          const std::string& title)
{
    if (!Node::init())
        return false;

    _mode = mode;
    _alive = std::make_shared<bool>(true);

    setAnchorPoint(Vec2(0, 0));
    Node::setContentSize(Size((float)std::max(1, width), (float)std::max(1, height)));

    _native = CefWindowBrowser::create(url, std::max(1, width), std::max(1, height), title,
                                       (mode == MODE_EMBEDDED) ? CefWindowBrowser::MODE_EMBEDDED
                                                               : CefWindowBrowser::MODE_POPUP);
    if (!_native)
    {
        CCLOG("[cef] failed to create browser window");
        return false;
    }

    registerEventForwarding();

    if (_mode == MODE_EMBEDDED)
    {
        // 每帧把节点位置/大小同步到子窗口
        scheduleUpdate();
    }

    return true;
}

void CefBrowserView::registerEventForwarding()
{
    if (!_native || !_alive)
        return;

    std::shared_ptr<bool> alive = _alive;

    const int count = (int)(sizeof(kForwardedEvents) / sizeof(kForwardedEvents[0]));
    for (int i = 0; i < count; ++i)
    {
        const std::string eventName = kForwardedEvents[i];
        _native->addEventListener(eventName, [this, alive, eventName](const std::string& value) {
            if (!alive || !*alive)
                return;  // 节点已析构，丢掉这次回调
            dispatch(eventName, value);
        });
    }
}

void CefBrowserView::removeForwardedListeners()
{
    if (!_native)
        return;

    const int count = (int)(sizeof(kForwardedEvents) / sizeof(kForwardedEvents[0]));
    for (int i = 0; i < count; ++i)
    {
        _native->removeEventListener(kForwardedEvents[i]);
    }
}

// ---------------------------------------------------------------------------
// 通用
// ---------------------------------------------------------------------------

bool CefBrowserView::isAlive() const
{
    return _native != nullptr && _native->isAlive();
}

void CefBrowserView::loadURL(const std::string& url)
{
    if (_native)
        _native->loadURL(url);
}

void CefBrowserView::loadHTMLString(const std::string& html, const std::string& baseUrl)
{
    if (_native)
        _native->loadHTMLString(html, baseUrl);
}

void CefBrowserView::reload()
{
    if (_native)
        _native->reload();
}

void CefBrowserView::stopLoading()
{
    if (_native)
        _native->stopLoading();
}

void CefBrowserView::goBack()
{
    if (_native)
        _native->goBack();
}

void CefBrowserView::goForward()
{
    if (_native)
        _native->goForward();
}

bool CefBrowserView::canGoBack()
{
    return _native && _native->canGoBack();
}

bool CefBrowserView::canGoForward()
{
    return _native && _native->canGoForward();
}

bool CefBrowserView::isLoading()
{
    return _native && _native->isLoading();
}

std::string CefBrowserView::getURL()
{
    return _native ? _native->getURL() : std::string();
}

std::string CefBrowserView::getTitle()
{
    return _native ? _native->getTitle() : std::string();
}

void CefBrowserView::evaluateJS(const std::string& js)
{
    if (_native)
        _native->evaluateJS(js);
}

void CefBrowserView::setZoomLevel(double level)
{
    if (_native)
        _native->setZoomLevel(level);
}

double CefBrowserView::getZoomLevel()
{
    return _native ? _native->getZoomLevel() : 1.0;
}

void CefBrowserView::close()
{
    if (_native)
        _native->close();
}

// ---------------------------------------------------------------------------
// 窗口
// ---------------------------------------------------------------------------

void CefBrowserView::setWindowSize(int width, int height)
{
    setContentSize(Size((float)std::max(1, width), (float)std::max(1, height)));

    if (_native)
        _native->setWindowSize(std::max(1, width), std::max(1, height));
}

void CefBrowserView::getWindowSize(int& width, int& height)
{
    if (_native)
    {
        _native->getWindowSize(width, height);
        return;
    }

    width = 0;
    height = 0;
}

void CefBrowserView::setWindowPosition(int x, int y)
{
    if (_native)
        _native->setWindowPosition(x, y);
}

void CefBrowserView::centerOnWindow()
{
    if (_native)
        _native->centerOnWindow();
}

void CefBrowserView::show(bool visible)
{
    setVisible(visible);
}

void CefBrowserView::focus()
{
    if (_native)
        _native->focus();
}

void CefBrowserView::setWindowTitle(const std::string& title)
{
    if (_native)
        _native->setWindowTitle(title);
}

void* CefBrowserView::getWindowHandle()
{
    return _native ? _native->getWindowHandle() : nullptr;
}

void CefBrowserView::getEmbeddedRect(int& x, int& y, int& width, int& height)
{
    if (_native)
    {
        _native->getEmbeddedRect(x, y, width, height);
        return;
    }

    x = y = width = height = 0;
}

// ---------------------------------------------------------------------------
// 嵌入模式：节点 -> 子窗口矩形同步
// ---------------------------------------------------------------------------

bool CefBrowserView::isNodeVisibleInTree() const
{
    const Node* node = this;
    while (node)
    {
        if (!node->isVisible())
            return false;
        node = node->getParent();
    }
    return true;
}

void CefBrowserView::syncEmbeddedWindow()
{
    if (_mode != MODE_EMBEDDED || !_native)
        return;

    auto glview = Director::getInstance()->getOpenGLView();
    HWND parent = getGameWindow();
    if (!glview || !parent)
        return;

    if (!isNodeVisibleInTree())
    {
        _native->show(false);
        return;
    }

    // 节点本地 -> 世界坐标（用两个角点，自动带上父节点缩放）
    const Size contentSize = getContentSize();
    const Vec2 worldBL = convertToWorldSpace(Vec2(0.0f, 0.0f));
    const Vec2 worldTR = convertToWorldSpace(Vec2(contentSize.width, contentSize.height));
    const float worldW = std::fabs(worldTR.x - worldBL.x);
    const float worldH = std::fabs(worldTR.y - worldBL.y);

    if (worldW < 1.0f || worldH < 1.0f)
    {
        _native->show(false);
        return;
    }

    // 世界坐标 -> 视口坐标（引擎的 SHOW_ALL 等策略都体现在 getScaleX/Y 与 viewport 里）
    const Rect viewport = glview->getViewPortRect();
    const float scaleX = glview->getScaleX();
    const float scaleY = glview->getScaleY();

    const float vx = viewport.origin.x + std::min(worldBL.x, worldTR.x) * scaleX;
    const float vy = viewport.origin.y + std::min(worldBL.y, worldTR.y) * scaleY;

    // 视口坐标 -> 窗口客户区像素（处理 DPI / frameZoomFactor 造成的差异）
    RECT clientRect = {0, 0, 0, 0};
    ::GetClientRect(parent, &clientRect);
    const float clientW = (float)(clientRect.right - clientRect.left);
    const float clientH = (float)(clientRect.bottom - clientRect.top);

    const Size frameSize = glview->getFrameSize();
    const float fx = (frameSize.width > 0.0f) ? (clientW / frameSize.width) : 1.0f;
    const float fy = (frameSize.height > 0.0f) ? (clientH / frameSize.height) : 1.0f;

    const int pixelW = (int)(worldW * scaleX * fx);
    const int pixelH = (int)(worldH * scaleY * fy);
    const int pixelX = (int)(vx * fx);
    const int pixelYFromBottom = (int)((vy + worldH * scaleY) * fy);

    // Win32 客户区坐标的原点在左上角
    const int pixelY = (int)clientH - pixelYFromBottom;

    _native->setEmbeddedRect(pixelX, pixelY, std::max(1, pixelW), std::max(1, pixelH));
}

// ---------------------------------------------------------------------------
// Node
// ---------------------------------------------------------------------------

void CefBrowserView::update(float delta)
{
    if (_mode == MODE_EMBEDDED)
    {
        syncEmbeddedWindow();
    }
}

void CefBrowserView::setContentSize(const cocos2d::Size& contentSize)
{
    Node::setContentSize(contentSize);

    if (_mode == MODE_EMBEDDED && _native)
    {
        _native->setWindowSize((int)contentSize.width, (int)contentSize.height);
    }
}

void CefBrowserView::setVisible(bool visible)
{
    Node::setVisible(visible);

    if (_native)
    {
        // 嵌入模式交给 syncEmbeddedWindow() 统一处理（要考虑父节点可见性）
        if (_mode == MODE_EMBEDDED)
            _native->show(visible && isNodeVisibleInTree());
        else
            _native->show(visible);
    }
}

void CefBrowserView::onEnter()
{
    Node::onEnter();

    if (_native)
        _native->show(true);
}

void CefBrowserView::onExit()
{
    Node::onExit();

    if (_native && _mode == MODE_EMBEDDED)
        _native->show(false);
}

void CefBrowserView::removeFromParent()
{
    // 顺序很重要：嵌入模式下本节点只有场景在持有引用，
    // Node::removeFromParent() 会把引用计数降到 0、当场析构本对象。
    // 所以必须"先关浏览器（此时 this 有效），再摘节点"，摘完不能再碰任何成员。
    closeOnDetach();
    Node::removeFromParent();
}

void CefBrowserView::removeFromParentAndCleanup(bool cleanup)
{
    closeOnDetach();
    Node::removeFromParentAndCleanup(cleanup);
}

void CefBrowserView::closeOnDetach()
{
    if (_native && !_native->isClosed())
    {
        _native->close();
    }
}

// ---------------------------------------------------------------------------
// 事件
// ---------------------------------------------------------------------------

void CefBrowserView::addEventListener(const std::string& name, const EventHandler& handler)
{
    _handlers[name] = handler;
}

// ---------------------------------------------------------------------------
// JS <-> C++ 桥
// ---------------------------------------------------------------------------

void CefBrowserView::registerNativeFunction(const std::string& name, const NativeFunction& fn)
{
    if (_native)
        _native->registerNativeFunction(name, fn);
}

void CefBrowserView::unregisterNativeFunction(const std::string& name)
{
    if (_native)
        _native->unregisterNativeFunction(name);
}

void CefBrowserView::callJS(const std::string& name, const CefRefPtr<CefListValue>& args,
                            const JSCallCallback& callback)
{
    if (!_native)
    {
        if (callback)
            callback(false, nullptr, "browser not created");
        return;
    }

    _native->callJS(name, args, callback);
}

bool CefBrowserView::isBridgeReady() const
{
    return _native != nullptr && _native->isBridgeReady();
}

void CefBrowserView::showDevTools()
{
    if (_native)
        _native->showDevTools();
}

void CefBrowserView::closeDevTools()
{
    if (_native)
        _native->closeDevTools();
}

bool CefBrowserView::isDevToolsOpened() const
{
    return _native != nullptr && _native->isDevToolsOpened();
}

void CefBrowserView::removeEventListener(const std::string& name)
{
    _handlers.erase(name);
}

void CefBrowserView::dispatch(const std::string& name, const std::string& value)
{
    if (CefManager::getInstance()->isShuttingDown())
        return;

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
