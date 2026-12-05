/*
    Copyright (C) 2021  Aaron Feng
    Copyright (C) 2026 AIPEAC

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
#include <QUuid>
#include "engine_identity.h"
#include "gif_engine_settings.h"
#include <memory>

static QJsonObject queueDriverRequest(BackendClient *backend, QJsonObject request, int timeoutMs = 3000)
{
    request.insert(QStringLiteral("type"), QStringLiteral("queue_driver"));
    request.insert(QStringLiteral("id"), QStringLiteral("queue-driver"));
    return backend->runRequestBlocking(request, timeoutMs);
}
/*
开始处理文件的按钮
*/
void MainWindow::on_pushButton_Start_clicked()
{
    /*
     * 判断是否启用自定义输出路径
     * 判断输出路径是否合法
    */
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        QString tmp = ui->lineEdit_outputPath->text();
        tmp = tmp.trimmed();
        if(tmp=="")
        {
            //=====
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Output path is empty."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            //=====
            emit Send_TextBrowser_NewMessage(tr("Output path is empty."));
            return;
        }
        tmp = tmp.replace("\\","/");
        tmp = tmp.replace("\\\\","/");
        tmp = tmp.replace("//","/");
        if(tmp.right(1)=="/")
        {
            tmp = tmp.left(tmp.length() - 1);
        }
        QFileInfo fileinfo_tmp(tmp);
        if(file_isDirExist(tmp)&&fileinfo_tmp.isDir()&&file_isDirWritable(tmp))
        {
            OutPutFolder_main = tmp;
        }
        else
        {
            //=====
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Invalid output path.\n\nOr do not have sufficient permissions to write files to the output path, you might need to grant administrator permissions to this software."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            //=====
            emit Send_TextBrowser_NewMessage(tr("Invalid output path."));
            return;
        }
    }
    //=============================
    //      判断文件列表是否为空
    //=============================
    if(Table_model_image->rowCount()==0&&Table_model_gif->rowCount()==0&&Table_model_video->rowCount()==0)
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("Unable to start processing files: The file list is empty."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
        return;
    }
    //======================================
    //      判断文件列表是否全部处理完成
    //======================================
    QJsonArray statuses;
    QJsonArray paths[3];
    QJsonArray phaseCounts;
    const QList<QStandardItemModel *> queueModels{Table_model_image, Table_model_gif, Table_model_video};
    for (int phase = 0; phase < queueModels.size(); ++phase)
    {
        const QStandardItemModel *model = queueModels.at(phase);
        phaseCounts.append(model->rowCount());
        for (int row = 0; row < model->rowCount(); ++row)
        {
            statuses.append(model->index(row, 1).data().toString());
            paths[phase].append(model->index(row, 2).data().toString());
        }
    }
    const QJsonObject planResponse = queueDriverRequest(backendClient, {
        {QStringLiteral("action"), QStringLiteral("start")},
        {QStringLiteral("limit"), qMax(1, ui->spinBox_ThreadNum_image->value())},
        {QStringLiteral("statuses"), statuses},
        {QStringLiteral("reprocess_finished"), ui->checkBox_ReProcFinFiles->isChecked()},
        {QStringLiteral("phase_counts"), phaseCounts},
        {QStringLiteral("paths"), QJsonArray{paths[0], paths[1], paths[2]}}
    }, 30000);
    const QJsonObject plan = planResponse.value(QStringLiteral("data")).toObject();
    const QJsonArray phases = plan.value(QStringLiteral("phases")).toArray();
    if (!planResponse.value(QStringLiteral("ok")).toBool()
        || !plan.value(QStringLiteral("initial_count")).isDouble()
        || plan.value(QStringLiteral("progress_max")).toInt(-1) != statuses.size()
        || phases.size() != 3)
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to start file queue: ")
            + plan.value(QStringLiteral("message")).toString());
        return;
    }
    for (int phase = 0; phase < 3; ++phase)
    {
        if (!phases.at(phase).isArray()
            || phases.at(phase).toArray().size() != queueModels.at(phase)->rowCount())
        {
            queueDriverRequest(backendClient, {{QStringLiteral("action"), QStringLiteral("reset")}});
            emit Send_TextBrowser_NewMessage(tr("Unable to start file queue: invalid work list."));
            return;
        }
        queuePhases[phase] = phases.at(phase).toArray();
    }
    queueProgressMax = plan.value(QStringLiteral("progress_max")).toInt();
    const bool noEligibleFiles = plan.value(QStringLiteral("initial_count")).toInt() == 0;
    bool scheduledVideo = false;
    for (const QJsonValue &entry : queuePhases[2])
        scheduledVideo = scheduledVideo || entry.toObject().value(QStringLiteral("run")).toBool();
    if (!ValidateRuntimeDependencies(scheduledVideo))
    {
        queueDriverRequest(backendClient, {{QStringLiteral("action"), QStringLiteral("reset")}});
        return;
    }
    if(noEligibleFiles)
    {
        queueDriverRequest(backendClient, {{QStringLiteral("action"), QStringLiteral("reset")}});
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("Unable to start processing files: All files in Files list are Finished or Deleted.\n\nTip: You can enable [Re-process finished files] if you wanna re-process finished files."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
        return;
    }
    //正式开始处理列表内的文件
    if (!Table_ChangeAllStatusToWaiting())
    {
        queueDriverRequest(backendClient, {{QStringLiteral("action"), QStringLiteral("reset")}});
        return;
    }
    //============== 判断是否需要隐藏ETA和剩余时间 ================
    if(Table_model_gif->rowCount()!=0||Table_model_video->rowCount()!=0)
    {
        ui->label_TimeRemain->setVisible(0);
        ui->label_ETA->setVisible(0);
    }
    else
    {
        ui->label_TimeRemain->setVisible(1);
        ui->label_ETA->setVisible(1);
    }
    //============== 数值初始化 ==================
    waifu2x_STOP = false;
    backendClient->setImageJobsStopped(false);
    waifu2x_STOP_confirm = false;
    ThreadNumRunning = 0;
    Progressbar_MaxVal = 0;





    isForceRetryClicked=false;
    ForceRetryCount=1;
    isForceRetryEnabled=true;
    isSuccessiveFailuresDetected_VFI=false;
    //============== 界面初始化 ======================
    ui->checkBox_EnableVFI_Home->setEnabled(0);
    ui->checkBox_FrameInterpolationOnly_Video->setEnabled(0);
    ui->groupBox_FrameInterpolation->setEnabled(0);
    ui->pushButton_BrowserFile->setEnabled(0);
    ui->comboBox_ImageSaveFormat->setEnabled(0);
    ui->spinBox_ImageQualityLevel->setEnabled(0);
    emit Send_Table_EnableSorting(0);//启用文件列表的排序功能
    RemoveFile_FilesList_QAction_FileList->setEnabled(0);
    Apply_CustRes_QAction_FileList->setEnabled(0);
    Cancel_CustRes_QAction_FileList->setEnabled(0);
    this->setAcceptDrops(0);//禁止drop file
    pushButton_Stop_setEnabled_self(1);//启用stop button
    pushButton_Start_setEnabled_self(0);//禁用start button
    OutputSettingsArea_setEnabled(false);
    ui->pushButton_ClearList->setEnabled(0);
    ui->pushButton_RemoveItem->setEnabled(0);
    ui->groupBox_Engine->setEnabled(0);
    ui->groupBox_ScaleRaton_DenoiseLevel->setEnabled(0);
    ui->checkBox_OptGIF->setEnabled(0);
    ui->checkBox_DelOriginal->setEnabled(0);
    ui->checkBox_ReProcFinFiles->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_ReadFileList->setEnabled(0);
    progressbar_clear();
    ui->label_TimeCost->setText(tr("Time taken:NULL"));
    ui->label_ETA->setText(tr("ETA:NULL"));
    ui->label_TimeRemain->setText(tr("Time remaining:NULL"));
    ui->groupBox_video_settings->setEnabled(0);
    QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setEnabled(0);
    ui->pushButton_ForceRetry->setVisible(1);
    ui->checkBox_AutoDetectAlphaChannel->setEnabled(0);
    ui->groupBox_AudioDenoise->setEnabled(0);
    ui->checkBox_ProcessVideoBySegment->setEnabled(0);
    ui->spinBox_SegmentDuration->setEnabled(0);
    ui->comboBox_ImageStyle->setEnabled(0);
    ui->checkBox_PreProcessImage->setEnabled(0);
    ui->checkBox_AlwaysPreProcessAlphaPNG->setEnabled(0);
    on_lineEdit_GPUs_Anime4k_editingFinished();
    on_lineEdit_MultiGPUInfo_Waifu2xCaffe_editingFinished();
    ui->checkBox_ReplaceOriginalFile->setEnabled(0);
    ui->groupBox_CustRes->setEnabled(0);
    ui->checkBox_DisableResize_gif->setEnabled(0);
    //==========
    TimeCost=0;
    TimeCostTimer->start(1000);
    emit Send_TextBrowser_NewMessage(tr("Start processing files."));
    //==========
    PreLoad_Engines_Settings();//预读取引擎设定
    ui->comboBox_ImageStyle_Waifu2xCaffe->setEnabled(0);
    //==========
    Waifu2xMain = QtConcurrent::run(this, &MainWindow::Waifu2xMainThread);//启动waifu2x 主线程
}
/*
主调度线程
*/
int MainWindow::Waifu2xMainThread()
{
    //在table中的状态修改完成前一直block,防止偶发的多线程错误
    QMutex_Table_ChangeAllStatusToWaiting.lock();
    QMutex_Table_ChangeAllStatusToWaiting.unlock();
    //=======================
    Progressbar_MaxVal = queueProgressMax;
    emit Send_PrograssBar_Range_min_max(0, Progressbar_MaxVal);
    QList<QFuture<void>> imageWorkers;
    const auto driverFailure = std::make_shared<std::atomic_bool>(false);
    auto reportRow = [this, driverFailure](int phase, int row, const QString &outcome) {
        const QJsonObject response = queueDriverRequest(backendClient, {
            {QStringLiteral("action"), QStringLiteral("result")},
            {QStringLiteral("phase"), phase},
            {QStringLiteral("row"), row},
            {QStringLiteral("outcome"), outcome},
            {QStringLiteral("stop"), waifu2x_STOP.load()}
        });
        if (response.value(QStringLiteral("ok")).toBool())
            return;
        driverFailure->store(true);
        emit Send_TextBrowser_NewMessage(tr("File queue failed: ")
            + response.value(QStringLiteral("data")).toObject()
                  .value(QStringLiteral("message")).toString());
    };
    auto resetQueue = [&]() {
        const QJsonObject reset = queueDriverRequest(backendClient,
            {{QStringLiteral("action"), QStringLiteral("reset")}});
        if (!reset.value(QStringLiteral("ok")).toBool())
            emit Send_TextBrowser_NewMessage(tr("Unable to reset file queue: ")
                + reset.value(QStringLiteral("data")).toObject()
                      .value(QStringLiteral("message")).toString());
    };
    auto abortQueue = [&]() {
        // Workers retain their slot until the model call has returned.
        for (QFuture<void> &worker : imageWorkers)
            worker.waitForFinished();
        imageWorkers.clear();
        resetQueue();
        QMetaObject::invokeMethod(this, [this] { Waifu2x_Finished_manual(); }, Qt::QueuedConnection);
    };
    auto applyStatus = [this](const QJsonObject &event) {
        const int phase = event.value(QStringLiteral("phase")).toInt();
        const int row = event.value(QStringLiteral("row")).toInt();
        const QString status = event.value(QStringLiteral("status")).toString();
        if (!status.isEmpty())
        {
            if (phase == 0) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(row, status);
            else if (phase == 1) emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(row, status);
            else emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, status);
        }
        const QString diagnostic = event.value(QStringLiteral("diagnostic")).toString();
        if (!diagnostic.isEmpty())
        {
            const QStandardItemModel *model = phase == 0 ? Table_model_image
                : phase == 1 ? Table_model_gif : Table_model_video;
            const QStandardItem *item = model->item(row, 2);
            emit Send_TextBrowser_NewMessage(tr("Unable to access the source folder: ")
                + (item ? item->text() : QString()) + QStringLiteral(" ") + diagnostic);
        }
        if (event.value(QStringLiteral("progress")).toBool()) emit Send_progressbar_Add();
    };
    auto claimRow = [this](int phase, int row, bool exclusive) {
        // 1 = claimed, 0 = queue stopped, -1 = driver failure
        while (true)
        {
            const QJsonObject response = queueDriverRequest(backendClient, {
                {QStringLiteral("action"), QStringLiteral("run")},
                {QStringLiteral("phase"), phase},
                {QStringLiteral("row"), row},
                {QStringLiteral("exclusive"), exclusive},
                {QStringLiteral("stop"), waifu2x_STOP.load()}
            });
            const QJsonObject data = response.value(QStringLiteral("data")).toObject();
            if (!response.value(QStringLiteral("ok")).toBool())
            {
                emit Send_TextBrowser_NewMessage(tr("File queue failed: ")
                    + data.value(QStringLiteral("message")).toString());
                return -1;
            }
            if (data.value(QStringLiteral("ready")).toBool()) return 1;
            if (data.value(QStringLiteral("stopped")).toBool()) return 0;
            Delay_msec_sleep(250);
        }
    };
    auto autoSkip = [&](QStandardItemModel *model, int row, bool video, bool *skip) {
        *skip = false;
        if (!ui->checkBox_AutoSkip_CustomRes->isChecked()
            || (video && ui->checkBox_FrameInterpolationOnly_Video->isChecked()))
            return true;
        const QString path = model->index(row, 2).data().toString();
        const auto resolution = CustRes_lookup(path);
        if (resolution.status == ResolutionLookup::Status::Error) {
            emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
            return false;
        }
        if (resolution.status == ResolutionLookup::Status::Absent) return true;
        const QMap<QString, QString> target = resolution.record;
        QMap<QString, int> source;
        if (video)
            source = video_get_Resolution(path);
        else {
            const auto dimensions = Image_Gif_Read_Resolution(path);
            if (!dimensions) return false;
            source = *dimensions;
        }
        if (source.value(QStringLiteral("width")) <= 0 || source.value(QStringLiteral("height")) <= 0)
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to read source dimensions: ") + path);
            return false;
        }
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("queue_progress")},
            {QStringLiteral("id"), QStringLiteral("auto-skip")},
            {QStringLiteral("action"), QStringLiteral("auto_skip")},
            {QStringLiteral("source_width"), source.value(QStringLiteral("width"))},
            {QStringLiteral("source_height"), source.value(QStringLiteral("height"))},
            {QStringLiteral("target_width"), target.value(QStringLiteral("width")).toInt()},
            {QStringLiteral("target_height"), target.value(QStringLiteral("height")).toInt()}
        }, 3000);
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        if (!response.value(QStringLiteral("ok")).toBool()
            || !data.value(QStringLiteral("skip")).isBool())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to evaluate file queue: ")
                + data.value(QStringLiteral("message")).toString());
            return false;
        }
        *skip = data.value(QStringLiteral("skip")).toBool();
        return true;
    };
    auto prepareImage = [&](int row) {
        bool skipImage = false;
        if (!autoSkip(Table_model_image, row, false, &skipImage))
            return false;
        if (skipImage)
        {
            reportRow(0, row, QStringLiteral("skipped"));
            return true;
        }
        //=========== 判断是不是apng ==========
        const auto animated = APNG_isAnimatedPNG(row);
        if (!animated)
        {
            reportRow(0, row, QStringLiteral("failed"));
            return true;
        }
        if(*animated)
        {
            const int animationEngineIndex = ui->comboBox_Engine_GIF->currentIndex();
            const QJsonObject animationSettings = GifEngineSettings::read(ui,
                animationEngineIndex,
                EngineIdentity::resolve(backendClient, QStringLiteral("gif"),
                                        animationEngineIndex));
            const QString animationEngine = animationSettings.value("engine").toString();
            const QString animationModel = animationSettings.value("model").toString();
            if (animationEngine.isEmpty() || !backendClient->hasCapability(QStringLiteral("process_apng"))
                || !backendClient->runtimeAvailable(animationEngine)
                || (animationEngine != "realcugan-ncnn-vulkan" && animationEngine != "waifu2x-converter"
                    && animationEngine != "anime4k" && animationEngine != "waifu2x-caffe" && animationEngine != "srmd-cuda"
                    && (!backendClient->hasModelRecords() || !backendClient->modelAvailable(animationModel))))
            {
                emit Send_TextBrowser_NewMessage(tr("The selected APNG backend, runtime or model is unavailable: %1 / %2")
                    .arg(animationEngine, animationModel));
                if (!backendClient->runtimeAvailable(animationEngine)) {
                    const QString guidance = EngineRuntimeGuidance(animationEngine);
                    if (!guidance.isEmpty()) emit Send_TextBrowser_NewMessage(guidance);
                }
                reportRow(0, row, QStringLiteral("failed"));
                return true;
            }
            const int claim = claimRow(0, row, true);
            if (claim < 0) return false;
            if (claim == 0) return true;
            APNG_Main(row,true);
            reportRow(0, row, QStringLiteral("finished"));
            return true;
        }
        //=========
        const int ImageEngine = ui->comboBox_Engine_Image->currentIndex();
        using ImageWorker = int (MainWindow::*)(int, bool);
        const ImageWorker workers[] = {
            &MainWindow::Waifu2x_NCNN_Vulkan_Image, &MainWindow::Waifu2x_Converter_Image,
            &MainWindow::SRMD_NCNN_Vulkan_Image, &MainWindow::Anime4k_Image,
            &MainWindow::Waifu2x_Caffe_Image, &MainWindow::Realsr_NCNN_Vulkan_Image,
            &MainWindow::SRMD_CUDA_Image, &MainWindow::RealESRGAN_NCNN_Vulkan_Image,
            &MainWindow::RealCUGAN_NCNN_Vulkan_Image
        };
        if (ImageEngine < 0 || ImageEngine >= int(sizeof(workers) / sizeof(workers[0])))
        {
            emit Send_TextBrowser_NewMessage(tr("Unknown image engine."));
            return false;
        }
        const int claim = claimRow(0, row, false);
        if (claim < 0) return false;
        if (claim == 0) return true;
        // The engine finishes this job and releases its slot.
        mutex_ThreadNumRunning.lock();
        ++ThreadNumRunning;
        mutex_ThreadNumRunning.unlock();
        const ImageWorker worker = workers[ImageEngine];
        imageWorkers.append(QtConcurrent::run([this, worker, row, reportRow] {
            (this->*worker)(row, false);
            reportRow(0, row, QStringLiteral("finished"));
        }));
        return true;
    };
    auto prepareGif = [&](int row) {
        bool skipGif = false;
        if (!autoSkip(Table_model_gif, row, false, &skipGif))
            return false;
        if(skipGif)
        {
            reportRow(1, row, QStringLiteral("skipped"));
            return true;
        }
        //======================= 判断是不是apng =====================
        const QString sourceFileFullPath = Table_model_gif->item(row, 2)->text();
        if (QFileInfo(sourceFileFullPath).suffix().toLower() == "apng")
        {
            const int animationEngineIndex = ui->comboBox_Engine_GIF->currentIndex();
            const QJsonObject animationSettings = GifEngineSettings::read(ui,
                animationEngineIndex,
                EngineIdentity::resolve(backendClient, QStringLiteral("gif"),
                                        animationEngineIndex));
            const QString animationEngine = animationSettings.value("engine").toString();
            const QString animationModel = animationSettings.value("model").toString();
            if (animationEngine.isEmpty() || !backendClient->hasCapability(QStringLiteral("process_apng"))
                || !backendClient->runtimeAvailable(animationEngine)
                || (animationEngine != "realcugan-ncnn-vulkan" && animationEngine != "waifu2x-converter"
                    && animationEngine != "anime4k" && animationEngine != "waifu2x-caffe" && animationEngine != "srmd-cuda"
                    && (!backendClient->hasModelRecords() || !backendClient->modelAvailable(animationModel))))
            {
                emit Send_TextBrowser_NewMessage(tr("The selected APNG backend, runtime or model is unavailable: %1 / %2")
                    .arg(animationEngine, animationModel));
                if (!backendClient->runtimeAvailable(animationEngine)) {
                    const QString guidance = EngineRuntimeGuidance(animationEngine);
                    if (!guidance.isEmpty()) emit Send_TextBrowser_NewMessage(guidance);
                }
                reportRow(1, row, QStringLiteral("failed"));
                return true;
            }
            const int claim = claimRow(1, row, true);
            if (claim < 0) return false;
            if (claim == 0) return true;
            APNG_Main(row,false);
            reportRow(1, row, QStringLiteral("finished"));
            return true;
        }
        //=============== 判断是否需要加入自定义分辨率列表中 ============
        bool isNeedRemoveFromCustResList = false;
        const int claim = claimRow(1, row, true);
        if (claim <= 0)
        {
            if (isNeedRemoveFromCustResList) Gif_RemoveFromCustResList(row);
            return claim == 0;
        }
        //=========
        //是GIF
        RealCUGAN_NCNN_Vulkan_GIF(row);
        //========
        const bool temporaryRemoved = !isNeedRemoveFromCustResList || Gif_RemoveFromCustResList(row);
        if (!temporaryRemoved)
        {
            reportRow(1, row, QStringLiteral("cleanup_failed"));
            return true;
        }
        reportRow(1, row, QStringLiteral("finished"));
        return true;
    };
    auto prepareVideo = [&](int row) {
        bool skipVideo = false;
        if (!autoSkip(Table_model_video, row, true, &skipVideo))
            return false;
        if (skipVideo)
        {
            reportRow(2, row, QStringLiteral("skipped"));
            return true;
        }
        const double ScaleRatio_video = ui->doubleSpinBox_ScaleRatio_video->value();
        const bool isDoubleVideoScaleRatio = (ScaleRatio_video != (int)ScaleRatio_video);
        //=======
        const int VideoEngine = ui->checkBox_FrameInterpolationOnly_Video->isChecked()==true
            ? 99 : ui->comboBox_Engine_Video->currentIndex();
        //=======
        const bool waifuSrmdVideo = VideoEngine == 0 || VideoEngine == 1 || VideoEngine == 2 || VideoEngine == 3 || VideoEngine == 4 || VideoEngine == 6;
        const bool realVideo = VideoEngine == 5 || VideoEngine == 7 || VideoEngine == 8;
        if (VideoEngine != 99 && !waifuSrmdVideo && !realVideo)
        {
            emit Send_TextBrowser_NewMessage(tr("The selected Linux video engine is unavailable."));
            reportRow(2, row, QStringLiteral("failed"));
            return true;
        }
        //=============== 判断是否需要加入自定义分辨率列表中 ============
        bool isNeedRemoveFromCustResList = false;
        if(isDoubleVideoScaleRatio
            && VideoEngine != 99 && !waifuSrmdVideo && !realVideo
            )
        {
            const auto prepared = video_DoubleScaleRatioPrep(row);
            if (!prepared)
            {
                reportRow(2, row, QStringLiteral("failed"));
                return true;
            }
            isNeedRemoveFromCustResList = *prepared;
        }
        //============= 获取时长, 判断是否需要分段处理 =================
        const int claim = claimRow(2, row, true);
        if (claim <= 0)
        {
            if (isNeedRemoveFromCustResList) video_RemoveFromCustResList(row);
            return claim == 0;
        }
        if (VideoEngine == 99)
        {
            Video_Interpolation(row);
        }
        else if (waifuSrmdVideo)
        {
            if (ui->checkBox_ProcessVideoBySegment->isChecked())
                Video_WaifuSrmd_Segmented(row, VideoEngine);
            else
                Video_WaifuSrmd_Whole(row, VideoEngine);
        }
        else if (realVideo)
        {
            Video_RealNCNN(row);
        }
        //=======
        const bool temporaryRemoved = !isNeedRemoveFromCustResList || video_RemoveFromCustResList(row);
        if (!temporaryRemoved)
        {
            reportRow(2, row, QStringLiteral("cleanup_failed"));
            return true;
        }
        reportRow(2, row, QStringLiteral("finished"));
        return true;
    };
    while (true)
    {
        if (driverFailure->load())
        {
            abortQueue();
            return 0;
        }
        const QJsonObject response = queueDriverRequest(backendClient, {
            {QStringLiteral("action"), QStringLiteral("poll")},
            {QStringLiteral("stop"), waifu2x_STOP.load()}
        });
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        if (!response.value(QStringLiteral("ok")).toBool()
            || !data.value(QStringLiteral("events")).isArray())
        {
            emit Send_TextBrowser_NewMessage(tr("File queue failed: ")
                + data.value(QStringLiteral("message")).toString());
            abortQueue();
            return 0;
        }
        for (const QJsonValue &entry : data.value(QStringLiteral("events")).toArray())
        {
            const QJsonObject event = entry.toObject();
            const QString kind = event.value(QStringLiteral("kind")).toString();
            if (kind == QStringLiteral("progress"))
            {
                emit Send_progressbar_Add();
            }
            else if (kind == QStringLiteral("status"))
            {
                applyStatus(event);
            }
            else if (kind == QStringLiteral("phase"))
            {
                if (event.value(QStringLiteral("phase")).toInt() >= 1) isForceRetryEnabled = false;
            }
            else if (kind == QStringLiteral("dispatch"))
            {
                const int phase = event.value(QStringLiteral("phase")).toInt();
                const int row = event.value(QStringLiteral("row")).toInt();
                const bool prepared = phase == 0 ? prepareImage(row)
                    : phase == 1 ? prepareGif(row) : prepareVideo(row);
                if (!prepared)
                {
                    abortQueue();
                    return 0;
                }
            }
            else if (kind == QStringLiteral("stop"))
            {
                waifu2x_STOP_confirm = true;
                return 0;
            }
            else if (kind == QStringLiteral("abort"))
            {
                QMetaObject::invokeMethod(this, [this] { Waifu2x_Finished_manual(); }, Qt::QueuedConnection);
                return 0;
            }
            else if (kind == QStringLiteral("finish"))
            {
                isForceRetryEnabled = true;
                // A stop that arrived after the last poll still ends the queue as stopped.
                if (event.value(QStringLiteral("completed")).toBool() && !waifu2x_STOP.load())
                {
                    QMetaObject::invokeMethod(this, [this] { Waifu2x_Finished(); }, Qt::QueuedConnection);
                }
                else
                {
                    waifu2x_STOP_confirm = true;
                }
                return 0;
            }
            else
            {
                emit Send_TextBrowser_NewMessage(tr("File queue returned an invalid response."));
                abortQueue();
                return 0;
            }
        }
        if (data.value(QStringLiteral("wait")).toBool())
            Delay_msec_sleep(250);
    }
}
/*
正常(非手动停止)时执行的结束代码
*/
void MainWindow::Waifu2x_Finished()
{
    //=================== 提示音 =================================
    QtConcurrent::run(this, &MainWindow::Play_NFSound);
    //===================== 关机 ==============================
    if(!isAlreadyClosed && ui->comboBox_FinishAction->currentIndex()>0)
    {
        //关机前自动保存设置
        bool saveReady = true;
        if (ui->checkBox_AutoSaveSettings->isChecked()) {
            const auto allowed = Settings_AutoSaveAllowed();
            saveReady = allowed.has_value() && (!*allowed || Settings_Save() == 0);
        }
        if (!saveReady)
        {
            QMessageBox::warning(this, tr("Error"), tr("Unable to save settings. The finish action was cancelled."));
        }
        else if (!finishActionPending && !finishCountdownFuture.isRunning() && !finishActionFuture.isRunning())
        {
            AutoFinishAction_Message();
            const int finishAction = ui->comboBox_FinishAction->currentIndex();
            finishStopRequested = false;
            finishActionPending = true;
            finishActionRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            finishCountdownFuture = QtConcurrent::run(this, &MainWindow::SystemShutDown_Countdown, finishAction);
        }
        else
            emit Send_TextBrowser_NewMessage(tr("A finish action is already pending."));
    }
    //==================== 进度条 =================================
    progressbar_SetToMax(Progressbar_MaxVal);
    //=============================================================
    emit Send_TextBrowser_NewMessage(tr("Process finished."));
    emit Send_SystemTray_NewMessage(tr("Process finished."));
    //============================================================
    Waifu2x_Finished_manual();
}
/*
手动停止处理文件时执行的代码
*/
void MainWindow::Waifu2x_Finished_manual()
{
    backendClient->invalidateProgressEstimates();
    currentFileGeneration = ++currentFileIssued;
    currentFileSelected = 0;
    TimeCostTimer->stop();
    //================== 界面恢复 ===============================
    ui->checkBox_EnableVFI_Home->setEnabled(1);
    if(ui->groupBox_FrameInterpolation->isChecked())ui->checkBox_FrameInterpolationOnly_Video->setEnabled(1);
    ui->groupBox_FrameInterpolation->setEnabled(1);
    ui->pushButton_BrowserFile->setEnabled(1);
    ui->comboBox_ImageSaveFormat->setEnabled(1);
    on_comboBox_ImageSaveFormat_currentIndexChanged(1);
    emit Send_Table_EnableSorting(1);//启用文件列表的排序功能
    RemoveFile_FilesList_QAction_FileList->setEnabled(1);
    Apply_CustRes_QAction_FileList->setEnabled(1);
    Cancel_CustRes_QAction_FileList->setEnabled(1);
    this->setAcceptDrops(1);
    pushButton_Stop_setEnabled_self(0);
    pushButton_Start_setEnabled_self(1);
    if(ui->checkBox_ReplaceOriginalFile->isChecked()==false)
    {
        ui->groupBox_OutPut->setEnabled(1);
        OutputSettingsArea_setEnabled(true);
        ui->checkBox_DelOriginal->setEnabled(1);
    }
    ui->pushButton_ClearList->setEnabled(1);
    ui->pushButton_RemoveItem->setEnabled(1);
    ui->groupBox_Engine->setEnabled(1);
    ui->groupBox_ScaleRaton_DenoiseLevel->setEnabled(1);
    ui->checkBox_OptGIF->setEnabled(1);
    ui->checkBox_ReProcFinFiles->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_ReadFileList->setEnabled(1);
    ui->groupBox_video_settings->setEnabled(1);
    if(ui->checkBox_DelOriginal->isChecked())QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setEnabled(1);
    ui->pushButton_ForceRetry->setVisible(0);
    ui->groupBox_AudioDenoise->setEnabled(1);
    ui->checkBox_ProcessVideoBySegment->setEnabled(1);
    if(ui->checkBox_ProcessVideoBySegment->isChecked())
    {
        ui->spinBox_SegmentDuration->setEnabled(1);
    }
    on_comboBox_model_vulkan_currentIndexChanged(0);
    isWaifu2xCaffeEnabled();//判断是否启用caffe图片风格combobox
    CurrentFileProgress_ForceStop();
    backendClient->allowCurrentProgressRecovery();
    ui->checkBox_PreProcessImage->setEnabled(1);
    ui->checkBox_AlwaysPreProcessAlphaPNG->setEnabled(1);
    checkBox_ReplaceOriginalFile_setEnabled_True_Self();
    ui->checkBox_AutoDetectAlphaChannel->setEnabled(1);
    ui->groupBox_CustRes->setEnabled(1);
    ui->checkBox_DisableResize_gif->setEnabled(1);
    //=================== 数值恢复 ================================
    ThreadNumRunning = 0;
    Progressbar_MaxVal = 0;





    TimeCost=0;
    ForceRetryCount=1;
    isForceRetryEnabled=true;
    isSuccessiveFailuresDetected_VFI=false;
    //================= 生成处理报告 =================
    ShowFileProcessSummary();
    //================= 打开输出文件夹 ====================
    if(ui->checkBox_AutoOpenOutputPath->isChecked()==true && ui->checkBox_OutPath_isEnabled->isChecked()==true)OpenOutputFolder();
    //======================
}

/*
移动文件到输出路径
*/
void MainWindow::MoveFileToOutputPath(QString Orginal,QString SourceFilePath)
{
    // Serialize output naming and publication until the core confirms completion.
    QMutexLocker locker(&MoveFile_QMutex);
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("file_movement")},
        {QStringLiteral("id"), QStringLiteral("move-output")},
        {QStringLiteral("action"), QStringLiteral("output")},
        {QStringLiteral("output"), Orginal},
        {QStringLiteral("source"), SourceFilePath},
        {QStringLiteral("directory"), OutPutFolder_main},
        {QStringLiteral("keep_name"), ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
        {QStringLiteral("keep_parent"), ui->checkBox_KeepParentFolder->isChecked()},
        {QStringLiteral("overwrite"), ui->checkBox_OutPath_Overwrite->isChecked()}
    }, 3600000);
    if (!response.value(QStringLiteral("ok")).toBool())
        emit Send_TextBrowser_NewMessage(tr("Unable to move output file: ")
            + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
}
/*
块大小调节 NCNN-Vulkan & Converter
*/
/*
块大小调整按钮 +
*/
int MainWindow::AddTileSize_NCNNVulkan_Converter(int OrginalTileSize)
{
    int TileSize = OrginalTileSize;
    //判断是否为2的幂数
    if((TileSize&(TileSize-1))==0)
    {
        TileSize++;
    }
    if((TileSize&(TileSize-1))!=0)
    {
        for(int intNum=1; true; intNum++)
        {
            int pow_ =pow(2,intNum);
            if(pow_>999999999)
            {
                return OrginalTileSize;
            }
            if(pow_>=TileSize)
            {
                return pow_;
            }
        }
    }
    return OrginalTileSize+1;
}
/*
块大小调整按钮 -
*/
int MainWindow::MinusTileSize_NCNNVulkan_Converter(int OrginalTileSize)
{
    int TileSize = OrginalTileSize;
    //判断是否为2的幂数
    if((TileSize&(TileSize-1))==0)
    {
        TileSize--;
    }
    if((TileSize&(TileSize-1))!=0)
    {
        for(int intNum=1; true; intNum++)
        {
            int pow_ =pow(2,intNum);
            if(pow_>999999999)
            {
                return OrginalTileSize;
            }
            if(pow_>=TileSize)
            {
                return pow(2,intNum-1);
            }
        }
    }
    return OrginalTileSize-1;
}
/*
预读取引擎设定
*/
void MainWindow::PreLoad_Engines_Settings()
{
    //======================
    //Waifu2x-NCNN-Vulkan
    //======================
    if(ui->comboBox_Engine_Image->currentIndex()==0)
    {
        Waifu2x_NCNN_Vulkan_PreLoad_Settings_Str = Waifu2x_NCNN_Vulkan_PreLoad_Settings();
    }
    //======================
    //Waifu2x-Converter
    //======================
    if(ui->comboBox_Engine_Image->currentIndex()==1||ui->comboBox_Engine_GIF->currentIndex()==1||ui->comboBox_Engine_Video->currentIndex()==1)
    {
        Waifu2xConverter_PreLoad_Settings_Str = Waifu2xConverter_PreLoad_Settings();
    }
    //======================
    //SRMD-NCNN-Vulkan
    //======================
    if(ui->comboBox_Engine_Image->currentIndex()==2)
    {
        SrmdNcnnVulkan_PreLoad_Settings_Str = SrmdNcnnVulkan_PreLoad_Settings();
    }
    //======================
    //Anime4k
    //======================
    if(ui->comboBox_Engine_Image->currentIndex()==3||ui->comboBox_Engine_GIF->currentIndex()==3||ui->comboBox_Engine_Video->currentIndex()==2)
    {
        Anime4k_PreLoad_Settings_Str = Anime4k_PreLoad_Settings();
        //预加载HDN等级
        if(ui->checkBox_ACNet_Anime4K->isChecked()&&ui->checkBox_HDNMode_Anime4k->isChecked())
        {
            int HDNDenoiseLevel_value = 0;
            if(ui->comboBox_Engine_Image->currentIndex()==3)//图片
            {
                HDNDenoiseLevel_value = ui->spinBox_DenoiseLevel_image->value();
                if(HDNDenoiseLevel_value>=1&&HDNDenoiseLevel_value<=3)
                {
                    HDNDenoiseLevel_image = " -L "+QString::number(HDNDenoiseLevel_value,10)+" ";
                }
                else
                {
                    HDNDenoiseLevel_image = "";
                }
            }
            if(ui->comboBox_Engine_GIF->currentIndex()==3)//GIF
            {
                HDNDenoiseLevel_value = ui->spinBox_DenoiseLevel_gif->value();
                if(HDNDenoiseLevel_value>=1&&HDNDenoiseLevel_value<=3)
                {
                    HDNDenoiseLevel_gif = " -L "+QString::number(HDNDenoiseLevel_value,10)+" ";
                }
                else
                {
                    HDNDenoiseLevel_gif = "";
                }
            }
            if(ui->comboBox_Engine_Video->currentIndex()==2)//视频
            {
                HDNDenoiseLevel_value = ui->spinBox_DenoiseLevel_video->value();
                if(HDNDenoiseLevel_value>=1&&HDNDenoiseLevel_value<=3)
                {
                    HDNDenoiseLevel_video = " -L "+QString::number(HDNDenoiseLevel_value,10)+" ";
                }
                else
                {
                    HDNDenoiseLevel_video = "";
                }
            }
        }
    }
    //======================
    //Waifu2x-Caffe
    //======================
    if(isWaifu2xCaffeEnabled())
    {
        Waifu2xCaffe_PreLoad_Settings_Str = Waifu2xCaffe_PreLoad_Settings();
    }
    //======================
    //Realsr-NCNN-Vulkan
    //======================
    if(ui->comboBox_Engine_Image->currentIndex()==5)
    {
        Realsr_NCNN_Vulkan_PreLoad_Settings_Str = Realsr_NCNN_Vulkan_PreLoad_Settings();
    }
}
/*
等待引擎IO结束
1.读取初始文件列表
2.获取初始文件大小列表
3.等待数秒,再次读取文件大小判断是否发生IO,若没有IO则返回文件列表.
*/
QStringList MainWindow::WaitForEngineIO(QStringList OutPutFilesFullPathList)
{
    QStringList ExistFileList;
    QString fullpath_tmp;
    for(int i = 0; i < OutPutFilesFullPathList.size(); i++)
    {
        fullpath_tmp= OutPutFilesFullPathList.at(i);
        if(QFile::exists(fullpath_tmp))
        {
            ExistFileList.append(fullpath_tmp);
        }
    }
    QList<qint64> FilesSizeList;
    for(int i = 0; i < ExistFileList.size(); i++)
    {
        QFileInfo finfo(ExistFileList.at(i));
        FilesSizeList.append(finfo.size());
    }
    do
    {
        Delay_sec_sleep(3);
        QList<qint64> FilesSizeList_tmp;
        for(int i = 0; i < ExistFileList.size(); i++)
        {
            QFileInfo finfo(ExistFileList.at(i));
            FilesSizeList_tmp.append(finfo.size());
        }
        if(FilesSizeList_tmp == FilesSizeList)
        {
            break;
        }
        else
        {
            FilesSizeList = FilesSizeList_tmp;
        }
    }
    while (true);
    return ExistFileList;
}
bool MainWindow::WaitForEngineIO_NcnnVulkan(QString path, QStringList *names)
{
    if (!file_getFileNames_in_Folder_nofilter(path, names))
        return false;
    QList<qint64> FilesSizeList;
    for(int i = 0; i < names->size(); i++)
    {
        QFileInfo finfo(path+"/"+names->at(i));
        FilesSizeList.append(finfo.size());
    }
    do
    {
        Delay_sec_sleep(3);
        QList<qint64> FilesSizeList_tmp;
        for(int i = 0; i < names->size(); i++)
        {
            QFileInfo finfo(path+"/"+names->at(i));
            FilesSizeList_tmp.append(finfo.size());
        }
        if(FilesSizeList_tmp == FilesSizeList)
        {
            break;
        }
        else
        {
            FilesSizeList = FilesSizeList_tmp;
        }
    }
    while (true);
    return true;
}
/*
恢复拆分帧文件夹
*/
void MainWindow::Restore_SplitFramesFolderPath(QString SplitFramesFolderPath, QStringList GPU_SplitFramesFolderPath_List)
{
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("file_movement")},
        {QStringLiteral("id"), QStringLiteral("restore-frames")},
        {QStringLiteral("action"), QStringLiteral("merge_frames")},
        {QStringLiteral("sources"), QJsonArray::fromStringList(GPU_SplitFramesFolderPath_List)},
        {QStringLiteral("destination"), SplitFramesFolderPath},
        {QStringLiteral("strip_extra_extensions"), false},
        {QStringLiteral("remove_sources"), true}
    }, 3600000);
    if (!response.value(QStringLiteral("ok")).toBool())
        emit Send_TextBrowser_NewMessage(tr("Unable to restore frame files: ")
            + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
}
/*
复制一个文件夹的内容到另一个文件夹 Ncnn Vulkan
*/
bool MainWindow::file_MoveFiles_Folder_NcnnVulkanFolderProcess(QString Old_folder, QString New_folder, bool Delete_)
{
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("file_movement")},
        {QStringLiteral("id"), QStringLiteral("move-frames")},
        {QStringLiteral("action"), QStringLiteral("merge_frames")},
        {QStringLiteral("sources"), QJsonArray{Old_folder}},
        {QStringLiteral("destination"), New_folder},
        {QStringLiteral("strip_extra_extensions"), true},
        {QStringLiteral("remove_sources"), Delete_}
    }, 3600000);
    if (!response.value(QStringLiteral("ok")).toBool()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to move frame files: ")
            + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        return false;
    }
    return true;
}
/*
生成处理总结报告
*/
void MainWindow::ShowFileProcessSummary()
{
    QJsonArray statuses;
    QStringList paths;
    const QList<QStandardItemModel *> models{Table_model_image, Table_model_gif, Table_model_video};
    for (const QStandardItemModel *model : models)
        for (int row = 0; row < model->rowCount(); ++row)
        {
            statuses.append(model->index(row, 1).data().toString());
            paths.append(model->index(row, 2).data().toString());
        }
    const bool popup = ui->checkBox_SummaryPopup->isChecked();
    const bool includeSkipped = ui->checkBox_AutoSkip_CustomRes->isChecked();
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_summary")},
        {QStringLiteral("id"), QStringLiteral("queue-summary")},
        {QStringLiteral("statuses"), statuses},
        {QStringLiteral("include_skipped"), includeSkipped},
        {QStringLiteral("popup"), popup}
    }, 30000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || !data.value(QStringLiteral("failed")).isArray()
        || !data.value(QStringLiteral("finished")).isDouble()
        || !data.value(QStringLiteral("skipped")).isDouble()
        || data.value(QStringLiteral("total")).toInt(-1) != paths.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to summarize file queue: ")
            + data.value(QStringLiteral("message")).toString());
        return;
    }
    const QJsonArray failed = data.value(QStringLiteral("failed")).toArray();
    QString failedList = QStringLiteral("\n");
    for (const QJsonValue &entry : failed)
    {
        const int index = entry.toInt(-1);
        if (index < 0 || index >= paths.size())
        {
            emit Send_TextBrowser_NewMessage(tr("Invalid file queue summary."));
            return;
        }
        failedList.append(tr("Failed: [") + paths.at(index) + QStringLiteral("]\n"));
    }
    if (!failed.isEmpty()) emit Send_TextBrowser_NewMessage(failedList);
    if (!popup) return;
    QString summary = tr("Total: ") + QString::number(paths.size())
        + QStringLiteral("\n\n") + tr("Finished: ") + QString::number(data.value(QStringLiteral("finished")).toInt())
        + QStringLiteral("\n\n") + tr("Failed: ") + QString::number(failed.size());
    if (includeSkipped)
        summary += QStringLiteral("\n\n") + tr("Skipped: ") + QString::number(data.value(QStringLiteral("skipped")).toInt());
    if (!failed.isEmpty())
        summary += QStringLiteral("\n\n") + tr("Info of failed files will be listed in the text browser at the bottom of the GUI.");
    QMessageBox *message = new QMessageBox();
    message->setWindowTitle(tr("Summary"));
    message->setText(summary);
    message->setIcon(QMessageBox::Information);
    message->setModal(true);
    message->show();
}
