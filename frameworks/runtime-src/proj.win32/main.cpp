/****************************************************************************
 Copyright (c) 2017-2018 Xiamen Yaji Software Co., Ltd.
 
 http://www.cocos2d-x.org
 
 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:
 
 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.
 
 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
 ****************************************************************************/

#include "main.h"
#include "SimulatorWin.h"
#include "cef/CefSubProcess.h"
#include <shellapi.h>

#include "Velopack.h"

 // 进度回调：progress 范围 0~100
static void on_progress(void* user_data, size_t progress)
{
    // 这里可以更新 UI 进度条
    printf("下载进度: %zu%%\n", progress);
}

static void update_app()
{
    vpkc_update_manager_t* manager = nullptr;
    vpkc_update_info_t* updInfo = nullptr;

    // 1. 创建 UpdateManager，指向托管更新包的 URL
    // 参数说明：url, options(可传nullptr), locator(可传nullptr), &manager
    if (!vpkc_new_update_manager(
        "http://127.0.0.1:9091",
        nullptr, nullptr, &manager)) {
        // 创建失败，可通过 vpkc_get_last_error 获取错误信息
        return;
    }

    // 2. 检查更新
    vpkc_update_check_t checkResult = vpkc_check_for_updates(manager, &updInfo);
    if (checkResult != UPDATE_AVAILABLE) {
        // NO_UPDATE_AVAILABLE / UPDATE_ERROR / REMOTE_IS_EMPTY
        vpkc_free_update_manager(manager);
        return;
    }

    // updInfo 中包含待更新资产的信息
    // 3. 下载更新，可提供进度回调
    if (!vpkc_download_updates(manager, updInfo, on_progress, nullptr)) {
        vpkc_free_update_info(updInfo);
        vpkc_free_update_manager(manager);
        return;
    }

    // 4. 准备更新器，等待当前进程退出
    // 注意：C API 没有“应用并重启”的一体化函数，
    // 调用后必须自己 exit(0)，更新器才会接管替换与重启
    vpkc_wait_exit_then_apply_updates(
        manager,
        updInfo->TargetFullRelease,  // 目标资产
        false,   // b_silent：是否静默更新
        true,    // b_restart：更新后是否重启应用
        nullptr, // 重启参数数组（可传 nullptr）
        0        // 重启参数个数
    );

    // 5. 主动退出，让更新器完成文件替换
    // 在此之前应先清理自身资源，但 manager/updInfo 此时可交给更新器处理
    exit(0);
}

int WINAPI _tWinMain(HINSTANCE hInstance,
	HINSTANCE hPrevInstance,
	LPTSTR    lpCmdLine,
	int       nCmdShow)
{
    vpkc_app_run(nullptr);
    update_app();

	UNREFERENCED_PARAMETER(hPrevInstance);
	UNREFERENCED_PARAMETER(lpCmdLine);

    // CEF 用同一个 exe 派生出 renderer / gpu / utility 等子进程，
    // 必须在任何 cocos2d 初始化之前分流；子进程在这里直接返回退出。
    const int cefExitCode = cocos2d::cefview::runSubProcess(hInstance);
    if (cefExitCode >= 0)
    {
        return cefExitCode;
    }

    auto simulator = SimulatorWin::getInstance();
    return simulator->run();
}
