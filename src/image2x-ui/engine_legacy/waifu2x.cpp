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
#ifdef PLATFORM_LINUX
#include "gif_engine_settings.h"
#include <QImageReader>
#include <memory>

static QJsonObject queueSlotRequest(BackendClient *backend, const QString &action, int value = 0)
{
    QJsonObject request{{QStringLiteral("type"), QStringLiteral("queue_slots")},
                        {QStringLiteral("id"), QStringLiteral("queue-slots")},
                        {QStringLiteral("action"), action}};
    if (action == QStringLiteral("start"))
        request.insert(QStringLiteral("limit"), value);
    else if (action == QStringLiteral("acquire") || action == QStringLiteral("release"))
        request.insert(QStringLiteral("row"), value);
    return backend->runRequestBlocking(request, 3000);
}
#endif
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
#ifndef PLATFORM_LINUX
    if(!ValidateRuntimeDependencies(true))
    {
        return;
    }
#endif
    //======================================
    //      判断文件列表是否全部处理完成
    //======================================
#ifdef PLATFORM_LINUX
    QJsonArray statuses;
    const QList<QStandardItemModel *> queueModels{Table_model_image, Table_model_gif, Table_model_video};
    for (const QStandardItemModel *model : queueModels)
        for (int row = 0; row < model->rowCount(); ++row)
            statuses.append(model->index(row, 1).data().toString());
    const QJsonObject planResponse = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_plan")},
        {QStringLiteral("id"), QStringLiteral("queue-plan")},
        {QStringLiteral("statuses"), statuses},
        {QStringLiteral("phase_counts"), QJsonArray{Table_model_image->rowCount(), Table_model_gif->rowCount(), Table_model_video->rowCount()}},
        {QStringLiteral("reprocess_finished"), ui->checkBox_ReProcFinFiles->isChecked()}
    }, 30000);
    const QJsonObject plan = planResponse.value(QStringLiteral("data")).toObject();
    const QJsonArray scheduled = plan.value(QStringLiteral("scheduled")).toArray();
    const QJsonArray resetStatuses = plan.value(QStringLiteral("statuses")).toArray();
    const QJsonArray phases = plan.value(QStringLiteral("phases")).toArray();
    if (!planResponse.value(QStringLiteral("ok")).toBool()
        || scheduled.size() != statuses.size()
        || resetStatuses.size() != statuses.size()
        || phases.size() != 3
        || !plan.value(QStringLiteral("initial_count")).isDouble()
        || plan.value(QStringLiteral("progress_max")).toInt(-1) != statuses.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan file queue: ")
            + plan.value(QStringLiteral("message")).toString());
        return;
    }
    for (const QJsonValue &entry : scheduled)
        if (!entry.isBool())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to plan file queue: invalid response."));
            return;
        }
    for (const QJsonValue &entry : resetStatuses)
        if (!entry.isString())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to plan file queue: invalid response."));
            return;
        }
    for (int phase = 0; phase < 3; ++phase)
    {
        if (!phases.at(phase).isArray()
            || phases.at(phase).toArray().size() != queueModels.at(phase)->rowCount())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to plan file queue: invalid phase."));
            return;
        }
        const QJsonArray rows = phases.at(phase).toArray();
        for (int index = 0; index < rows.size(); ++index)
        {
            const QJsonObject row = rows.at(index).toObject();
            if (row.value(QStringLiteral("row")).toInt(-1) != index
                || !row.value(QStringLiteral("run")).isBool())
            {
                emit Send_TextBrowser_NewMessage(tr("Unable to plan file queue: invalid row."));
                return;
            }
        }
        queuePhases[phase] = rows;
    }
    queueProgressMax = plan.value(QStringLiteral("progress_max")).toInt();
    const bool noEligibleFiles = plan.value(QStringLiteral("initial_count")).toInt() == 0;
#else
    int rowCount_image = Table_model_image->rowCount();
    int rowCount_image_cache = rowCount_image;
    int rowCount_gif = Table_model_gif->rowCount();
    int rowCount_gif_cache = rowCount_gif;
    int rowCount_video = Table_model_video->rowCount();
    int rowCount_video_cache = rowCount_video;
    //检查图片文件列表
    for ( int RowNum = 0; RowNum < rowCount_image; RowNum++ )
    {
        if(ui->checkBox_ReProcFinFiles->isChecked()==false)
        {
            if(Table_model_image->item(RowNum,1)->text().toLower().contains("finished"))
            {
                rowCount_image_cache--;
                continue;
            }
        }
        if(Table_model_image->item(RowNum,1)->text().toLower().contains("deleted"))
        {
            rowCount_image_cache--;
            continue;
        }
    }
    //检查GIF文件列表
    for ( int RowNum = 0; RowNum < rowCount_gif; RowNum++ )
    {
        if(ui->checkBox_ReProcFinFiles->isChecked()==false)
        {
            if(Table_model_gif->item(RowNum,1)->text().toLower().contains("finished"))
            {
                rowCount_gif_cache--;
                continue;
            }
        }
        if(Table_model_gif->item(RowNum,1)->text().toLower().contains("deleted"))
        {
            rowCount_gif_cache--;
            continue;
        }
    }
    //检查视频文件列表
    for ( int RowNum = 0; RowNum < rowCount_video; RowNum++ )
    {
        if(ui->checkBox_ReProcFinFiles->isChecked()==false)
        {
            if(Table_model_video->item(RowNum,1)->text().toLower().contains("finished"))
            {
                rowCount_video_cache--;
                continue;
            }
        }
        if(Table_model_video->item(RowNum,1)->text().toLower().contains("deleted"))
        {
            rowCount_video_cache--;
            continue;
        }
    }
    //判断是否剩余可处理的文件
    const bool noEligibleFiles = rowCount_image_cache+rowCount_gif_cache+rowCount_video_cache==0;
#endif
#ifdef PLATFORM_LINUX
    bool scheduledVideo = false;
    for (const QJsonValue &entry : queuePhases[2])
        scheduledVideo = scheduledVideo || entry.toObject().value(QStringLiteral("run")).toBool();
    if (!ValidateRuntimeDependencies(scheduledVideo))
        return;
#endif
    if(noEligibleFiles)
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("Unable to start processing files: All files in Files list are Finished or Deleted.\n\nTip: You can enable [Re-process finished files] if you wanna re-process finished files."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
        return;
    }
#ifdef PLATFORM_LINUX
    const QJsonObject slotResponse = queueSlotRequest(backendClient, QStringLiteral("start"),
                                               qMax(1, ui->spinBox_ThreadNum_image->value()));
    if (!slotResponse.value(QStringLiteral("ok")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to start file queue: ")
            + slotResponse.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        return;
    }
    const QJsonObject configure = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_slots")},
        {QStringLiteral("id"), QStringLiteral("queue-configure")},
        {QStringLiteral("action"), QStringLiteral("configure")},
        {QStringLiteral("phases"), QJsonArray{queuePhases[0], queuePhases[1], queuePhases[2]}}
    }, 30000);
    if (!configure.value(QStringLiteral("ok")).toBool())
    {
        queueSlotRequest(backendClient, QStringLiteral("reset"));
        emit Send_TextBrowser_NewMessage(tr("Unable to configure file queue: ")
            + configure.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        return;
    }
#endif
    //正式开始处理列表内的文件
    if (!Table_ChangeAllStatusToWaiting())
    {
#ifdef PLATFORM_LINUX
        queueSlotRequest(backendClient, QStringLiteral("reset"));
#endif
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
    ThreadNumMax = 0;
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
    int rowCount_image = Table_model_image->rowCount();
    int rowCount_gif = Table_model_gif->rowCount();
    int rowCount_video = Table_model_video->rowCount();
    //=======================
#ifdef PLATFORM_LINUX
    Progressbar_MaxVal = queueProgressMax;
#else
    Progressbar_MaxVal = rowCount_image + rowCount_gif + rowCount_video;
#endif


    emit Send_PrograssBar_Range_min_max(0, Progressbar_MaxVal);
#ifdef PLATFORM_LINUX
    QList<QFuture<void>> imageWorkers;
    const auto slotFailure = std::make_shared<std::atomic_bool>(false);
    auto waitForSlots = [&](const QString &action, int row, bool *cancelled = nullptr) {
        if (cancelled) *cancelled = false;
        while (!slotFailure->load())
        {
            const QJsonObject response = queueSlotRequest(backendClient, action, row);
            if (!response.value(QStringLiteral("ok")).toBool())
            {
                emit Send_TextBrowser_NewMessage(tr("File queue failed: ")
                    + response.value(QStringLiteral("data")).toObject()
                          .value(QStringLiteral("message")).toString());
                return false;
            }
            const QString key = action == QStringLiteral("acquire")
                ? QStringLiteral("acquired") : QStringLiteral("drained");
            const QJsonValue ready = response.value(QStringLiteral("data")).toObject().value(key);
            if (!ready.isBool())
            {
                emit Send_TextBrowser_NewMessage(tr("File queue returned an invalid response."));
                return false;
            }
            if (ready.toBool())
                return true;
            if (waifu2x_STOP && action == QStringLiteral("acquire"))
            {
                if (cancelled) *cancelled = true;
                return false;
            }
            Delay_msec_sleep(250);
        }
        return false;
    };
    auto abortQueue = [&]() {
        // Workers retain their slot until the model call has returned.
        for (QFuture<void> &worker : imageWorkers)
            worker.waitForFinished();
        const QJsonObject reset = queueSlotRequest(backendClient, QStringLiteral("reset"));
        if (!reset.value(QStringLiteral("ok")).toBool())
            emit Send_TextBrowser_NewMessage(tr("Unable to reset file queue: ")
                + reset.value(QStringLiteral("data")).toObject()
                      .value(QStringLiteral("message")).toString());
        if (waifu2x_STOP)
            waifu2x_STOP_confirm = true;
        else
            QMetaObject::invokeMethod(this, [this] { Waifu2x_Finished_manual(); }, Qt::QueuedConnection);
    };
    auto nextRow = [&](int phase, QJsonObject *row) {
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("queue_slots")},
            {QStringLiteral("id"), QStringLiteral("queue-next")},
            {QStringLiteral("action"), QStringLiteral("next")},
            {QStringLiteral("phase"), phase}
        }, 3000);
        *row = response.value(QStringLiteral("data")).toObject();
        if (!response.value(QStringLiteral("ok")).toBool()
            || !row->value(QStringLiteral("done")).isBool()
            || (!row->value(QStringLiteral("done")).toBool()
                && (!row->value(QStringLiteral("row")).isDouble()
                    || !row->value(QStringLiteral("run")).isBool())))
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to advance file queue: ")
                + row->value(QStringLiteral("message")).toString());
            return false;
        }
        return true;
    };
    auto exclusive = [&](const QString &action, int phase, int row) {
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("queue_slots")},
            {QStringLiteral("id"), QStringLiteral("queue-exclusive")},
            {QStringLiteral("action"), action},
            {QStringLiteral("phase"), phase},
            {QStringLiteral("row"), row}
        }, 3000);
        if (!response.value(QStringLiteral("ok")).toBool())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to update file worker: ")
                + response.value(QStringLiteral("data")).toObject()
                      .value(QStringLiteral("message")).toString());
            return false;
        }
        return true;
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
    auto preflight = [&](int phase, int row, const QString &outcome, const QString &source, bool *proceed) {
        const QJsonObject response = backendClient->runRequestBlocking({
            {"type", "queue_progress"}, {"id", "queue-preflight"},
            {"action", "preflight"}, {"outcome", outcome}, {"source", source}
        }, 3000);
        const QJsonObject data = response.value("data").toObject();
        if (!response.value("ok").toBool()
            || response.value("event").toString() != QStringLiteral("queue_progress")
            || !data.value("status").isString() || !data.value("progress").isBool()
            || !data.value("proceed").isBool() || !data.value("diagnostic").isString()) {
            emit Send_TextBrowser_NewMessage(tr("Unable to evaluate file preflight: ")
                + data.value("message").toString());
            return false;
        }
        *proceed = data.value("proceed").toBool();
        const QString status = data.value("status").toString();
        const bool progress = data.value("progress").toBool();
        if ((*proceed && (!status.isEmpty() || progress || outcome != "check_writable"))
            || (!*proceed && ((status != "Failed" && status != "Skipped" && status != "Interrupted")
                || progress != (status != "Interrupted" && outcome != "cleanup_failed")
                || (outcome == "cancelled" && status != "Interrupted")
                || (outcome == "failed" && status != "Failed")
                || (outcome == "cleanup_failed" && status != "Failed")
                || (outcome == "skipped" && status != "Skipped")
                || (outcome == "check_writable" && status != "Failed")))) {
            emit Send_TextBrowser_NewMessage(tr("File preflight returned an invalid response."));
            return false;
        }
        if (!status.isEmpty()) {
            if (phase == 0) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(row, status);
            else if (phase == 1) emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(row, status);
            else emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, status);
        }
        const QString diagnostic = data.value("diagnostic").toString();
        if (!diagnostic.isEmpty())
            emit Send_TextBrowser_NewMessage(tr("Unable to access the source folder: ") + source + " " + diagnostic);
        if (progress) emit Send_progressbar_Add();
        return true;
    };
#endif
    if(rowCount_image>0)
    {
        int ImageEngine = ui->comboBox_Engine_Image->currentIndex();
#ifdef PLATFORM_LINUX
        while (true)
        {
            QJsonObject plannedRow;
            if (!nextRow(0, &plannedRow)) { abortQueue(); return 0; }
            if (plannedRow.value(QStringLiteral("done")).toBool()) break;
            const int currentRowNumber = plannedRow.value(QStringLiteral("row")).toInt();
#else
        for ( int currentRowNumber = 0; currentRowNumber < rowCount_image; currentRowNumber++ )
        {
#endif
            if(waifu2x_STOP)
            {
#ifdef PLATFORM_LINUX
                if (plannedRow.value(QStringLiteral("run")).toBool()) {
                    bool proceed = false;
                    if (!preflight(0, currentRowNumber, "cancelled", QString(), &proceed))
                    { abortQueue(); return 0; }
                }
                abortQueue();
#else
                while (ThreadNumRunning > 0)
                {
                    Delay_msec_sleep(750);
                }
                waifu2x_STOP_confirm = true;
#endif
                return 0;//如果启用stop位,则直接return
            }
            //=============== 判断状态 ================
#ifdef PLATFORM_LINUX
            if (!plannedRow.value(QStringLiteral("run")).toBool())
            {
                emit Send_progressbar_Add();
                continue;
            }
#else
            if(ui->checkBox_ReProcFinFiles->isChecked()==false)
            {
                if(Table_model_image->item(currentRowNumber,1)->text().toLower().contains("finished"))
                {
                    emit Send_progressbar_Add();
                    continue;
                }
            }
            if(Table_model_image->item(currentRowNumber,1)->text().toLower().contains("deleted"))
            {
                emit Send_progressbar_Add();
                continue;
            }
#endif
            //============== 判断权限 =====================
#ifdef PLATFORM_LINUX
            bool writableImage = false;
            if (!preflight(0, currentRowNumber, "check_writable",
                           Table_model_image->item(currentRowNumber, 2)->text(), &writableImage))
            { abortQueue(); return 0; }
            if (!writableImage) continue;
#else
            if(file_isFilesFolderWritable_row_image(currentRowNumber)==false)
            {
                emit Send_progressbar_Add();
                continue;
            }
#endif
            //============ 自动跳过高分辨率文件 ===================
#ifdef PLATFORM_LINUX
            bool skipImage = false;
            if (!autoSkip(Table_model_image, currentRowNumber, false, &skipImage))
            {
                abortQueue();
                return 0;
            }
            if (skipImage)
#else
            const auto skipImage = Image_Gif_AutoSkip_CustRes(currentRowNumber,false);
            if (!skipImage) {
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
                emit Send_progressbar_Add();
                continue;
            }
            if(*skipImage)
#endif
            {
#ifdef PLATFORM_LINUX
                bool proceed = false;
                if (!preflight(0, currentRowNumber, "skipped", QString(), &proceed))
                { abortQueue(); return 0; }
#else
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Skipped");
#endif
                continue;
            }
            //=========== 判断是不是apng ==========
            const auto animated = APNG_isAnimatedPNG(currentRowNumber);
            if (!animated)
            {
#ifdef PLATFORM_LINUX
                bool proceed = false;
                if (!preflight(0, currentRowNumber, "failed", QString(), &proceed))
                { abortQueue(); return 0; }
#else
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
                emit Send_progressbar_Add();
#endif
                continue;
            }
            if(*animated)
            {
#ifdef PLATFORM_LINUX
                const QJsonObject animationSettings = GifEngineSettings::read(ui);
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
                    bool proceed = false;
                    if (!preflight(0, currentRowNumber, "failed", QString(), &proceed))
                    { abortQueue(); return 0; }
                    continue;
                }
#endif
                //等待其他线程结束
#ifdef PLATFORM_LINUX
                if (!waitForSlots(QStringLiteral("drain"), 0))
                {
                    abortQueue();
                    return 0;
                }
                for (QFuture<void> &worker : imageWorkers)
                    worker.waitForFinished();
                imageWorkers.clear();
                if (slotFailure->load())
                {
                    abortQueue();
                    return 0;
                }
#else
                while (ThreadNumRunning > 0)
                {
                    Delay_msec_sleep(750);
                }
#endif
#ifdef PLATFORM_LINUX
                if (!exclusive(QStringLiteral("begin_exclusive"), 0, currentRowNumber))
                { abortQueue(); return 0; }
#endif
                APNG_Main(currentRowNumber,true);
#ifdef PLATFORM_LINUX
                if (!exclusive(QStringLiteral("end_exclusive"), 0, currentRowNumber))
                { abortQueue(); return 0; }
#endif
                continue;
            }
            //=========
            ThreadNumMax = qMax(1, ui->spinBox_ThreadNum_image->value());//获取image线程数量最大值
            //====================================================================================
#ifdef PLATFORM_LINUX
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
                abortQueue();
                return 0;
            }
            bool slotCancelled = false;
            if (!waitForSlots(QStringLiteral("acquire"), currentRowNumber, &slotCancelled))
            {
                if (slotCancelled) {
                    bool proceed = false;
                    if (!preflight(0, currentRowNumber, "cancelled", QString(), &proceed))
                    { abortQueue(); return 0; }
                }
                abortQueue();
                return 0;
            }
            mutex_ThreadNumRunning.lock();
            ++ThreadNumRunning;
            mutex_ThreadNumRunning.unlock();
            const ImageWorker worker = workers[ImageEngine];
            imageWorkers.append(QtConcurrent::run([this, worker, currentRowNumber, slotFailure] {
                (this->*worker)(currentRowNumber, false);
                const QJsonObject response = queueSlotRequest(backendClient, QStringLiteral("release"), currentRowNumber);
                if (!response.value(QStringLiteral("ok")).toBool())
                {
                    slotFailure->store(true);
                    emit Send_TextBrowser_NewMessage(tr("Unable to release file queue slot: ")
                        + response.value(QStringLiteral("data")).toObject()
                              .value(QStringLiteral("message")).toString());
                }
            }));
#else
            switch(ImageEngine)
            {
                case 0:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::Waifu2x_NCNN_Vulkan_Image, currentRowNumber, false);
                        break;
                    }
                case 1:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::Waifu2x_Converter_Image, currentRowNumber, false);
                        break;
                    }
                case 2:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::SRMD_NCNN_Vulkan_Image, currentRowNumber, false);
                        break;
                    }
                case 3:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::Anime4k_Image, currentRowNumber, false);
                        break;
                    }
                case 4:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::Waifu2x_Caffe_Image, currentRowNumber, false);
                        break;
                    }
                case 5:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::Realsr_NCNN_Vulkan_Image, currentRowNumber, false);
                        break;
                    }
                case 6:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::SRMD_CUDA_Image, currentRowNumber, false);
                        break;
                    }
                case 7:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::RealESRGAN_NCNN_Vulkan_Image, currentRowNumber, false);
                        break;
                    }
                case 8:
                    {
                        mutex_ThreadNumRunning.lock();
                        ThreadNumRunning++;//线程数量统计+1
                        mutex_ThreadNumRunning.unlock();
                        QtConcurrent::run(this, &MainWindow::RealCUGAN_NCNN_Vulkan_Image, currentRowNumber, false);
                        break;
                    }
            }
            //================
            while (ThreadNumRunning >= ThreadNumMax)
            {
                Delay_msec_sleep(750);
            }
#endif
        }
    }
#ifdef PLATFORM_LINUX
    if (!waitForSlots(QStringLiteral("drain"), 0))
    {
        abortQueue();
        return 0;
    }
    for (QFuture<void> &worker : imageWorkers)
        worker.waitForFinished();
    if (slotFailure->load())
    {
        abortQueue();
        return 0;
    }
#else
    while (ThreadNumRunning>0)
    {
        Delay_msec_sleep(750);
    }
#endif
    mutex_ThreadNumRunning.lock();
    ThreadNumRunning=0;//线程数量统计+1
    mutex_ThreadNumRunning.unlock();
    //=========================================================
    //                   GIF 线程调度
    //===========================================================
    isForceRetryEnabled=false;
    if(rowCount_gif>0)
    {
#ifndef PLATFORM_LINUX
        double ScaleRatio_Gif = ui->doubleSpinBox_ScaleRatio_gif->value();
        bool isDoubleGifScaleRatio = (ScaleRatio_Gif != (int)ScaleRatio_Gif);
        //=====
        int GIFEngine = ui->comboBox_Engine_GIF->currentIndex();
#endif
#ifdef PLATFORM_LINUX
        while (true)
        {
            QJsonObject plannedRow;
            if (!nextRow(1, &plannedRow)) { abortQueue(); return 0; }
            if (plannedRow.value(QStringLiteral("done")).toBool()) break;
            const int currentRowNumber = plannedRow.value(QStringLiteral("row")).toInt();
#else
        for ( int currentRowNumber = 0; currentRowNumber < rowCount_gif; currentRowNumber++ )
        {
#endif
            if(waifu2x_STOP)
            {
#ifdef PLATFORM_LINUX
                if (plannedRow.value(QStringLiteral("run")).toBool()) {
                    bool proceed = false;
                    if (!preflight(1, currentRowNumber, "cancelled", QString(), &proceed))
                    { abortQueue(); return 0; }
                }
                abortQueue();
#else
                waifu2x_STOP_confirm = true;
#endif
                return 0;//如果启用stop位,则直接return
            }
            //=============== 判断状态 ================
#ifdef PLATFORM_LINUX
            if (!plannedRow.value(QStringLiteral("run")).toBool())
            {
                emit Send_progressbar_Add();
                continue;
            }
#else
            if(ui->checkBox_ReProcFinFiles->isChecked()==false)
            {
                if(Table_model_gif->item(currentRowNumber,1)->text().toLower().contains("finished"))
                {
                    emit Send_progressbar_Add();
                    continue;
                }
            }
            if(Table_model_gif->item(currentRowNumber,1)->text().toLower().contains("deleted"))
            {
                emit Send_progressbar_Add();
                continue;
            }
#endif
            //============== 判断权限 =====================
#ifdef PLATFORM_LINUX
            bool writableGif = false;
            if (!preflight(1, currentRowNumber, "check_writable",
                           Table_model_gif->item(currentRowNumber, 2)->text(), &writableGif))
            { abortQueue(); return 0; }
            if (!writableGif) continue;
#else
            if(file_isFilesFolderWritable_row_gif(currentRowNumber)==false)
            {
                emit Send_progressbar_Add();
                continue;
            }
#endif
            //============ 自动跳过高分辨率文件 ===================
#ifdef PLATFORM_LINUX
            bool skipGif = false;
            if (!autoSkip(Table_model_gif, currentRowNumber, false, &skipGif))
            {
                abortQueue();
                return 0;
            }
            if(skipGif)
#else
            const auto skipGif = Image_Gif_AutoSkip_CustRes(currentRowNumber,true);
            if (!skipGif) {
                emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
                emit Send_progressbar_Add();
                continue;
            }
            if(*skipGif)
#endif
            {
#ifdef PLATFORM_LINUX
                bool proceed = false;
                if (!preflight(1, currentRowNumber, "skipped", QString(), &proceed))
                { abortQueue(); return 0; }
#else
                emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Skipped");
#endif
                continue;
            }
            //======================= 判断是不是apng =====================
            QString sourceFileFullPath = Table_model_gif->item(currentRowNumber,2)->text();
            QFileInfo fileinfo_sourceFileFullPath(sourceFileFullPath);
            if(fileinfo_sourceFileFullPath.suffix().toLower() == "apng")
            {
#ifdef PLATFORM_LINUX
                if (!exclusive(QStringLiteral("begin_exclusive"), 1, currentRowNumber))
                { abortQueue(); return 0; }
#endif
                mutex_ThreadNumRunning.lock();
                ThreadNumRunning=1;//线程数量统计+1
                mutex_ThreadNumRunning.unlock();
                //========
                APNG_Main(currentRowNumber,false);
                //========
                mutex_ThreadNumRunning.lock();
                ThreadNumRunning=0;//线程数量统计+1
                mutex_ThreadNumRunning.unlock();
#ifdef PLATFORM_LINUX
                if (!exclusive(QStringLiteral("end_exclusive"), 1, currentRowNumber))
                { abortQueue(); return 0; }
#endif
                //=======
                continue;
            }
            //=============== 判断是否需要加入自定义分辨率列表中 ============
            bool isNeedRemoveFromCustResList = false;
#ifndef PLATFORM_LINUX
            if(isDoubleGifScaleRatio
                )
            {
                const auto prepared = Gif_DoubleScaleRatioPrep(currentRowNumber);
                if (!prepared)
                {
#ifdef PLATFORM_LINUX
                    bool proceed = false;
                    if (!preflight(1, currentRowNumber, "failed", QString(), &proceed))
                    { abortQueue(); return 0; }
#else
                    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
                    emit Send_progressbar_Add();
#endif
                    continue;
                }
                isNeedRemoveFromCustResList = *prepared;
            }
#endif
            //=========
#ifdef PLATFORM_LINUX
            if (!exclusive(QStringLiteral("begin_exclusive"), 1, currentRowNumber))
            {
                if (isNeedRemoveFromCustResList) Gif_RemoveFromCustResList(currentRowNumber);
                abortQueue(); return 0;
            }
#endif
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning=1;//线程数量统计+1
            mutex_ThreadNumRunning.unlock();
            //=========
            //是GIF
#ifdef PLATFORM_LINUX
            RealCUGAN_NCNN_Vulkan_GIF(currentRowNumber);
#else
            switch(GIFEngine)
            {
                case 0:
                    {
                        Waifu2x_NCNN_Vulkan_GIF(currentRowNumber);
                        break;
                    }
                case 1:
                    {
                        Waifu2x_Converter_GIF(currentRowNumber);
                        break;
                    }
                case 2:
                    {
                        SRMD_NCNN_Vulkan_GIF(currentRowNumber);
                        break;
                    }
                case 3:
                    {
                        Anime4k_GIF(currentRowNumber);
                        break;
                    }
                case 4:
                    {
                        Waifu2x_Caffe_GIF(currentRowNumber);
                        break;
                    }
                case 5:
                    {
                        Realsr_NCNN_Vulkan_GIF(currentRowNumber);
                        break;
                    }
                case 6:
                    {
                        SRMD_CUDA_GIF(currentRowNumber);
                        break;
                    }
            }
#endif
            //========
            const bool temporaryRemoved = !isNeedRemoveFromCustResList || Gif_RemoveFromCustResList(currentRowNumber);
#ifndef PLATFORM_LINUX
            if (!temporaryRemoved)
                emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
#endif
            //========
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning=0;//线程数量统计+1
            mutex_ThreadNumRunning.unlock();
            if (!temporaryRemoved) {
#ifdef PLATFORM_LINUX
                bool proceed = false;
                if (!preflight(1, currentRowNumber, "cleanup_failed", QString(), &proceed))
                { abortQueue(); return 0; }
                abortQueue();
#endif
                return 0;
            }
#ifdef PLATFORM_LINUX
            if (!exclusive(QStringLiteral("end_exclusive"), 1, currentRowNumber))
            { abortQueue(); return 0; }
#endif
        }
    }
    //=========================================================
    //                   视频 线程调度
    //===========================================================
    if(rowCount_video>0)
    {
        double ScaleRatio_video = ui->doubleSpinBox_ScaleRatio_video->value();
        bool isDoubleVideoScaleRatio = (ScaleRatio_video != (int)ScaleRatio_video);
        //=======
        int VideoEngine = 0;
        if(ui->checkBox_FrameInterpolationOnly_Video->isChecked()==true)
        {
            //仅插帧
            VideoEngine=99;
        }
        else
        {
            VideoEngine = ui->comboBox_Engine_Video->currentIndex();
        }
        //=======
#ifdef PLATFORM_LINUX
        while (true)
        {
            QJsonObject plannedRow;
            if (!nextRow(2, &plannedRow)) { abortQueue(); return 0; }
            if (plannedRow.value(QStringLiteral("done")).toBool()) break;
            const int currentRowNumber = plannedRow.value(QStringLiteral("row")).toInt();
#else
        for ( int currentRowNumber = 0; currentRowNumber<rowCount_video; currentRowNumber++ )
        {
#endif
            if(waifu2x_STOP)
            {
#ifdef PLATFORM_LINUX
                if (plannedRow.value(QStringLiteral("run")).toBool()) {
                    bool proceed = false;
                    if (!preflight(2, currentRowNumber, "cancelled", QString(), &proceed))
                    { abortQueue(); return 0; }
                }
                abortQueue();
#else
                waifu2x_STOP_confirm = true;
#endif
                return 0;//如果启用stop位,则直接return
            }
            //=============== 判断状态 ================
#ifdef PLATFORM_LINUX
            if (!plannedRow.value(QStringLiteral("run")).toBool())
            {
                emit Send_progressbar_Add();
                continue;
            }
#else
            if(ui->checkBox_ReProcFinFiles->isChecked()==false)
            {
                if(Table_model_video->item(currentRowNumber,1)->text().toLower().contains("finished"))
                {
                    emit Send_progressbar_Add();
                    continue;
                }
            }
            if(Table_model_video->item(currentRowNumber,1)->text().toLower().contains("deleted"))
            {
                emit Send_progressbar_Add();
                continue;
            }
#endif
            //============== 判断权限 =====================
#ifdef PLATFORM_LINUX
            bool writableVideo = false;
            if (!preflight(2, currentRowNumber, "check_writable",
                           Table_model_video->item(currentRowNumber, 2)->text(), &writableVideo))
            { abortQueue(); return 0; }
            if (!writableVideo) continue;
#else
            if(file_isFilesFolderWritable_row_video(currentRowNumber)==false)
            {
                emit Send_progressbar_Add();
                continue;
            }
#endif
            //============ 自动跳过高分辨率文件 ===================
#ifdef PLATFORM_LINUX
            bool skipVideo = false;
            if (!autoSkip(Table_model_video, currentRowNumber, true, &skipVideo))
            {
                abortQueue();
                return 0;
            }
            if (skipVideo)
#else
            const auto skipVideo = Video_AutoSkip_CustRes(currentRowNumber);
            if (!skipVideo) {
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
                emit Send_progressbar_Add();
                continue;
            }
            if (*skipVideo)
#endif
            {
#ifdef PLATFORM_LINUX
                bool proceed = false;
                if (!preflight(2, currentRowNumber, "skipped", QString(), &proceed))
                { abortQueue(); return 0; }
#else
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Skipped");
#endif
                continue;
            }
#ifdef PLATFORM_LINUX
            const bool waifuSrmdVideo = VideoEngine == 0 || VideoEngine == 1 || VideoEngine == 2 || VideoEngine == 3 || VideoEngine == 4 || VideoEngine == 6;
            const bool realVideo = VideoEngine == 5 || VideoEngine == 7 || VideoEngine == 8;
            if (VideoEngine != 99 && !waifuSrmdVideo && !realVideo)
            {
                emit Send_TextBrowser_NewMessage(tr("The selected Linux video engine is unavailable."));
                bool proceed = false;
                if (!preflight(2, currentRowNumber, "failed", QString(), &proceed))
                { abortQueue(); return 0; }
                continue;
            }
#endif
            std::optional<bool> segmentDecision = false;
#ifdef PLATFORM_LINUX
            if (VideoEngine != 99 && !waifuSrmdVideo && !realVideo)
#endif
            {
                segmentDecision = video_isNeedProcessBySegment(currentRowNumber);
                if (!segmentDecision)
                {
#ifdef PLATFORM_LINUX
                    const bool interrupted = waifu2x_STOP || QProcess_stop;
                    bool proceed = false;
                    if (!preflight(2, currentRowNumber, interrupted ? "cancelled" : "failed",
                                   QString(), &proceed))
                    { abortQueue(); return 0; }
                    if (interrupted) { abortQueue(); return 0; }
#else
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
                    emit Send_progressbar_Add();
#endif
                    continue;
                }
            }
            //=============== 判断是否需要加入自定义分辨率列表中 ============
            bool isNeedRemoveFromCustResList = false;
            if(isDoubleVideoScaleRatio
#ifdef PLATFORM_LINUX
                && VideoEngine != 99 && !waifuSrmdVideo && !realVideo
#endif
                )
            {
                const auto prepared = video_DoubleScaleRatioPrep(currentRowNumber);
                if (!prepared) {
#ifdef PLATFORM_LINUX
                    bool proceed = false;
                    if (!preflight(2, currentRowNumber, "failed", QString(), &proceed))
                    { abortQueue(); return 0; }
#else
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
                    emit Send_progressbar_Add();
#endif
                    continue;
                }
                isNeedRemoveFromCustResList = *prepared;
            }
            //============= 获取时长, 判断是否需要分段处理 =================
#ifdef PLATFORM_LINUX
            if (!exclusive(QStringLiteral("begin_exclusive"), 2, currentRowNumber))
            {
                if (isNeedRemoveFromCustResList) video_RemoveFromCustResList(currentRowNumber);
                abortQueue(); return 0;
            }
#endif
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning=1;//线程数量统计+1
            mutex_ThreadNumRunning.unlock();
#ifdef PLATFORM_LINUX
            if (VideoEngine == 99)
            {
                Video_Interpolation(currentRowNumber);
            }
            else if (waifuSrmdVideo)
            {
                if (ui->checkBox_ProcessVideoBySegment->isChecked())
                    Video_WaifuSrmd_Segmented(currentRowNumber, VideoEngine);
                else
                    Video_WaifuSrmd_Whole(currentRowNumber, VideoEngine);
            }
            else if (realVideo)
            {
                Video_RealNCNN(currentRowNumber);
            }
            else
#endif
            switch(VideoEngine)
            {
                case 0://w2x ncnn vulkan
                    {
                        if(*segmentDecision)
                        {
                            Waifu2x_NCNN_Vulkan_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            Waifu2x_NCNN_Vulkan_Video(currentRowNumber);
                        }
                        break;
                    }
                case 1://w2x converter
                    {
                        if(*segmentDecision)
                        {
                            Waifu2x_Converter_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            Waifu2x_Converter_Video(currentRowNumber);
                        }
                        break;
                    }
                case 2://a4k
                    {
                        if(*segmentDecision)
                        {
                            Anime4k_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            Anime4k_Video(currentRowNumber);
                        }
                        break;
                    }
                case 3://srmd ncnn vulkan
                    {
                        if(*segmentDecision)
                        {
                            SRMD_NCNN_Vulkan_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            SRMD_NCNN_Vulkan_Video(currentRowNumber);
                        }
                        break;
                    }
                case 4://w2x caffe
                    {
                        if(*segmentDecision)
                        {
                            Waifu2x_Caffe_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            Waifu2x_Caffe_Video(currentRowNumber);
                        }
                        break;
                    }
                case 5://realsr ncnn vulkan
                    {
                        if(*segmentDecision)
                        {
                            Realsr_NCNN_Vulkan_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            Realsr_NCNN_Vulkan_Video(currentRowNumber);
                        }
                        break;
                    }
                case 6://srmd cuda
                    {
                        if(*segmentDecision)
                        {
                            SRMD_CUDA_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            SRMD_CUDA_Video(currentRowNumber);
                        }
                        break;
                    }
                case 99://frame interpolation
                    {
                        if(*segmentDecision)
                        {
                            FrameInterpolation_Video_BySegment(currentRowNumber);
                        }
                        else
                        {
                            FrameInterpolation_Video(currentRowNumber);
                        }
                        break;
                    }
            }
            //=======
            const bool temporaryRemoved = !isNeedRemoveFromCustResList || video_RemoveFromCustResList(currentRowNumber);
#ifndef PLATFORM_LINUX
            if (!temporaryRemoved)
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(currentRowNumber, "Failed");
#endif
            //========
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning=0;//线程数量统计+1
            mutex_ThreadNumRunning.unlock();
            if (!temporaryRemoved) {
#ifdef PLATFORM_LINUX
                bool proceed = false;
                if (!preflight(2, currentRowNumber, "cleanup_failed", QString(), &proceed))
                { abortQueue(); return 0; }
                abortQueue();
#endif
                return 0;
            }
#ifdef PLATFORM_LINUX
            if (waifu2x_STOP) {
                abortQueue();
                return 0;
            }
            if (!exclusive(QStringLiteral("end_exclusive"), 2, currentRowNumber))
            { abortQueue(); return 0; }
#endif
        }
    }
    isForceRetryEnabled=true;
#ifdef PLATFORM_LINUX
    const QJsonObject completion = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_slots")},
        {QStringLiteral("id"), QStringLiteral("queue-finish")},
        {QStringLiteral("action"), QStringLiteral("finish")},
        {QStringLiteral("stopped"), waifu2x_STOP.load()}
    }, 3000);
    const QJsonObject completionData = completion.value(QStringLiteral("data")).toObject();
    if (!completion.value(QStringLiteral("ok")).toBool()
        || !completionData.value(QStringLiteral("completed")).isBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to complete file queue: ")
            + completionData.value(QStringLiteral("message")).toString());
        abortQueue();
        return 0;
    }
    if (!completionData.value(QStringLiteral("completed")).toBool())
#else
    if(waifu2x_STOP)
#endif
    {
        waifu2x_STOP_confirm = true;
        return 0;//如果启用stop位,则直接return
    }
    QMetaObject::invokeMethod(this, [this] {
        Waifu2x_Finished();
    }, Qt::QueuedConnection);
    return 0;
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
    ThreadNumMax = 0;
    ThreadNumRunning = 0;
    Progressbar_MaxVal = 0;





    TimeCost=0;
    ForceRetryCount=1;
    isForceRetryEnabled=true;
    isSuccessiveFailuresDetected_VFI=false;
    //================= 杀死卡死在后台的进程 =================
    QStringList TaskNameList;
    TaskNameList << "convert_waifu2xEX.exe"<<"ffmpeg_waifu2xEX.exe"<<"ffprobe_waifu2xEX.exe"<<"identify_waifu2xEX.exe"<<"gifsicle_waifu2xEX.exe"<<"waifu2x-ncnn-vulkan_waifu2xEX.exe"
                 <<"waifu2x-ncnn-vulkan-fp16p_waifu2xEX.exe"<<"Anime4K_waifu2xEX.exe"<<"waifu2x-caffe_waifu2xEX.exe"<<"srmd-ncnn-vulkan_waifu2xEX.exe"<<"realsr-ncnn-vulkan_waifu2xEX.exe"
                 <<"waifu2x-converter-cpp_waifu2xEX.exe"<<"sox_waifu2xEX.exe"<<"rife-ncnn-vulkan_waifu2xEX.exe"<<"cain-ncnn-vulkan_waifu2xEX.exe"<<"dain-ncnn-vulkan_waifu2xEX.exe"
                 <<"srmd-cuda_waifu2xEX.exe"<<"apngdis_waifu2xEX.exe"<<"apngasm_waifu2xEX.exe";
    KILL_TASK_QStringList(TaskNameList,true);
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
#ifdef PLATFORM_LINUX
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
#else
    MoveFile_QMutex.lock();
    if(QFile::exists(Orginal)==false)
    {
        emit Send_TextBrowser_NewMessage(tr("Error! Original file [")+Orginal+tr("] does not exists."));
        MoveFile_QMutex.unlock();
        return;
    }
    QString Target_fullpPath="";
    QString Target_fileName="";
    QString Target_folder="";
    //确定文件名
    if(ui->checkBox_OutPath_KeepOriginalFileName->isChecked())
    {
        QFileInfo fileinfo_source(SourceFilePath);
        QString file_name = file_getBaseName(SourceFilePath);
        QFileInfo fileinfo_Orginal(Orginal);
        QString file_ext = fileinfo_Orginal.suffix();
        Target_fileName=file_name+"."+file_ext;
    }
    else
    {
        QFileInfo fileinfo_Orginal(Orginal);
        Target_fileName = fileinfo_Orginal.fileName();
    }
    //确定输出文件夹
    if(ui->checkBox_KeepParentFolder->isChecked())
    {
        QFileInfo fileinfo_SourceFilePath(SourceFilePath);
        QString folder_path_SourceFilePath = file_getFolderPath(fileinfo_SourceFilePath);
        QStringList folder_path_SourceFilePath_QStringList = folder_path_SourceFilePath.split("/");
        QString ParentFolderName = folder_path_SourceFilePath_QStringList.last();
        //判断上级文件夹是不是磁盘根目录,若是则将文件夹名改为[盘符 Drive]
        if(ParentFolderName.contains(":"))
        {
            ParentFolderName=ParentFolderName.replace(":"," Drive");
        }
        Target_folder = OutPutFolder_main+"/"+ParentFolderName;
        file_mkDir(Target_folder);
    }
    else
    {
        Target_folder=OutPutFolder_main;
    }
    //组装生成完整路径
    Target_fullpPath = Target_folder+"/"+Target_fileName;
    //判断输出路径是否有和目标文件重名的 以及 是否启用了直接覆盖
    if(QFile::exists(Target_fullpPath)&&(ui->checkBox_OutPath_Overwrite->isChecked()==false))
    {
        int suffix_int = 1;
        QString Target_fullpPath_tmp = "";
        while(true)
        {
            QFileInfo fileinfo_tmp(Target_fullpPath);
            QString file_name = file_getBaseName(Target_fullpPath);
            QString file_ext = fileinfo_tmp.suffix();
            QString file_path = file_getFolderPath(fileinfo_tmp);
            Target_fullpPath_tmp = file_path+"/"+file_name+"_"+QString::number(suffix_int,10)+"."+file_ext;
            if(!QFile::exists(Target_fullpPath_tmp))break;
            suffix_int++;
        }
        Target_fullpPath = Target_fullpPath_tmp;
    }
    if(ui->checkBox_OutPath_Overwrite->isChecked()==true)
    {
        QFile::remove(Target_fullpPath);
    }
    if(QFile::rename(Orginal,Target_fullpPath)==false)
    {
        emit Send_TextBrowser_NewMessage(tr("Error! Failed to move [")+Orginal+tr("] to [")+Target_fullpPath+"]");
    }
    MoveFile_QMutex.unlock();
#endif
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
//杀死进程,可选管理员
bool MainWindow::KILL_TASK_(QString TaskName,bool RequestAdmin)
{
    TaskName=TaskName.trimmed();
    if(TaskName=="")return false;
    //===============
    QProcess Get_tasklist;
    StartProcessCommand(Get_tasklist, "tasklist /fo csv");
    while(!Get_tasklist.waitForStarted(500)) {}
    while(!Get_tasklist.waitForFinished(500)) {}
    if(Get_tasklist.readAllStandardOutput().contains(TaskName.toUtf8())==false)
    {
        return true;
    }
    //===============
    QProcess Close;
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq "+TaskName+"\"");
    while(!Close.waitForStarted(500)) {}
    while(!Close.waitForFinished(500)) {}
    StartProcessCommand(Get_tasklist, "tasklist /fo csv");
    while(!Get_tasklist.waitForStarted(500)) {}
    while(!Get_tasklist.waitForFinished(500)) {}
    if(Get_tasklist.readAllStandardOutput().contains(TaskName.toUtf8()) && RequestAdmin==true)
    {
        ExecuteCMD_batFile("taskkill /f /t /fi \"imagename eq "+TaskName+"\"",true);
        return true;
    }
    return true;
}*/
/*
杀死进程列表,可选管理员
*/
bool MainWindow::KILL_TASK_QStringList(QStringList TaskNameList,bool RequestAdmin)
{
#ifdef PLATFORM_LINUX
    Q_UNUSED(TaskNameList);
    Q_UNUSED(RequestAdmin);
    return true;
#else
    TaskNameList.removeAll("");
    if(TaskNameList.isEmpty())return false;
    //===============
    QProcess Get_tasklist;
    StartProcessCommand(Get_tasklist, "tasklist /fo csv");
    while(!Get_tasklist.waitForStarted(500)) {}
    while(!Get_tasklist.waitForFinished(500)) {}
    QString RunningTaskList = Get_tasklist.readAllStandardOutput();
    //===
    QString TaskName_tmp;
    QStringList TaskNameList_tmp = TaskNameList;
    //===
    for(int i=0; i<TaskNameList.size(); i++)
    {
        TaskName_tmp = TaskNameList.at(i);
        if(RunningTaskList.contains(TaskName_tmp)==false)
        {
            TaskNameList_tmp.removeAll(TaskName_tmp);
        }
    }
    if(TaskNameList_tmp.isEmpty())return true;
    //===============
    QString CMD_commands = "";
    for(int i=0; i<TaskNameList_tmp.size(); i++)
    {
        CMD_commands.append("taskkill /f /t /fi \"imagename eq "+TaskNameList_tmp.at(i)+"\"\n");
    }
    if(RequestAdmin==true)
    {
        emit Send_TextBrowser_NewMessage(tr("Please grant administrator permissions to kill sub processes stuck in the background."));
    }
    ExecuteCMD_batFile(CMD_commands,RequestAdmin);
    //===============
    return true;
#endif
}
/*
生成处理总结报告
*/
void MainWindow::ShowFileProcessSummary()
{
#ifdef PLATFORM_LINUX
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
#else
    if(ui->checkBox_SummaryPopup->isChecked()==false)
    {
        int rowCount_image = Table_model_image->rowCount();
        int rowCount_gif = Table_model_gif->rowCount();
        int rowCount_video = Table_model_video->rowCount();
        //===
        int NumOfFailedFiles = 0;
        QString FailedFilesList = "\n";
        //检查图片文件列表
        for ( int RowNum = 0; RowNum < rowCount_image; RowNum++ )
        {
            QString CurrentRowStatus = Table_model_image->item(RowNum,1)->text().toLower();
            if(CurrentRowStatus.contains("fail"))
            {
                NumOfFailedFiles++;
                FailedFilesList.append(tr("Failed: [")+Table_model_image->item(RowNum,2)->text()+"]\n");
                continue;
            }
        }
        //检查GIF文件列表
        for ( int RowNum = 0; RowNum < rowCount_gif; RowNum++ )
        {
            QString CurrentRowStatus = Table_model_gif->item(RowNum,1)->text().toLower();
            if(CurrentRowStatus.contains("fail"))
            {
                NumOfFailedFiles++;
                FailedFilesList.append(tr("Failed: [")+Table_model_gif->item(RowNum,2)->text()+"]\n");
                continue;
            }
        }
        //检查视频文件列表
        for ( int RowNum = 0; RowNum < rowCount_video; RowNum++ )
        {
            QString CurrentRowStatus = Table_model_video->item(RowNum,1)->text().toLower();
            if(CurrentRowStatus.contains("fail"))
            {
                NumOfFailedFiles++;
                FailedFilesList.append(tr("Failed: [")+Table_model_video->item(RowNum,2)->text()+"]\n");
                continue;
            }
        }
        //输出失败文件列表
        if(NumOfFailedFiles>0)
        {
            emit Send_TextBrowser_NewMessage(FailedFilesList);
        }
        return;
    }
    int rowCount_image = Table_model_image->rowCount();
    int rowCount_gif = Table_model_gif->rowCount();
    int rowCount_video = Table_model_video->rowCount();
    //===
    int NumOfFinishedFiles = 0;
    int NumOfSkippedFiles = 0;
    int NumOfFailedFiles = 0;
    QString FailedFilesList = "\n";
    //===
    //检查图片文件列表
    for ( int RowNum = 0; RowNum < rowCount_image; RowNum++ )
    {
        QString CurrentRowStatus = Table_model_image->item(RowNum,1)->text().toLower();
        if(CurrentRowStatus.contains("finished"))
        {
            NumOfFinishedFiles++;
            continue;
        }
        if(CurrentRowStatus.contains("fail"))
        {
            NumOfFailedFiles++;
            FailedFilesList.append(tr("Failed: [")+Table_model_image->item(RowNum,2)->text()+"]\n");
            continue;
        }
        if(ui->checkBox_AutoSkip_CustomRes->isChecked() && CurrentRowStatus.contains("skipped"))
        {
            NumOfSkippedFiles++;
            continue;
        }
    }
    //检查GIF文件列表
    for ( int RowNum = 0; RowNum < rowCount_gif; RowNum++ )
    {
        QString CurrentRowStatus = Table_model_gif->item(RowNum,1)->text().toLower();
        if(CurrentRowStatus.contains("finished"))
        {
            NumOfFinishedFiles++;
            continue;
        }
        if(CurrentRowStatus.contains("fail"))
        {
            NumOfFailedFiles++;
            FailedFilesList.append(tr("Failed: [")+Table_model_gif->item(RowNum,2)->text()+"]\n");
            continue;
        }
        if(ui->checkBox_AutoSkip_CustomRes->isChecked() && CurrentRowStatus.contains("skipped"))
        {
            NumOfSkippedFiles++;
            continue;
        }
    }
    //检查视频文件列表
    for ( int RowNum = 0; RowNum < rowCount_video; RowNum++ )
    {
        QString CurrentRowStatus = Table_model_video->item(RowNum,1)->text().toLower();
        if(CurrentRowStatus.contains("finished"))
        {
            NumOfFinishedFiles++;
            continue;
        }
        if(CurrentRowStatus.contains("fail"))
        {
            NumOfFailedFiles++;
            FailedFilesList.append(tr("Failed: [")+Table_model_video->item(RowNum,2)->text()+"]\n");
            continue;
        }
        if(ui->checkBox_AutoSkip_CustomRes->isChecked() && CurrentRowStatus.contains("skipped"))
        {
            NumOfSkippedFiles++;
            continue;
        }
    }
    //输出报告
    QString Summary_qstr = tr("Total: ")+QString("%1").arg((rowCount_image+rowCount_gif+rowCount_video))+"\n\n"+tr("Finished: ")+QString("%1").arg(NumOfFinishedFiles)+"\n\n"+tr("Failed: ")+QString("%1").arg(NumOfFailedFiles);
    if(ui->checkBox_AutoSkip_CustomRes->isChecked())
    {
        Summary_qstr.append("\n\n"+tr("Skipped: ")+QString("%1").arg(NumOfSkippedFiles));
    }
    if(NumOfFailedFiles>0)
    {
        emit Send_TextBrowser_NewMessage(FailedFilesList);
        Summary_qstr.append("\n\n"+tr("Info of failed files will be listed in the text browser at the bottom of the GUI."));
    }
    //===
    QMessageBox *MSG_Summary = new QMessageBox();
    MSG_Summary->setWindowTitle(tr("Summary"));
    MSG_Summary->setText(Summary_qstr);
    MSG_Summary->setIcon(QMessageBox::Information);
    MSG_Summary->setModal(true);
    MSG_Summary->show();
    //===
    return;
#endif
}
