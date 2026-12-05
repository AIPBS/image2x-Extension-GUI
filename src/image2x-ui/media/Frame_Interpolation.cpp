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
#include "ui_mainwindow.h"
#include "../ipc/frame_request.h"
#include "../ipc/gpu_detection_request.h"
#include <chrono>
#include <future>
#include <QThread>

/*
视频补帧
*/
std::optional<bool> MainWindow::FrameInterpolation(QString SourcePath,QString OutputPath)
{
    CurrentFileProgressScope progressScope(this);
    const int selectedEngineIndex = ui->comboBox_Engine_VFI->currentIndex();
    if (QThread::currentThread() == qApp->thread() || selectedEngineIndex < 0 || selectedEngineIndex > 3)
    {
        emit Send_TextBrowser_NewMessage(tr("Frame processing requires a supported engine and a worker thread."));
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
    if(selectedEngineIndex==3)
    {
        return IFRNet_FrameInterpolation(SourcePath, OutputPath);
    }
    QStringList sourceFrames;
    if (!file_getFileNames_in_Folder_nofilter(SourcePath, &sourceFrames)) return std::nullopt;
    //=======
    emit Send_TextBrowser_NewMessage(tr("Starting to interpolate frames in:[")+SourcePath+"]");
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
    // Capture values once. Later widget edits must not change an active job's
    // backend route, model, CLI settings, frame multiplier, or retry budget.
    const int selectedFpsMultiple = ui->spinBox_MultipleOfFPS_VFI->value();
    const int targetFrames = sourceFrames.size() * selectedFpsMultiple;
    const FrameRequest::JobSettings frameSettings{
        selectedEngineIndex, ui->comboBox_Model_VFI->currentText().trimmed(),
        QProcess::splitCommand(FrameInterpolation_ReadConfig(false, targetFrames)),
        selectedFpsMultiple,
        retryCount,
        ui->checkBox_ShowInterPro->isChecked()};
    //==== 检查是否正在使用rife,若使用则检测是否需要启用uhd模式 ====
    bool isUhdInput=false;
    if(frameSettings.engineIndex == 0 && !frameSettings.options.contains(QStringLiteral("-u")))
    {
        const QStringList &SourceImagesNames = sourceFrames;
        QString ImgName_tmp;
        QMap<QString,int> res_map;
        int original_height;
        int original_width;
        bool inspectedFrame = false;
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
                    inspectedFrame = true;
                    isUhdInput = ((original_height*original_width)>=8294400);
                    break;
                }
            }
        }
        if (!inspectedFrame) {
            emit Send_TextBrowser_NewMessage(tr("Unable to inspect frame dimensions for UHD detection: ") + SourcePath);
            return false;
        }
    }
    if(isUhdInput==true)Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
    //====================
    int FileNum_MAX = sourceFrames.size() * frameSettings.fpsMultiple;
    int FileNum_New = 0;
    int FileNum_Old = 0;
    //========
    //========
    int MultiFPS_MAX = frameSettings.fpsMultiple;
    const QJsonObject initialPlan = FrameRequest::plan(backendClient, frameSettings, SourcePath, OutputPath,
        sourceFrames.size(), FileNum_MAX, isUhdInput);
    const int MultiFPS_Init = initialPlan.value("initial_multiplier").toInt();
    if (MultiFPS_Init <= 0) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan frame interpolation."));
        return false;
    }
    //初始化进度讯息
    bool is_progressBar_CurrentFile_available = false;
    if(frameSettings.showProgress && ui->progressBar_CurrentFile->isVisible()==false)
    {
        is_progressBar_CurrentFile_available=true;
        ReportCurrentFileStart(SourcePath.split("/").last(),FileNum_MAX);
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
        QStringList currentSourceFrames;
        if (!file_getFileNames_in_Folder_nofilter(SourcePath_Curr, &currentSourceFrames)) {
            if (is_progressBar_CurrentFile_available) ReportCurrentFileStop();
            return std::nullopt;
        }
        file_DelDir(OutputPath_Curr);
        file_mkDir(OutputPath_Curr);
        //=======
        {
            const QJsonObject plan = FrameRequest::plan(backendClient, frameSettings, SourcePath_Curr, OutputPath_Curr,
                currentSourceFrames.size(), FileNum_MAX, isUhdInput);
            const int expectedFrames = plan.value("expected_frames").toInt();
            if (expectedFrames <= 0) {
                emit Send_TextBrowser_NewMessage(tr("Unable to plan frame interpolation."));
                if (is_progressBar_CurrentFile_available) ReportCurrentFileStop();
                return false;
            }
            if (backendClient && !waifu2x_STOP && !QProcess_stop)
            {
                const QString model = plan.value("model").toString();
                const QString engine = plan.value("engine").toString();
                QStringList arguments;
                for (const QJsonValue &value : plan.value("args").toArray()) arguments.append(value.toString());
                const int retryCount = frameSettings.retryCount;
                const QString requestId = FrameRequest::newId();
                std::atomic_bool stopRequested{false};
                bool listingFailed = false;
                // A dedicated request task avoids blocking Qt's shared worker pool.
                std::future<BackendProcessResult> future = std::async(std::launch::async,
                    [this, engine, model, SourcePath_Curr, OutputPath_Curr, arguments, expectedFrames,
                     retryCount, requestId, &stopRequested] {
                        return backendClient->runFramesBlocking(engine,
                            model, SourcePath_Curr, OutputPath_Curr, arguments, 600000,
                            expectedFrames, retryCount, requestId, &stopRequested);
                    });
                while (future.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready)
                {
                    if ((waifu2x_STOP || QProcess_stop) && !stopRequested.exchange(true))
                    {
                        if (!backendClient->cancelFramesBlocking(requestId))
                            emit Send_TextBrowser_NewMessage(tr("Frame-engine cancellation was not acknowledged; waiting for bounded cleanup."));
                    }
                    if (frameSettings.showProgress && !listingFailed)
                    {
                        QStringList outputFrames;
                        if (!file_getFileNames_in_Folder_nofilter(OutputPath_Curr, &outputFrames)) {
                            listingFailed = true;
                            if (!stopRequested.exchange(true)) backendClient->cancelFramesBlocking(requestId);
                            continue;
                        }
                        FileNum_New = outputFrames.size();
                        if (FileNum_New != FileNum_Old)
                        {
                            if (is_progressBar_CurrentFile_available)
                                ReportCurrentFileSet(FileNum_New);
                            else
                                emit Send_TextBrowser_NewMessage(tr("Interpolating frames in:[")
                                    + SourcePath_Curr + tr("] Progress:[") + QString::number(FileNum_New)
                                    + "/" + QString::number(FileNum_MAX) + "]");
                            FileNum_Old = FileNum_New;
                        }
                    }
                }
                const BackendProcessResult result = future.get();
                if (listingFailed) {
                    if (is_progressBar_CurrentFile_available) ReportCurrentFileStop();
                    return std::nullopt;
                }
                isThisRoundSucceed = !waifu2x_STOP && !QProcess_stop && result.succeeded();
                if (!isThisRoundSucceed)
                {
                    emit Send_TextBrowser_NewMessage(result.diagnostic.isEmpty()
                        ? tr("Frame engine did not produce a complete set of decodable frames.") : result.diagnostic);
                    // Keep output if the backend has not confirmed process cleanup.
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
                emit Send_TextBrowser_NewMessage(tr("Rust backend is unavailable for frame processing."));
            }
        }
        if(isThisRoundSucceed==true)
        {
            if(MultiFPS_curr == MultiFPS_MAX)
            {
                if(SourcePath_Curr != SourcePath)file_DelDir(SourcePath_Curr);
                emit Send_TextBrowser_NewMessage(tr("Finish interpolating frames in:[")+SourcePath+"]");
                if(is_progressBar_CurrentFile_available)
                {
                    ReportCurrentFileStop();//停止当前文件进度条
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
            emit Send_TextBrowser_NewMessage(tr("Failed to interpolate frames in:[")+SourcePath+"]");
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
    emit Send_TextBrowser_NewMessage(tr("Failed to interpolate frames in:[")+SourcePath+"]");
    if(is_progressBar_CurrentFile_available)
    {
        ReportCurrentFileStop();//停止当前文件进度条
    }
    //=======
    return false;
}

QString MainWindow::FrameInterpolation_ReadConfig(bool isUhdInput,int NumOfFrames)
{
    QString VFI_Config = " ";
    if(ui->comboBox_Engine_VFI->currentIndex()==0)
    {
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
        //GPU ID
        if(ui->comboBox_GPUID_VFI->currentText().trimmed().toLower()!="auto")
        {
            VFI_Config.append("-g "+ui->comboBox_GPUID_VFI->currentText().trimmed()+" ");
        }
        //线程数量
        QString jobs_num_str = QString("%1").arg(NumOfThreads_VFI);
        VFI_Config.append(QString("-j "+jobs_num_str+":"+jobs_num_str+":"+jobs_num_str+" "));
        //块大小(Dain)单显卡
        if(ui->comboBox_Engine_VFI->currentIndex()==2)VFI_Config.append("-t "+QString("%1").arg(ui->spinBox_TileSize_VFI->value())+" ");
    }
    else
    {
        //多显卡
        //GPU ID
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
            //块大小(Dain)单显卡
            if(ui->comboBox_Engine_VFI->currentIndex()==2)VFI_Config.append("-t "+QString("%1").arg(ui->spinBox_TileSize_VFI->value())+" ");
        }
        else
        {
            //===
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
            //线程数量
            int NumOfThreads_AVG = NumOfThreads_VFI / GPU_IDs_StrList.size();
            if(NumOfThreads_AVG<1)NumOfThreads_AVG=1;
            int NumOfThreads_Total = NumOfThreads_AVG * GPU_IDs_StrList.size();
            //===
            QString NumOfThreads_AVG_str = QString("%1").arg(NumOfThreads_AVG);
            QString NumOfThreads_Total_str = QString("%1").arg(NumOfThreads_Total);
            //===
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
            //===
            VFI_Config.append(QString("-j "+NumOfThreads_Total_str+":"+Jobs_Str+":"+NumOfThreads_Total_str+" "));
            //块大小(Dain)多显卡
            if(ui->comboBox_Engine_VFI->currentIndex()==2)
            {
                QString TileSizes_Str = "";
                for(int i=0; i<GPU_IDs_StrList.size(); i++)
                {
                    if(i==0)
                    {
                        TileSizes_Str.append(QString("%1").arg(ui->spinBox_TileSize_VFI->value()));
                    }
                    else
                    {
                        TileSizes_Str.append(","+QString("%1").arg(ui->spinBox_TileSize_VFI->value()));
                    }
                }
                VFI_Config.append("-t "+TileSizes_Str+" ");
            }
        }
    }
    //模型
    switch (ui->comboBox_Engine_VFI->currentIndex())
    {
        case 0://rife
            {
                VFI_Config.append("-m \""+ui->comboBox_Model_VFI->currentText().trimmed()+"\" ");
                break;
            }
        case 1://cain
            {
                VFI_Config.append("-m cain ");
                break;
            }
        case 2://dain
            {
                VFI_Config.append("-m best ");
                //顺便把帧数倍率塞进去
                VFI_Config.append("-n "+QString("%1").arg(NumOfFrames)+" ");
                break;
            }
    }
    //========================
    return VFI_Config;
}

/*
================================================================================
                    REFI NCNN VULKAN 检测可用GPU
=================================================================================
*/

void MainWindow::on_pushButton_DetectGPU_VFI_clicked()
{
    const QStringList engines{QStringLiteral("rife-ncnn-vulkan"), QStringLiteral("cain-ncnn-vulkan"),
                              QStringLiteral("dain-ncnn-vulkan"), QStringLiteral("ifrnet-ncnn-vulkan")};
    const int selected = ui->comboBox_Engine_VFI->currentIndex();
    frameGpuDetectionEngine = selected >= 0 && selected < engines.size() ? engines.at(selected) : QString();
    ui->comboBox_Engine_VFI->setEnabled(false);
    //====
    ui->pushButton_DetectGPU_VFI->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->comboBox_GPUID_VFI->setEnabled(0);
    ui->pushButton_DetectGPU_VFI->setEnabled(0);
    Available_GPUID_FrameInterpolation.clear();
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::FrameInterpolation_DetectGPU));
}

int MainWindow::FrameInterpolation_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    //===============
    //==============
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, frameGpuDetectionEngine, &Available_GPUID_FrameInterpolation, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_FrameInterpolation_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_FrameInterpolation.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_FrameInterpolation_DetectGPU_finished();
    return 0;
}

int MainWindow::FrameInterpolation_DetectGPU_finished()
{
    ui->comboBox_Engine_VFI->setEnabled(true);
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU_VFI->setEnabled(1);
    if(ui->checkBox_MultiGPU_VFI->isChecked()==false)ui->comboBox_GPUID_VFI->setEnabled(1);
    //====
    ui->comboBox_GPUID_VFI->clear();
    ui->comboBox_GPUID_VFI->addItem("auto");
    if(!Available_GPUID_FrameInterpolation.isEmpty())
    {
        QString AvaIDs_Str=tr("Available GPU IDs for current Frame Interpolation engine:[");
        for(int i=0; i<Available_GPUID_FrameInterpolation.size(); i++)
        {
            ui->comboBox_GPUID_VFI->addItem(Available_GPUID_FrameInterpolation.at(i));
            if(i == (Available_GPUID_FrameInterpolation.size()-1))
            {
                AvaIDs_Str.append(Available_GPUID_FrameInterpolation.at(i));
            }
            else
            {
                AvaIDs_Str.append(Available_GPUID_FrameInterpolation.at(i)+",");
            }
        }
        AvaIDs_Str.append("]");
        emit Send_TextBrowser_NewMessage(AvaIDs_Str);
    }
    //====
    ui->pushButton_DetectGPU_VFI->setText(tr("Detect available GPU ID"));
    //====
    return 0;
}

void MainWindow::on_lineEdit_MultiGPU_IDs_VFI_editingFinished()
{
    QString TMP_str = ui->lineEdit_MultiGPU_IDs_VFI->text();
    TMP_str = TMP_str.trimmed().replace("，",",").remove(" ").remove("　");
    ui->lineEdit_MultiGPU_IDs_VFI->setText(TMP_str);
}

void MainWindow::on_checkBox_MultiGPU_VFI_stateChanged(int)
{
    bool tmp_bool = ui->checkBox_MultiGPU_VFI->isChecked();
    ui->comboBox_GPUID_VFI->setEnabled(!tmp_bool);
    ui->lineEdit_MultiGPU_IDs_VFI->setEnabled(tmp_bool);
    ui->pushButton_Verify_MultiGPU_VFI->setEnabled(tmp_bool);
}

void MainWindow::on_groupBox_FrameInterpolation_clicked()
{
    ui->frame_FrameInterpolation->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    ui->spinBox_MultipleOfFPS_VFI->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    ui->pushButton_MultipleOfFPS_VFI_ADD->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    ui->pushButton_MultipleOfFPS_VFI_MIN->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    on_comboBox_Engine_VFI_currentIndexChanged(0);
    on_checkBox_MultiGPU_VFI_stateChanged(0);
    if(ui->groupBox_FrameInterpolation->isChecked()==false)
    {
        ui->checkBox_FrameInterpolationOnly_Video->setEnabled(0);
        ui->checkBox_FrameInterpolationOnly_Video->setChecked(0);
    }
    else
    {
        ui->checkBox_FrameInterpolationOnly_Video->setEnabled(1);
    }
    if(ui->checkBox_EnableVFI_Home->isChecked() != ui->groupBox_FrameInterpolation->isChecked())
    {
        ui->checkBox_EnableVFI_Home->setChecked(ui->groupBox_FrameInterpolation->isChecked());
    }
}

void MainWindow::on_checkBox_EnableVFI_Home_clicked()
{
    if(ui->checkBox_EnableVFI_Home->isChecked() != ui->groupBox_FrameInterpolation->isChecked())
    {
        ui->groupBox_FrameInterpolation->setChecked(ui->checkBox_EnableVFI_Home->isChecked());
        on_groupBox_FrameInterpolation_clicked();
    }
}


void MainWindow::on_checkBox_isCompatible_RifeNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_RifeNcnnVulkan->setChecked(isCompatible_RifeNcnnVulkan);
}

void MainWindow::on_checkBox_isCompatible_CainNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_CainNcnnVulkan->setChecked(isCompatible_CainNcnnVulkan);
}

void MainWindow::on_checkBox_isCompatible_DainNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_DainNcnnVulkan->setChecked(isCompatible_DainNcnnVulkan);
}

void MainWindow::on_comboBox_Engine_VFI_currentIndexChanged(int)
{
    const bool ifrnet = ui->comboBox_Engine_VFI->currentIndex() == 3;
    ui->comboBox_Model_VFI->setVisible(!ifrnet);
    ui->comboBox_Model_IFRNet->setVisible(ifrnet);
    if(Old_FrameInterpolation_Engine_Index!=ui->comboBox_Engine_VFI->currentIndex())
    {
        Available_GPUID_FrameInterpolation.clear();
        FrameInterpolation_DetectGPU_finished();
        ui->lineEdit_MultiGPU_IDs_VFI->setText("");
    }
    int MultipleOfFPS = ui->spinBox_MultipleOfFPS_VFI->value();
    if(ui->comboBox_Engine_VFI->currentIndex()==0)//rife
    {
        ui->checkBox_TTA_VFI->setEnabled(1);
        ui->checkBox_UHD_VFI->setEnabled(1);
        ui->comboBox_Model_VFI->setEnabled(1);
        ui->spinBox_TileSize_VFI->setEnabled(0);
        if((MultipleOfFPS&(MultipleOfFPS-1))!=0)
        {
            ui->spinBox_MultipleOfFPS_VFI->setValue(2);
        }
    }
    if(ui->comboBox_Engine_VFI->currentIndex()==1)//cain
    {
        ui->checkBox_TTA_VFI->setEnabled(0);
        ui->checkBox_UHD_VFI->setEnabled(0);
        ui->comboBox_Model_VFI->setEnabled(0);
        ui->spinBox_TileSize_VFI->setEnabled(0);
        if((MultipleOfFPS&(MultipleOfFPS-1))!=0)
        {
            ui->spinBox_MultipleOfFPS_VFI->setValue(2);
        }
    }
    if(ui->comboBox_Engine_VFI->currentIndex()==2)//dain
    {
        ui->checkBox_TTA_VFI->setEnabled(0);
        ui->checkBox_UHD_VFI->setEnabled(0);
        ui->comboBox_Model_VFI->setEnabled(0);
        ui->spinBox_TileSize_VFI->setEnabled(1);
    }
    if (ifrnet)
    {
        ui->checkBox_TTA_VFI->setEnabled(1);
        ui->checkBox_UHD_VFI->setEnabled(1);
        ui->comboBox_Model_IFRNet->setEnabled(1);
        ui->spinBox_TileSize_VFI->setEnabled(0);
        if ((MultipleOfFPS & (MultipleOfFPS - 1)) != 0)
            ui->spinBox_MultipleOfFPS_VFI->setValue(2);
    }
    Old_FrameInterpolation_Engine_Index = ui->comboBox_Engine_VFI->currentIndex();
}

void MainWindow::on_pushButton_Verify_MultiGPU_VFI_clicked()
{
    QString VerRes = "";
    //======
    QString GPU_IDs_str = ui->lineEdit_MultiGPU_IDs_VFI->text().trimmed().trimmed().replace("，",",").remove(" ").remove("　");
    if(GPU_IDs_str.right(1)==",")
    {
        GPU_IDs_str = GPU_IDs_str.left(GPU_IDs_str.length() - 1);
    }
    QStringList GPU_IDs_StrList = GPU_IDs_str.split(",");
    GPU_IDs_StrList.removeAll("");
    GPU_IDs_StrList.removeDuplicates();
    for(int i=0; i<GPU_IDs_StrList.size(); i++)
    {
        VerRes.append("GPU ["+QString::number(i,10)+"]: ID:["+GPU_IDs_StrList.at(i)+"]\n\n");
    }
    //=====
    if(VerRes=="")
    {
        VerRes=tr("Current configuration is wrong or empty.");
    }
    //======
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("GPUs List"));
    MSG->setText(VerRes);
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
}

void MainWindow::on_checkBox_MultiThread_VFI_stateChanged(int)
{
    if(ui->checkBox_MultiThread_VFI->isChecked())
    {
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setEnabled(1);
        ui->spinBox_NumOfThreads_VFI->setEnabled(1);
    }
    else
    {
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setEnabled(0);
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setChecked(0);
        ui->spinBox_NumOfThreads_VFI->setEnabled(0);
        ui->spinBox_NumOfThreads_VFI->setValue(1);
    }
}

void MainWindow::on_checkBox_MultiThread_VFI_clicked()
{
    if(ui->checkBox_MultiThread_VFI->isChecked())
    {
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setEnabled(1);
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setChecked(1);
        //========================
        QMessageBox *MSG_2 = new QMessageBox();
        MSG_2->setWindowTitle(tr("Warning"));
        MSG_2->setText(tr("The multi-threading of the frame interpolation engines is NOT very stable, we don't recommend you to enable this option."));
        MSG_2->setIcon(QMessageBox::Warning);
        MSG_2->setModal(true);
        MSG_2->show();
    }
}
