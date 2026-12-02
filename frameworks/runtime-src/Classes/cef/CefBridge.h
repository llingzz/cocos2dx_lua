#pragma once

#include <string>

namespace cocos2d {
namespace cefview {
namespace bridge {

/**
 * JS <-> C++ 双向消息桥的协议常量。
 *
 * 架构（CEF 的 V8 API 只能在 render 进程用，所以必须分两侧）：
 *
 *   [render 进程]                                      [browser 进程]
 *   window.native 对象（CefV8Handler）                   CefWindowBrowser
 *        │  JS 调 native.call("fn", [...])                  │
 *        ├──── CefProcessMessage "cocosCefBridge"/call ────>│  查注册表 -> 调 C++/Lua 函数
 *        │<─── "cocosCefBridge"/result ───────────────────┤  回传返回值
 *        │                                                  │
 *        │<─── "cocosCefBridge"/invoke ────────────────────┤  C++ 调 JS 函数
 *        ├──── "cocosCefBridge"/reply ────────────────────>│  回传 JS 返回值
 *
 * 一条消息用第 0 个参数区分类型，避免定义多个消息名。
 */
extern const char* const kMessageName;    // "cocosCefBridge"
extern const char* const kObjectName;     // window.<kObjectName>，默认 "native"

// 消息类型（消息参数 [0]）
extern const char* const kTypeHello;      // render -> browser：上下文已注入，请下发函数名注册表
extern const char* const kTypeRegistry;   // browser -> render：[1] = 函数名列表
extern const char* const kTypeCall;       // render -> browser：[1]=id [2]=name [3]=args list
extern const char* const kTypeResult;     // browser -> render：[1]=id [2]=ok [3]=value [4]=error
extern const char* const kTypeInvoke;     // browser -> render：[1]=id [2]=name [3]=args list
extern const char* const kTypeReply;      // render -> browser：[1]=id [2]=ok [3]=value [4]=error
extern const char* const kTypeDevTools;   // render -> browser：打开开发者窗口（JS 按 F12）
extern const char* const kTypeCloseDevTools;  // render -> browser：关闭开发者窗口

/** C++ -> JS 调用的回调结果。 */
struct JSCallResult
{
    bool ok;
    std::string error;
};

}  // namespace bridge
}  // namespace cefview
}  // namespace cocos2d
