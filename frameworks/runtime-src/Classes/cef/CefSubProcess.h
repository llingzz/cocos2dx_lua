#pragma once

/**
 * 极轻量的头文件：不包含 cocos2d / CEF 的任何头文件，
 * 方便直接在 WinMain（main.cpp）里调用。
 */
namespace cocos2d {
namespace cefview {

/**
 * CEF 主进程/子进程分流，必须在 WinMain 的第一行调用。
 *
 * 返回 >= 0：当前进程是被 CEF 拉起来的子进程（renderer/gpu/utility…），
 *            调用方必须立刻把该值当作 WinMain 的返回值退出，
 *            不能再走 cocos2d 的任何初始化。
 * 返回 -1  ：这是主进程，继续正常启动。
 */
int runSubProcess(void* hInstance);

}  // namespace cefview
}  // namespace cocos2d
