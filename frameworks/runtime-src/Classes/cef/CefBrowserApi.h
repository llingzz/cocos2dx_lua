#pragma once

#include "cocos2d.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_WIN32)

namespace cocos2d {
namespace cefview {

/**
 * CefManager 只需要浏览器具备这两个能力：进程退出时关闭、每帧执行延迟导航。
 * 原生窗口版（CefWindowBrowser）和贴图版（CefTextureBrowser）都实现它，
 * 这样管理器不用关心当前是哪种渲染模式。
 */
class ICefBrowser
{
public:
    virtual ~ICefBrowser() {}
    virtual void closeForShutdown() = 0;
    virtual void flushDeferredWork() = 0;

    /**
     * 是否是「嵌在游戏窗口里的子窗口」。
     * 主窗口关闭时：弹窗模式可以等它关完再关窗口；嵌入模式是主窗口的子窗口，
     * 只能等父窗口销毁后才走完关闭流程，所以不做等待。
     */
    virtual bool isEmbeddedWindow() const = 0;
};

}  // namespace cefview
}  // namespace cocos2d

#endif  // CC_PLATFORM_WIN32
