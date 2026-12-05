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
/*
    Copyright (C) 2026  AIPEAC

    This file is part of Waifu2x-Extension-GUI Reconstructed.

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

    Based on the original Waifu2x-Extension-GUI by Aaron Feng:
    https://github.com/AaronFeng753/Waifu2x-Extension-GUI
*/

#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "../ipc/frame_request.h"
#include <chrono>
#include <future>

/*
视频补帧 (IFRNet)
*/
std::optional<bool> MainWindow::IFRNet_FrameInterpolation(QString SourcePath,QString OutputPath)
{
    CurrentFileProgressScope progressScope(this);
    if (QThread::currentThread() == qApp->thread())
    {
        emit Send_TextBrowser_NewMessage(tr("IFRNet frame processing must run off the UI thread."));
        return false;
    }
    if(SourcePath.right(1)=="/")
    {
        SourcePath = SourcePath.left(SourcePath.length() - 1);
    }
    if(OutputPath.right(1)=="/")
    {
        OutputPath = OutputPath.left(OutputPath.length() - 1);
    }
    if(file_isDirExist(SourcePath)==false)return false;
    //=======
    emit Send_TextBrowser_NewMessage(tr("Starting to interpolate frames (IFRNet) in:[")+SourcePath+"]");
    //==== 检测是否启用了自动调整线程数量,若启用则强制设定重试次数大于6 ====
    int retryCount = 0;
    QString retryError;
    if (!backendClient || !FrameRequest::retryCount(backendClient, ui->spinBox_retry->value(),
            ui->checkBox_AutoAdjustNumOfThreads_VFI->isChecked(),
            ui->checkBox_MultiThread_VFI->isChecked(), &retryCount, &retryError))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan frame retries: ") + retryError);
        return false;
    }
    //==== 检查是否需要启用uhd模式 (IFRNet不直接支持UHD参数，但检查大分辨率输入) ====
    QStringList SourceImagesNames;
    if (!file_getFileNames_in_Folder_nofilter(SourcePath, &SourceImagesNames))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames in: ") + SourcePath);
        return std::nullopt;
    }
    int original_width = 0, original_height = 0;
    if(ui->checkBox_UHD_VFI->isChecked()==false)
    {
        bool inspectedFrame = false;
        for(int i=0; i<SourceImagesNames.size(); i++)
        {
            const QString ImgName_tmp = SourceImagesNames.at(i);
            QFileInfo ImgName_tmp_info(ImgName_tmp);
            if(ImgName_tmp_info.suffix()=="png")
            {
                const auto dimensions = Image_Gif_Read_Resolution(SourcePath+"/"+ImgName_tmp);
                if (!dimensions) continue;
                original_height = dimensions->value("height");
                original_width = dimensions->value("width");
                if(original_height>0 && original_width>0)//判断是否读取失败
                {
                    inspectedFrame = true;
                    break;
                }
            }
        }
        if (!inspectedFrame) {
            emit Send_TextBrowser_NewMessage(tr("Unable to inspect frame dimensions for UHD detection: ") + SourcePath);
            return false;
        }
    }
    // The core decides the automatic UHD mode from the inspected frame size.
    const QJsonObject config = FrameRequest::config(backendClient, {
        {"tta", ui->checkBox_TTA_VFI->isChecked()},
        {"configured_uhd", ui->checkBox_UHD_VFI->isChecked()},
        {"reduced_threads", isSuccessiveFailuresDetected_VFI},
        {"multi_gpu", ui->checkBox_MultiGPU_VFI->isChecked()},
        {"gpu", ui->comboBox_GPUID_VFI->currentText()},
        {"gpu_ids", ui->lineEdit_MultiGPU_IDs_VFI->text()},
        {"threads", ui->spinBox_NumOfThreads_VFI->value()},
        {"model", ui->comboBox_Model_IFRNet->currentText()},
        {"width", original_width}, {"height", original_height}});
    if(config.isEmpty())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan frame interpolation."));
        return false;
    }
    const bool isUhdInput = config.value("uhd").toBool();
    if(isUhdInput==true)emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
    //====================
    int FileNum_MAX = SourceImagesNames.size() * ui->spinBox_MultipleOfFPS_VFI->value();
    int FileNum_New = 0;
    int FileNum_Old = 0;
    //========
    //========
    int MultiFPS_MAX = ui->spinBox_MultipleOfFPS_VFI->value();
    const FrameRequest::JobSettings frameSettings{
        3, ui->comboBox_Model_IFRNet->currentText().trimmed(),
        QProcess::splitCommand(config.value("config").toString()),
        MultiFPS_MAX, retryCount, ui->checkBox_ShowInterPro->isChecked()};
    const QJsonObject initialPlan = FrameRequest::plan(backendClient, frameSettings, SourcePath, OutputPath,
        SourceImagesNames.size(), FileNum_MAX, isUhdInput);
    const int MultiFPS_Init = initialPlan.value("initial_multiplier").toInt();
    if (MultiFPS_Init <= 0) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan frame interpolation."));
        return false;
    }
    //初始化进度讯息
    bool is_progressBar_CurrentFile_available = false;
    if(ui->checkBox_ShowInterPro->isChecked()==true && ui->progressBar_CurrentFile->isVisible()==false)
    {
        is_progressBar_CurrentFile_available=true;
        ReportCurrentFileStart(SourcePath.split("/").last(),FileNum_MAX);
    }
    //========
    // The core names every doubling round and flags the intermediate sources.
    const QJsonArray rounds = FrameRequest::rounds(backendClient, {
        {"initial", MultiFPS_Init}, {"maximum", MultiFPS_MAX},
        {"source", SourcePath}, {"output", OutputPath}});
    for(const QJsonValue &value : rounds)
    {
        const QJsonObject round = value.toObject();
        const QString SourcePath_Curr = round.value("source").toString();
        const QString OutputPath_Curr = round.value("output").toString();
        const bool isFinalRound = round.value("final").toBool();
        const bool cleanupSource = round.value("cleanup_source").toBool();
        bool isThisRoundSucceed = false;
        QStringList roundSourceFrames;
        if (!file_getFileNames_in_Folder_nofilter(SourcePath_Curr, &roundSourceFrames))
        {
            if (is_progressBar_CurrentFile_available) ReportCurrentFileStop();
            emit Send_TextBrowser_NewMessage(tr("Unable to list frames in: ") + SourcePath_Curr);
            return std::nullopt;
        }
        file_DelDir(OutputPath_Curr);
        file_mkDir(OutputPath_Curr);
        //=======
        const QJsonObject plan = FrameRequest::plan(backendClient, frameSettings, SourcePath_Curr, OutputPath_Curr,
            roundSourceFrames.size(), FileNum_MAX, isUhdInput);
        const int expectedFrames = plan.value("expected_frames").toInt();
        if (expectedFrames <= 0) {
            emit Send_TextBrowser_NewMessage(tr("Unable to plan frame interpolation."));
            return false;
        }
        if (backendClient && !waifu2x_STOP && !QProcess_stop)
        {
            const QString model = plan.value("model").toString();
            const QString engine = plan.value("engine").toString();
            QStringList arguments;
            for (const QJsonValue &value : plan.value("args").toArray()) arguments.append(value.toString());
            // The backend owns retries and runtime/model resolution. One bounded
            // request per FPS round leaves Qt responsible for progress.
            const QString requestId = FrameRequest::newId();
            std::atomic_bool stopRequested{false};
            bool listingFailed = false;
            std::future<BackendProcessResult> future = std::async(std::launch::async,
                [this, engine, model, SourcePath_Curr, OutputPath_Curr, arguments, expectedFrames,
                 retryCount, requestId, &stopRequested] {
                    return backendClient->runFramesBlocking(engine, model, SourcePath_Curr, OutputPath_Curr,
                        arguments, 600000, expectedFrames, retryCount, requestId, &stopRequested);
                });
            while (future.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready)
            {
                if ((waifu2x_STOP || QProcess_stop) && !stopRequested.exchange(true))
                {
                    if (!backendClient->cancelFramesBlocking(requestId))
                        emit Send_TextBrowser_NewMessage(tr("IFRNet cancellation was not acknowledged; waiting for bounded cleanup."));
                }
                if (!listingFailed && ui->checkBox_ShowInterPro->isChecked())
                {
                    QStringList listedFrames;
                    if (!file_getFileNames_in_Folder_nofilter(OutputPath_Curr, &listedFrames))
                    {
                        listingFailed = true;
                        emit Send_TextBrowser_NewMessage(tr("Unable to list frames in: ") + OutputPath_Curr);
                        if (!stopRequested.exchange(true) && !backendClient->cancelFramesBlocking(requestId))
                            emit Send_TextBrowser_NewMessage(tr("IFRNet cancellation was not acknowledged; waiting for bounded cleanup."));
                        continue;
                    }
                    FileNum_New = listedFrames.size();
                    if (FileNum_New != FileNum_Old)
                    {
                        if (is_progressBar_CurrentFile_available)
                            ReportCurrentFileSet(FileNum_New);
                        else
                            emit Send_TextBrowser_NewMessage(tr("Interpolating frames (IFRNet) in:[")
                                + SourcePath_Curr + tr("] Progress:[") + QString::number(FileNum_New)
                                + "/" + QString::number(FileNum_MAX) + "]");
                        FileNum_Old = FileNum_New;
                    }
                }
            }
            const BackendProcessResult result = future.get();
            if (listingFailed)
            {
                if (is_progressBar_CurrentFile_available) ReportCurrentFileStop();
                return std::nullopt;
            }
            isThisRoundSucceed = !waifu2x_STOP && !QProcess_stop && result.succeeded();
            if (!isThisRoundSucceed)
            {
                emit Send_TextBrowser_NewMessage(result.diagnostic.isEmpty()
                    ? tr("IFRNet did not produce a complete set of decodable frames.")
                    : result.diagnostic);
                // Do not delete an output directory while Rust is still writing it.
                if (result.finished)
                {
                    file_DelDir(OutputPath_Curr);
                    if (stopRequested.load() && cleanupSource)
                        file_DelDir(SourcePath_Curr);
                }
            }
        }
        else if (!backendClient)
        {
            emit Send_TextBrowser_NewMessage(tr("Rust backend is unavailable for IFRNet frame processing."));
        }
        if(isThisRoundSucceed==true)
        {
            if(isFinalRound)
            {
                if(cleanupSource)file_DelDir(SourcePath_Curr);
                emit Send_TextBrowser_NewMessage(tr("Finish interpolating frames (IFRNet) in:[")+SourcePath+"]");
                if(is_progressBar_CurrentFile_available)
                {
                    ReportCurrentFileStop();//停止当前文件进度条
                }
                return true;
            }
            else
            {
                if(cleanupSource)file_DelDir(SourcePath_Curr);
            }
        }
        else
        {
            emit Send_TextBrowser_NewMessage(tr("Failed to interpolate frames (IFRNet) in:[")+SourcePath+"]");
            //=======
            if(is_progressBar_CurrentFile_available)
            {
                ReportCurrentFileStop();//停止当前文件进度条
            }
            //========
            return false;
        }
    }
    //=======
    emit Send_TextBrowser_NewMessage(tr("Failed to interpolate frames (IFRNet) in:[")+SourcePath+"]");
    if(is_progressBar_CurrentFile_available)
    {
        ReportCurrentFileStop();//停止当前文件进度条
    }
    //=======
    return false;
}

/*
IFRNet 兼容性检测
*/
void MainWindow::on_checkBox_isCompatible_IFRNetNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_IFRNetNcnnVulkan->setChecked(isCompatible_IFRNetNcnnVulkan);
}
