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
#ifdef PLATFORM_LINUX
#include "../ipc/frame_request.h"
#include <chrono>
#include <future>
#endif

/*
视频补帧 (IFRNet)
*/
std::optional<bool> MainWindow::IFRNet_FrameInterpolation(QString SourcePath,QString OutputPath)
{
#ifdef PLATFORM_LINUX
    if (QThread::currentThread() == qApp->thread())
    {
        emit Send_TextBrowser_NewMessage(tr("IFRNet frame processing must run off the UI thread."));
        return false;
    }
#endif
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
#ifdef PLATFORM_LINUX
    int retryCount = 0;
    QString retryError;
    if (!backendClient || !FrameRequest::retryCount(backendClient, ui->spinBox_retry->value(),
            ui->checkBox_AutoAdjustNumOfThreads_VFI->isChecked(),
            ui->checkBox_MultiThread_VFI->isChecked(), &retryCount, &retryError))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan frame retries: ") + retryError);
        return false;
    }
#else
    int retry_add = 0;
    if(ui->checkBox_AutoAdjustNumOfThreads_VFI->isChecked()==true && ui->spinBox_retry->value()<6 && ui->checkBox_MultiThread_VFI->isChecked())
    {
        retry_add = 6-ui->spinBox_retry->value();
    }
#endif
    //==== 检查是否需要启用uhd模式 (IFRNet不直接支持UHD参数，但检查大分辨率输入) ====
    QStringList SourceImagesNames;
    if (!file_getFileNames_in_Folder_nofilter(SourcePath, &SourceImagesNames))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames in: ") + SourcePath);
        return std::nullopt;
    }
    bool isUhdInput=false;
    if(ui->checkBox_UHD_VFI->isChecked()==false)
    {
        QString ImgName_tmp;
        QMap<QString,int> res_map;
        int original_height;
        int original_width;
#ifdef PLATFORM_LINUX
        bool inspectedFrame = false;
#endif
        for(int i=0; i<SourceImagesNames.size(); i++)
        {
            ImgName_tmp = SourceImagesNames.at(i);
            QFileInfo ImgName_tmp_info(ImgName_tmp);
            if(ImgName_tmp_info.suffix()=="png")
            {
                const auto dimensions = Image_Gif_Read_Resolution(SourcePath+"/"+ImgName_tmp);
                if (!dimensions) continue;
                res_map = *dimensions;
                original_height = res_map["height"];
                original_width = res_map["width"];
                if(original_height>0 && original_width>0)//判断是否读取失败
                {
#ifdef PLATFORM_LINUX
                    inspectedFrame = true;
#endif
                    isUhdInput = ((original_height*original_width)>=8294400);
                    break;
                }
            }
        }
#ifdef PLATFORM_LINUX
        if (!inspectedFrame) {
            emit Send_TextBrowser_NewMessage(tr("Unable to inspect frame dimensions for UHD detection: ") + SourcePath);
            return false;
        }
#endif
    }
    if(isUhdInput==true)Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
    //====================
    int FileNum_MAX = SourceImagesNames.size() * ui->spinBox_MultipleOfFPS_VFI->value();
    int FileNum_New = 0;
    int FileNum_Old = 0;
    //========
#ifndef PLATFORM_LINUX
    QString FrameInterpolation_ProgramPath = resolveEnginePath(Current_Path, "ifrnet-ncnn-vulkan", "ifrnet-ncnn-vulkan");
    QString CMD ="";
    //========
    bool FrameInterpolation_QProcess_failed = false;
    QString ErrorMSG="";
    QString StanderMSG="";
#endif
#ifndef PLATFORM_LINUX
    int FrameNumDigits = CalNumDigits(FileNum_MAX);
#endif
    //========
    int MultiFPS_MAX = ui->spinBox_MultipleOfFPS_VFI->value();
#ifdef PLATFORM_LINUX
    const FrameRequest::JobSettings frameSettings{
        3, ui->comboBox_Model_VFI->currentText().trimmed(),
        QProcess::splitCommand(IFRNet_ReadConfig(isUhdInput, FileNum_MAX)),
        MultiFPS_MAX, retryCount, ui->checkBox_ShowInterPro->isChecked()};
    const QJsonObject initialPlan = FrameRequest::plan(backendClient, frameSettings, SourcePath, OutputPath,
        SourceImagesNames.size(), FileNum_MAX, isUhdInput);
    const int MultiFPS_Init = initialPlan.value("initial_multiplier").toInt();
    if (MultiFPS_Init <= 0) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan frame interpolation."));
        return false;
    }
#else
    int MultiFPS_Init = 2;
#endif
    //初始化进度讯息
    bool is_progressBar_CurrentFile_available = false;
    if(ui->checkBox_ShowInterPro->isChecked()==true && ui->progressBar_CurrentFile->isVisible()==false)
    {
        is_progressBar_CurrentFile_available=true;
        emit Send_CurrentFileProgress_Start(SourcePath.split("/").last(),FileNum_MAX);
    }
    //========
    for(int MultiFPS_curr = MultiFPS_Init; MultiFPS_curr<=MultiFPS_MAX; MultiFPS_curr*=2)
    {
        bool isThisRoundSucceed = false;
        QString OutputPath_Curr = "";
        QString SourcePath_Curr = "";
        if(MultiFPS_curr == MultiFPS_Init)
        {
            SourcePath_Curr = SourcePath;
        }
        else
        {
            SourcePath_Curr = OutputPath+"_"+QString::number(MultiFPS_curr/2);
        }
        if(MultiFPS_curr == MultiFPS_MAX)
        {
            OutputPath_Curr = OutputPath;
        }
        else
        {
            OutputPath_Curr = OutputPath+"_"+QString::number(MultiFPS_curr);
        }
        QStringList roundSourceFrames;
        if (!file_getFileNames_in_Folder_nofilter(SourcePath_Curr, &roundSourceFrames))
        {
            if (is_progressBar_CurrentFile_available) emit Send_CurrentFileProgress_Stop();
            emit Send_TextBrowser_NewMessage(tr("Unable to list frames in: ") + SourcePath_Curr);
            return std::nullopt;
        }
        file_DelDir(OutputPath_Curr);
        file_mkDir(OutputPath_Curr);
        //=======
#ifdef PLATFORM_LINUX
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
                            emit Send_CurrentFileProgress_progressbar_SetFinishedValue(FileNum_New);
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
                if (is_progressBar_CurrentFile_available) emit Send_CurrentFileProgress_Stop();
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
                    if (stopRequested.load() && SourcePath_Curr != SourcePath)
                        file_DelDir(SourcePath_Curr);
                }
            }
        }
        else if (!backendClient)
        {
            emit Send_TextBrowser_NewMessage(tr("Rust backend is unavailable for IFRNet frame processing."));
        }
#else
        for(int retry=0; retry<(ui->spinBox_retry->value()+retry_add); retry++)
        {
            FrameInterpolation_QProcess_failed = false;
            ErrorMSG="";
            StanderMSG="";
            //=====
            QProcess FrameInterpolation_QProcess;
            CMD ="\""+FrameInterpolation_ProgramPath+"\" -i \""+SourcePath_Curr+"\" -o \""+OutputPath_Curr+"\" -f %0"+QString("%1").arg(FrameNumDigits)+"d.png"+IFRNet_ReadConfig(isUhdInput,FileNum_MAX);
            StartProcessCommand(FrameInterpolation_QProcess, CMD);
            while(!FrameInterpolation_QProcess.waitForStarted(200)&&!QProcess_stop) {}
            while(!FrameInterpolation_QProcess.waitForFinished(200)&&!QProcess_stop)
            {
                if(waifu2x_STOP)
                {
                    FrameInterpolation_QProcess.close();
                    file_DelDir(OutputPath_Curr);
                    if(SourcePath_Curr != SourcePath)file_DelDir(SourcePath_Curr);
                    if(is_progressBar_CurrentFile_available)
                    {
                        emit Send_CurrentFileProgress_Stop();//停止当前文件进度条
                    }
                    return false;
                }
                //=========
                ErrorMSG.append(FrameInterpolation_QProcess.readAllStandardError().toLower());
                StanderMSG.append(FrameInterpolation_QProcess.readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    FrameInterpolation_QProcess_failed = true;
                    FrameInterpolation_QProcess.close();
                    file_DelDir(OutputPath_Curr);
                    break;
                }
                //=========
                if(ui->checkBox_ShowInterPro->isChecked())
                {
                    QStringList listedFrames;
                    if (!file_getFileNames_in_Folder_nofilter(OutputPath_Curr, &listedFrames))
                    {
                        FrameInterpolation_QProcess.close();
                        if (is_progressBar_CurrentFile_available) emit Send_CurrentFileProgress_Stop();
                        emit Send_TextBrowser_NewMessage(tr("Unable to list frames in: ") + OutputPath_Curr);
                        return std::nullopt;
                    }
                    FileNum_New = listedFrames.size();
                    if(FileNum_New!=FileNum_Old)
                    {
                        if(is_progressBar_CurrentFile_available==false)
                        {
                            emit Send_TextBrowser_NewMessage(tr("Interpolating frames (IFRNet) in:[")+SourcePath_Curr+tr("] Progress:[")+QString::number(FileNum_New,10)+"/"+QString::number(FileNum_MAX,10)+"]");
                        }
                        else
                        {
                            emit Send_CurrentFileProgress_progressbar_SetFinishedValue(FileNum_New);
                        }
                        FileNum_Old=FileNum_New;
                    }
                }
            }
            if(FrameInterpolation_QProcess_failed==false)
            {
                ErrorMSG.append(FrameInterpolation_QProcess.readAllStandardError().toLower());
                StanderMSG.append(FrameInterpolation_QProcess.readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    FrameInterpolation_QProcess_failed = true;
                    file_DelDir(OutputPath_Curr);
                }
            }
            //========= 检测是否成功,是否需要重试 ============
            QStringList sourceFrames, outputFrames;
            if (!FrameInterpolation_QProcess_failed &&
                (!file_getFileNames_in_Folder_nofilter(SourcePath_Curr, &sourceFrames) ||
                 !file_getFileNames_in_Folder_nofilter(OutputPath_Curr, &outputFrames)))
            {
                FrameInterpolation_QProcess.close();
                if (is_progressBar_CurrentFile_available) emit Send_CurrentFileProgress_Stop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while interpolating: ") + SourcePath_Curr);
                return std::nullopt;
            }
            if(FrameInterpolation_QProcess_failed==false && (sourceFrames.size() * MultiFPS_Init == outputFrames.size()))
            {
                isThisRoundSucceed = true;
                break;
            }
            else
            {
                file_DelDir(OutputPath_Curr);
                //===
                if(retry==(ui->spinBox_retry->value()+retry_add-1))
                {
                    break;
                }
                //===
                if(retry>=2 && ui->checkBox_AutoAdjustNumOfThreads_VFI->isChecked()==true)
                {
                    isSuccessiveFailuresDetected_VFI=true;
                }
                //===
                file_mkDir(OutputPath_Curr);
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                Delay_sec_sleep(5);
            }
        }
#endif
        if(isThisRoundSucceed==true)
        {
            if(MultiFPS_curr == MultiFPS_MAX)
            {
                if(SourcePath_Curr != SourcePath)file_DelDir(SourcePath_Curr);
                emit Send_TextBrowser_NewMessage(tr("Finish interpolating frames (IFRNet) in:[")+SourcePath+"]");
                if(is_progressBar_CurrentFile_available)
                {
                    emit Send_CurrentFileProgress_Stop();//停止当前文件进度条
                }
                return true;
            }
            else
            {
                if(SourcePath_Curr != SourcePath)file_DelDir(SourcePath_Curr);
            }
        }
        else
        {
            emit Send_TextBrowser_NewMessage(tr("Failed to interpolate frames (IFRNet) in:[")+SourcePath+"]");
            //=======
            if(is_progressBar_CurrentFile_available)
            {
                emit Send_CurrentFileProgress_Stop();//停止当前文件进度条
            }
            //========
            return false;
        }
    }
    //=======
    emit Send_TextBrowser_NewMessage(tr("Failed to interpolate frames (IFRNet) in:[")+SourcePath+"]");
    if(is_progressBar_CurrentFile_available)
    {
        emit Send_CurrentFileProgress_Stop();//停止当前文件进度条
    }
    //=======
    return false;
}

QString MainWindow::IFRNet_ReadConfig(bool isUhdInput,int)
{
    QString VFI_Config = " ";
    //TTA
    if(ui->checkBox_TTA_VFI->isChecked())
    {
        VFI_Config.append("-x ");
    }
    //UHD
    if(ui->checkBox_UHD_VFI->isChecked() || isUhdInput)
    {
        VFI_Config.append("-u ");
    }
    //GPU & 多线程
    int NumOfThreads_VFI = 1;
    if(isSuccessiveFailuresDetected_VFI==false)
    {
        NumOfThreads_VFI = ui->spinBox_NumOfThreads_VFI->value();
    }
    if(ui->checkBox_MultiGPU_VFI->isChecked()==false)
    {
        //单显卡
        if(ui->comboBox_GPUID_VFI->currentText().trimmed().toLower()!="auto")
        {
            VFI_Config.append("-g "+ui->comboBox_GPUID_VFI->currentText().trimmed()+" ");
        }
        QString jobs_num_str = QString("%1").arg(NumOfThreads_VFI);
        VFI_Config.append(QString("-j "+jobs_num_str+":"+jobs_num_str+":"+jobs_num_str+" "));
    }
    else
    {
        //多显卡
        QString GPU_IDs_str = ui->lineEdit_MultiGPU_IDs_VFI->text().trimmed().trimmed().replace("，",",").remove(" ").remove("　");
        if(GPU_IDs_str.right(1)==",")
        {
            GPU_IDs_str = GPU_IDs_str.left(GPU_IDs_str.length() - 1);
        }
        QStringList GPU_IDs_StrList = GPU_IDs_str.split(",");
        GPU_IDs_StrList.removeAll("");
        GPU_IDs_StrList.removeDuplicates();
        if(GPU_IDs_StrList.isEmpty())
        {
            QString jobs_num_str = QString("%1").arg(NumOfThreads_VFI);
            VFI_Config.append(QString("-j "+jobs_num_str+":"+jobs_num_str+":"+jobs_num_str+" "));
        }
        else
        {
            GPU_IDs_str = "";
            for(int i=0; i<GPU_IDs_StrList.size(); i++)
            {
                if(i==0)
                {
                    GPU_IDs_str.append(GPU_IDs_StrList.at(i));
                }
                else
                {
                    GPU_IDs_str.append(","+GPU_IDs_StrList.at(i));
                }
            }
            VFI_Config.append("-g "+GPU_IDs_str+" ");
            int NumOfThreads_AVG = NumOfThreads_VFI / GPU_IDs_StrList.size();
            if(NumOfThreads_AVG<1)NumOfThreads_AVG=1;
            int NumOfThreads_Total = NumOfThreads_AVG * GPU_IDs_StrList.size();
            QString NumOfThreads_AVG_str = QString("%1").arg(NumOfThreads_AVG);
            QString NumOfThreads_Total_str = QString("%1").arg(NumOfThreads_Total);
            QString Jobs_Str = "";
            for(int i=0; i<GPU_IDs_StrList.size(); i++)
            {
                if(i==0)
                {
                    Jobs_Str.append(NumOfThreads_AVG_str);
                }
                else
                {
                    Jobs_Str.append(","+NumOfThreads_AVG_str);
                }
            }
            VFI_Config.append(QString("-j "+NumOfThreads_Total_str+":"+Jobs_Str+":"+NumOfThreads_Total_str+" "));
        }
    }
    //Model
#ifdef PLATFORM_LINUX
    VFI_Config.append("-m \""+ui->comboBox_Model_VFI->currentText().trimmed()+"\" ");
#else
    QString engine_folder = resolveEngineDirectory(Current_Path, "ifrnet-ncnn-vulkan");
    VFI_Config.append("-m \""+engine_folder+"/"+ui->comboBox_Model_VFI->currentText().trimmed()+"\" ");
#endif
    //========================
    return VFI_Config;
}

/*
================================================================================
                    IFRNet NCNN VULKAN 检测可用GPU
=================================================================================
*/
void MainWindow::on_pushButton_DetectGPU_IFRNet_clicked()
{
    //====
    ui->pushButton_DetectGPU_VFI->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->comboBox_GPUID_VFI->setEnabled(0);
    ui->pushButton_DetectGPU_VFI->setEnabled(0);
    ui->pushButton_DetectGPU_VFI->setEnabled(0);
    Available_GPUID_IFRNet.clear();
    QtConcurrent::run(this, &MainWindow::IFRNet_DetectGPU);
}

int MainWindow::IFRNet_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU for IFRNet, please wait."));
    //===============
    QString InputPath = Current_Path + "/Compatibility_Test/Compatibility_Test.jpg";
    QString InputPath_1 = Current_Path + "/Compatibility_Test/Compatibility_Test_1.jpg";
    QString OutputPath = Current_Path + "/Compatibility_Test/res.png";
    QFile::remove(OutputPath);
    //==============
#ifdef PLATFORM_LINUX
    if (backendClient == nullptr || QThread::currentThread() == qApp->thread())
    {
        emit Send_TextBrowser_NewMessage(tr("Rust backend worker is unavailable for IFRNet GPU detection."));
        emit Send_IFRNet_DetectGPU_finished();
        return 0;
    }
    const QString program = backendClient->runtimeExecutable(QStringLiteral("ifrnet-ncnn-vulkan"));
    if (program.isEmpty())
    {
        emit Send_TextBrowser_NewMessage(tr("Rust backend has no available IFRNet runtime."));
        emit Send_IFRNet_DetectGPU_finished();
        return 0;
    }
    for (int GPU_ID = -1; !QProcess_stop && !waifu2x_STOP; ++GPU_ID)
    {
        QFile::remove(OutputPath);
        const QStringList arguments{
            QStringLiteral("-0"), InputPath, QStringLiteral("-1"), InputPath_1,
            QStringLiteral("-o"), OutputPath, QStringLiteral("-j"), QStringLiteral("1:1:1"),
            QStringLiteral("-g"), QString::number(GPU_ID),
            QStringLiteral("-m"), QStringLiteral("IFRNet_Vimeo90K")};
        const BackendProcessResult result = backendClient->runCommandBlocking(
            program, arguments, QFileInfo(program).absolutePath(), OutputPath, 60000);
        const auto dimensions = result.succeeded() && QFileInfo(OutputPath).size() > 0
            ? Image_Gif_Read_Resolution(OutputPath) : std::nullopt;
        const bool valid = dimensions.has_value()
            && !result.standardError.toLower().contains("failed")
            && !result.standardOutput.toLower().contains("failed");
        if (valid)
        {
            Available_GPUID_IFRNet.append(QString::number(GPU_ID));
        }
        else
        {
            if (!result.diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(result.diagnostic);
            // Missing runtimes/socket failures are not GPU IDs to probe again.
            if (!result.started || result.timedOut || GPU_ID >= 0) break;
        }
    }
#else
    QString program = resolveEnginePath(Current_Path, "ifrnet-ncnn-vulkan", "ifrnet-ncnn-vulkan");
    QString model_path = resolveModelPath(Current_Path, "ifrnet-ncnn-vulkan", "IFRNet_Vimeo90K");
    //=========
    int GPU_ID=-1;
    //=========
    while(true)
    {
        QFile::remove(OutputPath);
        QProcess *Waifu2x = new QProcess();
        QString gpu_str = " -g "+QString::number(GPU_ID,10)+" ";
        QString cmd = "\"" + program + "\"" + " -0 " + "\"" + InputPath + "\"" + " -1 " + "\"" + InputPath_1 + "\" -o " + "\"" + OutputPath + "\"" + " -j 1:1:1 " + gpu_str + " -m \""+model_path+"\"";
        StartProcessCommand(Waifu2x, cmd);
        while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
        while(!Waifu2x->waitForFinished(100)&&!QProcess_stop) {}
        if(QFile::exists(OutputPath) && (Waifu2x->readAllStandardError().toLower().contains("failed")||Waifu2x->readAllStandardOutput().toLower().contains("failed"))==false)
        {
            Available_GPUID_IFRNet.append(QString::number(GPU_ID,10));
            GPU_ID++;
            QFile::remove(OutputPath);
        }
        else
        {
            if(GPU_ID > -1)
            {
                break;
            }
            else
            {
                GPU_ID++;
            }
        }
    }
#endif
    QFile::remove(OutputPath);
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_IFRNet.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_IFRNet_DetectGPU_finished();
    return 0;
}

int MainWindow::IFRNet_DetectGPU_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU_VFI->setEnabled(1);
    ui->pushButton_DetectGPU_VFI->setEnabled(1);
    if(ui->checkBox_MultiGPU_VFI->isChecked()==false)ui->comboBox_GPUID_VFI->setEnabled(1);
    //====
    ui->comboBox_GPUID_VFI->clear();
    ui->comboBox_GPUID_VFI->addItem("auto");
    if(!Available_GPUID_IFRNet.isEmpty())
    {
        QString AvaIDs_Str=tr("Available GPU IDs for IFRNet Frame Interpolation engine:[");
        for(int i=0; i<Available_GPUID_IFRNet.size(); i++)
        {
            ui->comboBox_GPUID_VFI->addItem(Available_GPUID_IFRNet.at(i));
            if(i == (Available_GPUID_IFRNet.size()-1))
            {
                AvaIDs_Str.append(Available_GPUID_IFRNet.at(i));
            }
            else
            {
                AvaIDs_Str.append(Available_GPUID_IFRNet.at(i)+",");
            }
        }
        AvaIDs_Str.append("]");
        emit Send_TextBrowser_NewMessage(AvaIDs_Str);
    }
    //====
    ui->pushButton_DetectGPU_VFI->setText(tr("Detect available GPU ID (IFRNet)"));
    //====
    return 0;
}

/*
IFRNet 兼容性检测
*/
void MainWindow::on_checkBox_isCompatible_IFRNetNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_IFRNetNcnnVulkan->setChecked(isCompatible_IFRNetNcnnVulkan);
}
