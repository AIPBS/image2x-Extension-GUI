/*
    Copyright (C) 2021  Aaron Feng

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU Affero General Public License as published
    by the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Affero General Public License for more details.

    You should have received a copy of the GNU Affero General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

    My Github homepage: https://github.com/AaronFeng753
*/

#include "mainwindow.h"

#include <QApplication>
#include <memory>

int main(int argc, char *argv[])
{
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);//高分辨率屏幕支持
#ifdef PLATFORM_LINUX
    // 强制使用 xcb 平台:Wayland 下自带的 Qt5 wayland 插件与系统 mesa/wayland
    // 版本不匹配会启动失败(无 xdg-shell / 符号缺失)。通过 XWayland 的 xcb
    // 路径在大多数桌面环境(包括 GNOME Wayland)都能稳定工作。
    // 若用户已显式设置 QT_QPA_PLATFORM(如 CI 里的 offscreen)则不覆盖。
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "xcb");
    }
#endif
    QApplication a(argc,argv);
    a.setQuitOnLastWindowClosed(false);//隐藏无窗口时保持运行
    MainWindow *w = new MainWindow;
    w->show();
    if (qEnvironmentVariableIsSet("IMAGE2X_AUTORUN_COMPATIBILITY_TEST"))
    {
        const auto runCompatibilityTest = [w] {
            QMetaObject::invokeMethod(
                w, "on_pushButton_compatibilityTest_clicked", Qt::QueuedConnection);
        };
        if (w->backendClient->hasRuntimeRecords())
        {
            runCompatibilityTest();
        }
        else
        {
            QObject::connect(w->backendClient, &BackendClient::runtimeReady, w,
                             runCompatibilityTest);
        }
    }
    if (qEnvironmentVariableIsSet("IMAGE2X_AUTORUN_STILL_IMAGE"))
    {
        const auto started = std::make_shared<bool>(false);
        const auto runStillImage = [w, started] {
            if (*started) return;
            *started = true;
            if (w->inputDiscoveryActive) {
                qWarning() << "Automatic input scan skipped: a file scan is already in progress.";
                return;
            }
            QObject::connect(w, &MainWindow::Send_Read_urls_finfished, w, [w, done = false](bool success) mutable {
                if (!done && success)
                    QMetaObject::invokeMethod(w, "on_pushButton_Start_clicked", Qt::QueuedConnection);
                done = true;
            });
            w->Read_Input_paths_BrowserFile({QStringLiteral("/tmp/manual-input.png")});
        };
        if (w->backendClient->hasRuntimeRecords() && w->backendClient->hasModelRecords())
        {
            runStillImage();
        }
        else
        {
            QObject::connect(w->backendClient, &BackendClient::modelsReady, w,
                             [w, runStillImage] {
                                 if (w->backendClient->hasRuntimeRecords())
                                 {
                                     runStillImage();
                                 }
                             });
            QObject::connect(w->backendClient, &BackendClient::runtimeReady, w,
                             [w, runStillImage] {
                                 if (w->backendClient->hasModelRecords())
                                 {
                                     runStillImage();
                                 }
                             });
        }
    }
    return a.exec();
}

/*
Change log:

****************** 补全中文翻译 ***********************

v3.41.02-beta:
- Fix bug: Unable to assemble APNG when there are "%" in the path.

v3.41.01-beta:
- New Feature: APNG(Animated PNG) support.
- Improve GUI.
- Some other improvements.

v3.31.21-beta:
- Performance optimization.
- Update FFmpeg, ImageMagick.
- Some other improvements.

--------------------------------------------------------------------------
To do:
- APNG插件兼容性测试
- 找一个性能更好的apng组装插件(试试ffmpeg)
- 添加对"图片文件夹"的支持,一次处理一个文件夹.
- 改进自动调整引擎设定
- 插帧时避免黑帧混乱,避免转场混乱 (插帧后的帧编号 = N*2-1)
- 自动将GIF转换为mp4
- 在SRMD和REALSR正式加入cpu支持后, 在GPU ID tooltip上添加[★ "-1" is CPU,others are GPUs ★]
- CRF参数调整支持
- 自动监控文件夹
---------------------------------------------------------------------------
Integrated component:
- gifsicle version 1.92
- SoX 14.4.2-win32
- waifu2x-caffe 1.2.0.4
- Waifu2x-converter 9e0284ae23d43c990efb6320253ff0f1e3776854
- Waifu2x-NCNN-Vulkan 20210210
- SRMD-NCNN-Vulkan 20210210
- RealSR-NCNN-Vulkan 20210210
- ImageMagick 7.0.11-8-portable-Q16-x64
- Anime4KCPP v2.5.0
- FFmpeg 2021-04-20-git-718e03e5f2-full_build
- NirCmd v2.86
- Ghostscript 9.53.3
- GNU Wget 1.20.3
- rife-ncnn-vulkan 20210227
- cain-ncnn-vulkan 20210210
---------------------------------------------------------------------------
Icons made by :
Freepik (https://www.flaticon.com/authors/freepik) From Flaticon : https://www.flaticon.com/
Roundicons (https://www.flaticon.com/authors/roundicons) From Flaticon : https://www.flaticon.com/
Icongeek26 (https://www.flaticon.com/authors/Icongeek26) From Flaticon : https://www.flaticon.com/
*/
