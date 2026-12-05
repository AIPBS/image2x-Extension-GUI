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
#ifdef PLATFORM_LINUX
#include "../ipc/gpu_detection_request.h"
#endif
#ifdef PLATFORM_LINUX
#include "image_request.h"
#endif
#include "ui_mainwindow.h"
#include "processing_names.h"
#include <QJsonArray>
#include <QMutexLocker>
#include <QTemporaryDir>
#include <QUuid>

int MainWindow::Realsr_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    //============================= 读取设置 ================================
#ifndef PLATFORM_LINUX
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
#endif
    QString modelRecord = ui->comboBox_Model_RealsrNCNNVulkan->currentIndex() == 0
        ? QStringLiteral("realsr-df2k-jpeg")
        : QStringLiteral("realsr-df2k");
    QString OutPutPath_Final ="";
    //========================= 拆解map得到参数 =============================
    //将状态设定到处理中
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    //得到原文件路径
    QString SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    if(!QFile::exists(SourceFile_fullPath))//判断源文件是否存在
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();//线程数量统计-1
        return 0;
    }
    const ResolutionLookup resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to read custom resolution: ") + resolution.error);
        return 0;
    }
    //========= 转换到 PNG =========
    QString SourceFile_fullPath_Original = SourceFile_fullPath;
#ifdef PLATFORM_LINUX
    QTemporaryDir staging(QFileInfo(SourceFile_fullPath_Original).absolutePath() + QStringLiteral("/.image2x-XXXXXX"));
    if (!staging.isValid()) {
        Image_ProcessingFailed(rowNum, tr("Unable to create image staging directory."));
        return 0;
    }
    const QJsonValue customSize = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const QJsonValue customLabel = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width"), resolution.record.value("height")})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked();
    const QString format = ui->comboBox_ImageSaveFormat->currentText();
    QJsonValue sourceAlpha(QJsonValue::Null);
    if ((format == "jpg" || format == "tga") && ui->checkBox_AutoDetectAlphaChannel->isChecked()) {
        const QImage image(SourceFile_fullPath_Original);
        if (!image.isNull()) sourceAlpha = image.hasAlphaChannel();
    }
    const QString requestId = QStringLiteral("real-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {"type", "real_image"}, {"id", requestId}, {"engine", "realsr-ncnn-vulkan"},
        {"original", SourceFile_fullPath_Original}, {"directory", staging.path()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", customSize},
        {"denoise", 0}, {"variant", ui->comboBox_Model_RealsrNCNNVulkan->currentIndex()},
        {"always_use_2x", false}, {"tta", ui->checkBox_TTA_RealsrNCNNVulkan->isChecked()},
        {"multi_gpu", multiGpu},
        {"gpu", multiGpu ? QStringLiteral("auto") : ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()},
        {"tile", QString::number(ui->spinBox_TileSize_RealsrNCNNVulkan->value())}, {"timeout_ms", 120000},
        {"retry_count", ui->spinBox_retry->value() + ForceRetryCount - 1},
        {"aspect", Image_AspectMode()}, {"format", format}, {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel},
        {"scale_text", QString("%1").arg(ui->doubleSpinBox_ScaleRatio_image->value())},
        {"custom_label", customLabel}, {"source_has_alpha", sourceAlpha}
    };
    QString gpuSelectionError;
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647,
        [this, multiGpu, &gpuSelectionError, allocations = QMap<qint64, QMap<QString, QString>>()](const QString &jobId) mutable {
            if (!multiGpu) return;
            const QJsonObject polled = backendClient->runRequestBlocking({
                {"type", "srmd_gpu_poll"}, {"id", "real-gpu-poll"}, {"target_id", jobId}}, 1000);
            if (!polled.value("ok").toBool() || polled.value("event").toString() != "srmd_gpu_poll") return;
            const QJsonObject data = polled.value("data").toObject();
            const QJsonValue stageValue = data.value("stage");
            const QJsonValue generationValue = data.value("generation");
            const int stage = stageValue.toInt(-1);
            const double generation = generationValue.toDouble(-1);
            if (!stageValue.isDouble() || stage < 0 || double(stage) != stageValue.toDouble()
                || !generationValue.isDouble() || generation < 1 || generation > 9007199254740991.0
                || double(qint64(generation)) != generation) return;
            const qint64 key = qint64(generation);
            if (!allocations.contains(key)) {
                // Serialize the bounded selection request with other users of this cursor.
                QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
                QJsonArray devices;
                for (const auto &device : GPUIDs_List_MultiGPU_RealsrNcnnVulkan) {
                    devices.append(QJsonObject{{"id", device.value("ID")},
                        {"tile", device.value("TileSize")},
                        {"enabled", device.value("isEnabled") == QStringLiteral("true")}});
                }
                const QString selectId = QStringLiteral("realsr-select-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
                const QJsonObject response = backendClient->runRequestBlocking({
                    {"type", "realesrgan_gpu_selection"}, {"id", selectId},
                    {"gpus", devices}, {"cursor", GPU_ID_RealsrNcnnVulkan_MultiGPU}
                }, 1000);
                const QJsonObject selected = response.value("data").toObject();
                const QJsonValue next = selected.value("next_cursor");
                const QJsonValue tile = selected.value("tile");
                if (response.value("id").toString() == selectId && response.value("ok").toBool()
                    && response.value("event").toString() == QStringLiteral("realesrgan_gpu_selection")
                    && !selected.value("gpu").toString().isEmpty() && tile.isDouble()
                    && next.isDouble() && next.toInt(-1) >= 0 && next.toInt(-1) < devices.size()) {
                    allocations.insert(key, QMap<QString, QString>{
                        {"ID", selected.value("gpu").toString()},
                        {"TileSize", QString::number(qint64(tile.toDouble()))}});
                    GPU_ID_RealsrNcnnVulkan_MultiGPU = next.toInt();
                } else {
                    gpuSelectionError = selected.value("message").toString();
                    if (gpuSelectionError.isEmpty())
                        gpuSelectionError = QStringLiteral("Unable to select a RealSR GPU.");
                }
            }
            if (!allocations.contains(key)) {
                backendClient->cancelFramesBlocking(jobId);
                return;
            }
            const auto selected = allocations.value(key);
            backendClient->runRequestBlocking({
                {"type", "srmd_gpu_supply"}, {"id", "real-gpu-supply"}, {"target_id", jobId},
                {"stage", stage}, {"generation", generation}, {"gpu", selected.value("ID")},
                {"tile", selected.value("TileSize")}}, 1000);
        });
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != requestId || !data.value("cleanup_confirmed").toBool()) {
        staging.setAutoRemove(false);
        qWarning().noquote() << "[image2x] unconfirmed image cleanup; staging retained:" << staging.path();
    }
    if (response.value("id").toString() != requestId || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("real_image_result") || !data.value("succeeded").toBool()) {
        QString diagnostic = data.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = data.value("message").toString();
        if (!gpuSelectionError.isEmpty() && !waifu2x_STOP && !QProcess_stop)
            diagnostic = gpuSelectionError;
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture: ") + diagnostic);
        return 0;
    }
    if (data.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
    OutPutPath_Final = data.value("output_path").toString();
    if (OutPutPath_Final.isEmpty() || !QFile::exists(OutPutPath_Final)) {
        Image_ProcessingFailed(rowNum, tr("Unable to save the processed image."));
        return 0;
    }
#else
    SourceFile_fullPath = Imgae_PreProcess(SourceFile_fullPath_Original,ReProcess_MissingAlphaChannel);
    if (SourceFile_fullPath.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to pre-process the image."));
        return 0;
    }
    //===============
    int ScaleRatio=2;
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    //检查是是否有自定义分辨率
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = resolution.record;//res_map["fullpath"],["height"],["width"]
        ScaleRatio = CustRes_CalNewScaleRatio(SourceFile_fullPath,Res_map["height"].toInt(),Res_map["width"].toInt());
        if(ScaleRatio==0)
        {
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath_Original+tr("]. Error: [The resolution of the source file cannot be read, so the image cannot be scaled to a custom resolution.]"));
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning--;
            mutex_ThreadNumRunning.unlock();//线程数量统计-1
            return 0;
        }
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    else
    {
        double ScaleRatio_double_tmp = ui->doubleSpinBox_ScaleRatio_image->value();
        if(ScaleRatio_double_tmp == (int)ScaleRatio_double_tmp)
        {
            ScaleRatio = qRound(ScaleRatio_double_tmp);
        }
        else
        {
            CustRes_isEnabled=true;
            QMap<QString, QString> Res_map = DoubleScaleRatio_Cal_NewScaleRatio_NewHW(SourceFile_fullPath,ScaleRatio_double_tmp);
            //====
            if(Res_map.isEmpty())
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to read the resolution of the source file.]"));
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                mutex_ThreadNumRunning.lock();
                ThreadNumRunning--;
                mutex_ThreadNumRunning.unlock();//线程数量统计-1
                return 0;
            }
            //====
            ScaleRatio = Res_map["ScaleRatio"].toInt();
            CustRes_height = Res_map["Height_new"].toInt();
            CustRes_width = Res_map["width_new"].toInt();
        }
    }
    //===============
#ifdef PLATFORM_LINUX
    QJsonObject names;
    if (!processingImageNames(backendClient, SourceFile_fullPath, SourceFile_fullPath, ScaleRatio,
                              0, CustRes_isEnabled, CustRes_width, CustRes_height, &names, true))
    {
        Image_ProcessingFailed(rowNum, tr("Unable to plan image output names."));
        return 0;
    }
    const QString file_name = names.value("base_name").toString();
    const QString file_ext = names.value("extension").toString();
    const QString file_path = names.value("directory").toString();
    const QString OutPut_Path = names.value("output").toString();
#else
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    QString OutPut_Path = file_path + "/" + file_name + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_"+file_ext+".png";
#endif
    //============================== 放大 =======================================
    QList<BackendImageStage> stages;
    int ScaleRatio_tmp = 0;
    QString planningError;
#ifdef PLATFORM_LINUX
    QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("plan_realsr_image")},
        {QStringLiteral("id"), QStringLiteral("realsr-image-plan")},
        {QStringLiteral("input_path"), SourceFile_fullPath},
        {QStringLiteral("directory"), file_path},
        {QStringLiteral("base_name"), file_name},
        {QStringLiteral("extension"), file_ext},
        {QStringLiteral("scale"), ScaleRatio},
    };
    QJsonObject response = backendClient->runRequestBlocking(request, 5000);
    QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("realsr_image_plan")
        && data.value(QStringLiteral("stages")).isArray())
    {
        QJsonArray devices;
        const bool multiGpu = ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked();
        for (const QJsonValue &stage : data.value(QStringLiteral("stages")).toArray())
        {
            Q_UNUSED(stage);
            if (multiGpu)
            {
                const QMap<QString, QString> gpu = RealsrNcnnVulkan_MultiGPU();
                devices.append(QJsonObject{{QStringLiteral("gpu"), gpu.value(QStringLiteral("ID"))},
                                           {QStringLiteral("tile"), gpu.value(QStringLiteral("TileSize"))}});
            }
            else
            {
                devices.append(QJsonObject{
                    {QStringLiteral("gpu"), ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()},
                    {QStringLiteral("tile"), QString::number(ui->spinBox_TileSize_RealsrNCNNVulkan->value())}});
            }
        }
        request.insert(QStringLiteral("settings"), QJsonObject{
            {QStringLiteral("variant"), ui->comboBox_Model_RealsrNCNNVulkan->currentIndex()},
            {QStringLiteral("engine_directory"), resolveEngineDirectory(Current_Path, "realsr-ncnn-vulkan")},
            {QStringLiteral("tta"), ui->checkBox_TTA_RealsrNCNNVulkan->isChecked()},
            {QStringLiteral("multi_gpu"), multiGpu},
            {QStringLiteral("devices"), devices}});
        response = backendClient->runRequestBlocking(request, 5000);
        data = response.value(QStringLiteral("data")).toObject();
    }
    if (!response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("realsr_image_plan"))
    {
        planningError = data.value(QStringLiteral("message")).toString();
        if (planningError.isEmpty())
            planningError = QStringLiteral("Rust backend did not provide a RealSR image plan.");
    }
    else
    {
        ScaleRatio_tmp = data.value(QStringLiteral("scale")).toInt();
        modelRecord = data.value(QStringLiteral("model")).toString();
        for (const QJsonValue &value : data.value(QStringLiteral("stages")).toArray())
        {
            const QJsonObject stage = value.toObject();
            const QString input = stage.value(QStringLiteral("input_path")).toString();
            const QString output = stage.value(QStringLiteral("output_path")).toString();
            const QJsonValue argsValue = stage.value(QStringLiteral("args"));
            QStringList arguments;
            bool valid = !input.isEmpty() && !output.isEmpty() && argsValue.isArray();
            for (const QJsonValue &argument : argsValue.toArray())
            {
                if (!argument.isString())
                    valid = false;
                arguments.append(argument.toString());
            }
            if (!valid)
            {
                planningError = QStringLiteral("Rust backend returned an invalid RealSR image plan.");
                break;
            }
            stages.append(BackendImageStage{input, output, arguments});
        }
        if (stages.isEmpty() || ScaleRatio_tmp < 4 || modelRecord.isEmpty())
            planningError = QStringLiteral("Rust backend returned an invalid RealSR image plan.");
    }
#else
    QString program = backendClient->runtimeExecutable(
        QStringLiteral("realsr-ncnn-vulkan"));
    ScaleRatio_tmp = Calculate_Temporary_ScaleRatio_RealsrNCNNVulkan(ScaleRatio);
    QString inputPath = SourceFile_fullPath;
    for(int i=4; i<=ScaleRatio_tmp; i*=4)
    {
        const QString outputPath = file_path + "/" + file_name + "_waifu2x_"
            + QString::number(i, 10) + "x_" + file_ext + ".png";
        const QString cmd = "\"" + program + "\" -i \"" + inputPath
            + "\" -o \"" + outputPath + "\" -s 4 "
            + Realsr_NCNN_Vulkan_ReadSettings();
        const QStringList commandParts = QProcess::splitCommand(cmd);
        stages.append(BackendImageStage{inputPath, outputPath, commandParts.mid(1)});
        inputPath = outputPath;
    }
#endif
    BackendProcessResult result;
    if (planningError.isEmpty())
        result = backendClient->runImageStagesBlocking(
            QStringLiteral("realsr-ncnn-vulkan"), modelRecord, stages, 120000,
            ui->spinBox_retry->value() + ForceRetryCount - 1);
    else
        result.diagnostic = planningError;
    QString OutputPath_tmp = stages.isEmpty() ? QString() : stages.last().outputPath;
    if (!result.succeeded() || !QFile::exists(OutputPath_tmp))
    {
        qWarning().noquote() << "[image2x] realsr-ncnn-vulkan failed:"
                             << result.diagnostic;
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath_Original+tr("]. Error: [Unable to scale the picture.]"));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();
        return 0;
    }
    OutPutPath_Final = OutputPath_tmp;
    //============================ 调整大小 ====================================================
    if(ScaleRatio_tmp != ScaleRatio||CustRes_isEnabled)
    {
        int New_height=0;
        int New_width=0;
        if(CustRes_isEnabled)
        {
            New_height= CustRes_height;
            New_width= CustRes_width;
        }
        else
        {
            const auto dimensions = Image_Gif_Read_Resolution(SourceFile_fullPath);
            if (!dimensions) {
#ifdef PLATFORM_LINUX
                Image_ProcessingFailed(rowNum, tr("Unable to read image dimensions."));
#else
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                mutex_ThreadNumRunning.lock();
                ThreadNumRunning--;
                mutex_ThreadNumRunning.unlock();
#endif
                return 0;
            }
            const auto &res_map_OriginalFile = *dimensions;
            New_height = res_map_OriginalFile.value("height")*ScaleRatio;
            New_width = res_map_OriginalFile.value("width")*ScaleRatio;
        }
        #ifdef PLATFORM_LINUX
        const bool imageResizeSucceeded = ImageRequest::resize(backendClient, OutputPath_tmp, OutPut_Path, New_width, New_height, Image_AspectMode());
#else
QImage qimage_adj(OutputPath_tmp);
        //读取放大后的图片并调整大小
        QImage qimage_adj_scaled = qimage_adj.scaled(New_width,New_height,CustRes_AspectRatioMode,Qt::SmoothTransformation);
        QImageWriter qimageW_adj;
        qimageW_adj.setFormat("png");
        qimageW_adj.setFileName(OutPut_Path);
        if(qimageW_adj.canWrite())
        {
            qimageW_adj.write(qimage_adj_scaled);
        }
        const bool imageResizeSucceeded = QFile::exists(OutPut_Path);
#endif
        if (imageResizeSucceeded && OutputPath_tmp != OutPut_Path) QFile::remove(OutputPath_tmp);
        if(!imageResizeSucceeded || !QFile::exists(OutPut_Path))
        {
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to resize the scaled picture to the target size]"));
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning--;
            mutex_ThreadNumRunning.unlock();//线程数量统计-1
            return 0;
        }
        OutPutPath_Final = OutPut_Path;
    }
    if(CustRes_isEnabled)
    {
#ifdef PLATFORM_LINUX
        const QString OutPut_Path_CustRes = names.value("custom_output").toString();
        if (!ImageRequest::publish(backendClient, OutPut_Path, OutPut_Path_CustRes, SourceFile_fullPath_Original))
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to save the resized image."));
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning--;
            mutex_ThreadNumRunning.unlock();
            return 0;
        }
#else
        QString OutPut_Path_CustRes = file_path + "/" + file_name + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height, 10)+"_"+file_ext+".png";
        QFile::remove(OutPut_Path_CustRes);
        QFile::rename(OutPut_Path,OutPut_Path_CustRes);
#endif
        OutPutPath_Final = OutPut_Path_CustRes;
    }
    //=========================== 另存为JPG&压缩JPG ===========================================
    OutPutPath_Final = SaveImageAs_FormatAndQuality(SourceFile_fullPath_Original,OutPutPath_Final,false,0);
    if (OutPutPath_Final.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to save the processed image."));
        return 0;
    }
    //================== 检查是否丢失了透明通道 =====================
    if(ReProcess_MissingAlphaChannel==false)
    {
        #ifdef PLATFORM_LINUX
        const auto alphaLost = ui->checkBox_AutoDetectAlphaChannel->isChecked()
            ? ImageRequest::alphaLost(backendClient, SourceFile_fullPath_Original, OutPutPath_Final)
            : std::optional<bool>(false);
        if (!alphaLost) {
            Image_ProcessingFailed(rowNum, tr("Unable to inspect image transparency."));
            return 0;
        }
        if (*alphaLost && ui->checkBox_AutoDetectAlphaChannel->isChecked())
#else
QImage QImage_source(SourceFile_fullPath_Original);
        QImage QImage_Final(OutPutPath_Final);
        if(QImage_source.hasAlphaChannel()==true && QImage_Final.hasAlphaChannel()==false && ui->checkBox_AutoDetectAlphaChannel->isChecked())
#endif
        {
            QFile::remove(OutPutPath_Final);
            emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
            return Realsr_NCNN_Vulkan_Image(rowNum,true);
        }
    }
#endif
#ifdef PLATFORM_LINUX
    FinishStillImageOutcome(rowNum, SourceFile_fullPath_Original, OutPutPath_Final);
    return 0;
#else
    //============================= 删除原文件 &  & 更新table status ============================
    if(SourceFile_fullPath_Original!=SourceFile_fullPath)
    {
        QFile::remove(SourceFile_fullPath);
        SourceFile_fullPath = SourceFile_fullPath_Original;
    }
    if(DelOriginal)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath,OutPutPath_Final);
        if (replacement == ReplacementResult::Failed) { Image_ProcessingFailed(rowNum, tr("Unable to replace the original file.")); return 0; }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath, OutPutPath_Final);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath, OutPutPath_Final);
            }
        }
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(OutPutPath_Final,SourceFile_fullPath);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //=========================== 更新线程数量统计==============================
    mutex_ThreadNumRunning.lock();
    ThreadNumRunning--;
    mutex_ThreadNumRunning.unlock();//线程数量统计-1
    return 0;
#endif
}

/*

  =============================================================================================
  =============================================================================================
  ============================= Waifu2x_NCNN_Vulkan_GIF =======================================
  =============================================================================================
  =============================================================================================

*/

int MainWindow::Realsr_NCNN_Vulkan_GIF(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_gif->value();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool OptGIF = ui->checkBox_OptGIF->isChecked();
    QString OutPutPath_Final ="";
    //========================= 拆解map得到参数 =============================
    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_gif->item(rowNum,2)->text();
    auto listingFailed = [&](QProcess *process = nullptr) {
        if(process) { process->close(); delete process; }
        ReportCurrentFileStop();
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
    };
    if(!QFile::exists(SourceFile_fullPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //==========================
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    const ResolutionLookup resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to read custom resolution for [") + SourceFile_fullPath + "]: " + resolution.error);
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = resolution.record;//res_map["fullpath"],["height"],["width"]
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    //==========================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    QString ResGIFPath = file_path + "/" + file_name + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x.gif";
    //=========================== 获取帧时间 ====================================
    int GIF_Duration = Gif_getDuration(SourceFile_fullPath);
    if(GIF_Duration==0)//检查是否成功获取duration
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Can't get Duration value of GIF file.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        //file_DelDir(SplitFramesFolderPath);
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============================== 拆分 ==========================================
    QString SplitFramesFolderPath = file_path+"/"+file_name+"_SplitFrames_W2xEX";//拆分后存储frame的文件夹
    Gif_splitGif(SourceFile_fullPath,SplitFramesFolderPath);
    //============================== 扫描获取文件名 ===============================
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list)) { listingFailed(); return 0; }
    if(Frame_fileName_list.isEmpty())//检查是否成功拆分gif
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Can't split GIF into frames.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        file_DelDir(SplitFramesFolderPath);
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //===========建立存储放大后frame的文件夹===========
    QString ScaledFramesFolderPath = SplitFramesFolderPath+"/ScaledFrames_W2xEX";
    if(file_isDirExist(ScaledFramesFolderPath))
    {
        file_DelDir(ScaledFramesFolderPath);
        file_mkDir(ScaledFramesFolderPath);
    }
    else
    {
        file_mkDir(ScaledFramesFolderPath);
    }
    //==========开始放大==========================
    //读取放大倍数
    int ScaleRatio_Original = 2;
    if(CustRes_isEnabled == true)
    {
        ScaleRatio_Original = CustRes_CalNewScaleRatio(SourceFile_fullPath,CustRes_height,CustRes_width);
#ifdef PLATFORM_LINUX
        if (ScaleRatio_Original <= 0) {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
#endif
    }
    else
    {
        ScaleRatio_Original = ui->doubleSpinBox_ScaleRatio_gif->value();
    }
    int ScaleRatio_Max=Calculate_Temporary_ScaleRatio_RealsrNCNNVulkan(ScaleRatio_Original);
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    //初始化进度讯息
    int NumOfSplitFrames = Frame_fileName_list.size();
    if(ui->checkBox_ShowInterPro->isChecked())
    {
        int NumOfRounds=0;
        for(int ScaleRatio_Current_tmp=4; ScaleRatio_Current_tmp<=ScaleRatio_Max; ScaleRatio_Current_tmp*=4)
        {
            NumOfRounds++;
        }
        ReportCurrentFileStart(file_name+"."+file_ext,NumOfSplitFrames*NumOfRounds);
    }
    //读取配置讯息
    QString Realsr_NCNN_Vulkan_Settings_str = Realsr_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value());
    QProcess *Waifu2x = new QProcess();
    QString program = resolveEnginePath(Current_Path, "realsr-ncnn-vulkan", "realsr-ncnn-vulkan");
    bool waifu2x_qprocess_failed = false;
    int CountFinishedRounds=0;
    //====
    for(int ScaleRatio_Current_tmp=4; ScaleRatio_Current_tmp<=ScaleRatio_Max && Frame_fileName_list.isEmpty()==false; ScaleRatio_Current_tmp*=4)
    {
        for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
        {
            QString ErrorMSG="";
            QString StanderMSG="";
            //==========
            waifu2x_qprocess_failed = false;
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s 4 " + Realsr_NCNN_Vulkan_Settings_str;
            StartProcessCommand(Waifu2x, cmd);
            while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
            while(!Waifu2x->waitForFinished(650)&&!QProcess_stop)
            {
                if(waifu2x_STOP)
                {
                    Waifu2x->close();
                    file_DelDir(SplitFramesFolderPath);
                    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                    mutex_ThreadNumRunning.lock();
                    ThreadNumRunning--;
                    mutex_ThreadNumRunning.unlock();
                    return 0;
                }
                ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    waifu2x_qprocess_failed = true;
                    Waifu2x->close();
                    break;
                }
                if(ui->checkBox_ShowInterPro->isChecked())
                {
                    QStringList scaledFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFrames)) { listingFailed(Waifu2x); return 0; }
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+scaledFrames.size());
                }
            }
            //===============
            if(waifu2x_qprocess_failed==false)
            {
                ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    waifu2x_qprocess_failed = true;
                }
            }
            //========= 检测是否成功,是否需要重试 ============
            QStringList scaledFrames;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFrames)) { listingFailed(Waifu2x); return 0; }
            if((NumOfSplitFrames == scaledFrames.size())&&!waifu2x_qprocess_failed)
            {
                break;
            }
            else
            {
                //失败
                file_DelDir(ScaledFramesFolderPath);
                file_mkDir(ScaledFramesFolderPath);
                if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                Delay_sec_sleep(5);
            }
        }
        //===========
        //根据轮数修改参数
        if(ScaleRatio_Current_tmp<ScaleRatio_Max)
        {
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) { listingFailed(Waifu2x); return 0; }
            file_mkDir(ScaledFramesFolderPath);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList Frame_fileName_list_scaled;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled)) { listingFailed(Waifu2x); return 0; }
    if(NumOfSplitFrames!=Frame_fileName_list_scaled.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Failed to scale frames.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        file_DelDir(SplitFramesFolderPath);
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //======================================== 组装 ======================================================
    if(CustRes_isEnabled)
    {
        ResGIFPath = file_path + "/" + file_name + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height,10)+".gif";
    }
    const bool assembled = Gif_assembleGif(ResGIFPath,ScaledFramesFolderPath,GIF_Duration,CustRes_isEnabled,CustRes_height,CustRes_width,isOverScaled,SourceFile_fullPath);
    if(!assembled || !QFile::exists(ResGIFPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble gif.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    OutPutPath_Final = ResGIFPath;
    //======================================= 优化gif ===================================================
    if(OptGIF)
    {
        QString ResGIFPath_compressed = "";
        if(CustRes_isEnabled)
        {
            ResGIFPath_compressed = file_path + "/" + file_name + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height,10)+"_opt.gif";
        }
        else
        {
            ResGIFPath_compressed = file_path + "/" + file_name + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_opt.gif";
        }
        OutPutPath_Final = Gif_compressGif(ResGIFPath,ResGIFPath_compressed);
    }
    //============================== 删除缓存文件 ====================================================
    file_DelDir(SplitFramesFolderPath);
    //============================= 删除原文件 &  & 更新table status ============================
    if(DelOriginal)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath,OutPutPath_Final);
        if (replacement == ReplacementResult::Failed) { emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0; }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath, OutPutPath_Final);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath, OutPutPath_Final);
            }
        }
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(OutPutPath_Final,SourceFile_fullPath);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //===========================  ==============================
    return 0;
}



/*

  =============================================================================================
  =============================================================================================
  ============================= Waifu2x_NCNN_Vulkan_Video =======================================
  =============================================================================================
  =============================================================================================


*/

int MainWindow::Realsr_NCNN_Vulkan_Video(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool isCacheExists = false;
    bool isVideoConfigChanged = true;
    //========================= 拆解map得到参数 =============================
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_video->item(rowNum,2)->text();
    auto listingFailed = [&](QProcess *process = nullptr) {
        if(process) { process->close(); delete process; }
        ReportCurrentFileStop();
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
    };
    if(!QFile::exists(SourceFile_fullPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //==========================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    //===================================================================
    const ResolutionLookup resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to read custom resolution for [") + SourceFile_fullPath + "]: " + resolution.error);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //生成mp4
    QString video_mp4_fullpath=video_To_CFRMp4(SourceFile_fullPath);
    if(!QFile::exists(video_mp4_fullpath))//检查是否成功生成mp4
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Cannot convert video format to mp4.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============ 读取自定义分辨率设定 ==============
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = resolution.record;//res_map["fullpath"],["height"],["width"]
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    //=================
    QJsonObject jobNames;
    if (!processingVideoNames(backendClient, SourceFile_fullPath, &jobNames)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0;
    }
    QString AudioPath = jobNames.value("audio").toString();
    QString SplitFramesFolderPath = jobNames.value("split").toString();
    QString ScaledFramesFolderPath = jobNames.value("scaled").toString();
    //==========================
    //   检测之前的视频配置文件
    //==========================
    QString VideoConfiguration_fullPath = jobNames.value("config").toString();
    if(QFile::exists(VideoConfiguration_fullPath))
    {
        QSettings *configIniRead = new QSettings(VideoConfiguration_fullPath, QSettings::IniFormat);
        configIniRead->setIniCodec(QTextCodec::codecForName("UTF-8"));
        //=================== 加载之前存储的视频信息 =========================
        int ScaleRatio_old = configIniRead->value("/VideoConfiguration/ScaleRatio").toInt();
        bool CustRes_isEnabled_old = configIniRead->value("/VideoConfiguration/CustRes_isEnabled").toBool();
        int CustRes_height_old = configIniRead->value("/VideoConfiguration/CustRes_height").toInt();
        int CustRes_width_old = configIniRead->value("/VideoConfiguration/CustRes_width").toInt();
        QString EngineName_old = configIniRead->value("/VideoConfiguration/EngineName").toString();
        bool isProcessBySegment_old = configIniRead->value("/VideoConfiguration/isProcessBySegment").toBool();
        //=================== 比对信息 ================================
        if(EngineName_old=="realsr-ncnn-vulkan")
        {
            if(CustRes_isEnabled_old==false&&CustRes_isEnabled==false)
            {
                if(ScaleRatio_old!=ScaleRatio)
                {
                    isVideoConfigChanged=true;
                }
                else
                {
                    isVideoConfigChanged=false;
                }
            }
            else
            {
                if(CustRes_isEnabled_old==true&&CustRes_isEnabled==true)
                {
                    if(CustRes_height_old!=CustRes_height||CustRes_width_old!=CustRes_width)
                    {
                        isVideoConfigChanged=true;
                    }
                    else
                    {
                        isVideoConfigChanged=false;
                    }
                }
                else
                {
                    isVideoConfigChanged=true;
                }
            }
            if(isProcessBySegment_old==true)
            {
                isVideoConfigChanged=true;
            }
        }
        else
        {
            isVideoConfigChanged=true;
        }
    }
    else
    {
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"realsr-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
    }
    //=======================
    //   检测缓存是否存在
    //=======================
    if(QFile::exists(video_mp4_fullpath)&&file_isDirExist(SplitFramesFolderPath)&&file_isDirExist(ScaledFramesFolderPath)&&QFile::exists(VideoConfiguration_fullPath))
    {
        if(!isVideoConfigChanged)
        {
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file is detected and processing of the previous video cache will continue. If you want to restart processing of the current video:[")+SourceFile_fullPath+tr("], delete the cache manually."));
        }
        else
        {
            //========
            QFile::remove(VideoConfiguration_fullPath);
            file_DelDir(SplitFramesFolderPath);
            QFile::remove(AudioPath);
            DelVfiDir(video_mp4_fullpath);
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"realsr-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
            //=======
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file was detected, but because you changed the settings about the video resolution, the previous cache will be deleted and processing of the video:[")+SourceFile_fullPath+tr("] will restart."));
        }
    }
    else
    {
        //========
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        QFile::remove(AudioPath);
        DelVfiDir(video_mp4_fullpath);
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"realsr-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
        //========
    }
    if(!isCacheExists)
    {
        //============================== 拆分 ==========================================
        if(file_isDirExist(SplitFramesFolderPath))
        {
            file_DelDir(SplitFramesFolderPath);
            file_mkDir(SplitFramesFolderPath);
        }
        else
        {
            file_mkDir(SplitFramesFolderPath);
        }
        QFile::remove(AudioPath);
        const bool splitSucceeded = video_video2images(video_mp4_fullpath,SplitFramesFolderPath,AudioPath);
        if(waifu2x_STOP || QProcess_stop)
        {
            ReportCurrentFileStop();
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        if(!splitSucceeded)
        {
            ReportCurrentFileStop();
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
    }
    //============================== 扫描获取文件名 ===============================
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list)) { listingFailed(); return 0; }
    if(!isCacheExists)
    {
        if(Frame_fileName_list.isEmpty())//检查是否成功拆分为帧
        {
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;//如果启用stop位,则直接return
        }
    }
    //============================== 放大 =======================================
    //===========建立存储放大后frame的文件夹===========
    if(!isCacheExists)
    {
        if(file_isDirExist(ScaledFramesFolderPath))
        {
            file_DelDir(ScaledFramesFolderPath);
            file_mkDir(ScaledFramesFolderPath);
        }
        else
        {
            file_mkDir(ScaledFramesFolderPath);
        }
    }
    //==========开始放大==========================
    //读取放大倍数
    int ScaleRatio_Original = 2;
    if(CustRes_isEnabled == true)
    {
        ScaleRatio_Original = CustRes_CalNewScaleRatio(video_mp4_fullpath,CustRes_height,CustRes_width);
    }
    else
    {
        ScaleRatio_Original = ui->doubleSpinBox_ScaleRatio_video->value();
    }
    int ScaleRatio_Max=Calculate_Temporary_ScaleRatio_RealsrNCNNVulkan(ScaleRatio_Original);
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    //读取初始放大倍率
    int Initial_ScaleRatio = 4;
    if(!Frame_fileName_list.isEmpty())
    {
        QString Full_Path_File = "";
        for(int i = 0; i < Frame_fileName_list.size(); i++)
        {
            QString tmp = Frame_fileName_list.at(i);
            Full_Path_File = SplitFramesFolderPath + "/" + tmp;
            QFileInfo finfo(Full_Path_File);
            if(finfo.suffix()=="png")break;
        }
#ifdef PLATFORM_LINUX
        const auto dimensions = Image_Gif_Read_Resolution(Full_Path_File);
        if (!dimensions) {
            emit Send_TextBrowser_NewMessage(tr("Unable to inspect cached frame dimensions: ") + Full_Path_File);
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
        const int Frame_height = dimensions->value("height");
#else
        QImage qimage_original;
        qimage_original.load(Full_Path_File);
        int Frame_height = qimage_original.height();
#endif
        QMap<QString,int> res_map = video_get_Resolution(SourceFile_fullPath);
        int Video_height = res_map["height"];
        if(Frame_height>0 && Video_height>0 && Frame_height>=Video_height)//判断是否读取失败
        {
            Initial_ScaleRatio = 4*(Frame_height/Video_height);
        }
    }
    //初始化进度讯息
    QStringList initialScaledFrames;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &initialScaledFrames)) { listingFailed(); return 0; }
    int NumOfSplitFrames = Frame_fileName_list.size()+initialScaledFrames.size();
    if(ui->checkBox_ShowInterPro->isChecked())
    {
        int NumOfRounds=0;
        for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max; ScaleRatio_Current_tmp*=4)
        {
            NumOfRounds++;
        }
        ReportCurrentFileStart(file_name+"."+file_ext,NumOfSplitFrames*NumOfRounds);
    }
    //读取配置讯息
    QString Realsr_NCNN_Vulkan_Settings_str = Realsr_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_video_internal->value());
    QProcess *Waifu2x = new QProcess();
    QString program = resolveEnginePath(Current_Path, "realsr-ncnn-vulkan", "realsr-ncnn-vulkan");
    bool waifu2x_qprocess_failed = false;
    int CountFinishedRounds=0;
    //====
    for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max && Frame_fileName_list.isEmpty()==false; ScaleRatio_Current_tmp*=4)
    {
        for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
        {
            QString ErrorMSG="";
            QString StanderMSG="";
            //==========
            waifu2x_qprocess_failed = false;
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s 4 " + Realsr_NCNN_Vulkan_Settings_str;
            StartProcessCommand(Waifu2x, cmd);
            while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
            while(!Waifu2x->waitForFinished(650)&&!QProcess_stop)
            {
                if(waifu2x_STOP)
                {
                    QStringList FinfishedFileList_FileNames;
                    bool finishedFilesListed = WaitForEngineIO_NcnnVulkan(ScaledFramesFolderPath, &FinfishedFileList_FileNames);
                    Waifu2x->close();
                    //============
                    QString file_name_tmp;
                    QStringList FileNames_ScaledFramesFolderPath;
                    bool scaledFilesListed = file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &FileNames_ScaledFramesFolderPath);
                    if(finishedFilesListed && scaledFilesListed)
                    for(int i=0; i<FileNames_ScaledFramesFolderPath.size(); i++)
                    {
                        file_name_tmp = FileNames_ScaledFramesFolderPath.at(i);
                        if(FinfishedFileList_FileNames.contains(file_name_tmp))
                        {
                            QFile::remove(SplitFramesFolderPath + "/" + file_name_tmp);
                        }
                        else
                        {
                            QFile::remove(ScaledFramesFolderPath + "/" + file_name_tmp);
                        }
                    }
                    //=============
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                    mutex_ThreadNumRunning.lock();
                    ThreadNumRunning--;
                    mutex_ThreadNumRunning.unlock();
                    return 0;
                }
                ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    waifu2x_qprocess_failed = true;
                    Waifu2x->close();
                    break;
                }
                if(ui->checkBox_ShowInterPro->isChecked())
                {
                    QStringList scaledFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFrames)) { listingFailed(Waifu2x); return 0; }
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+scaledFrames.size());
                }
            }
            //===============
            if(waifu2x_qprocess_failed==false)
            {
                ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    waifu2x_qprocess_failed = true;
                }
            }
            //========= 检测是否成功,是否需要重试 ============
            QStringList scaledFrames;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFrames)) { listingFailed(Waifu2x); return 0; }
            if((NumOfSplitFrames == scaledFrames.size())&&!waifu2x_qprocess_failed)
            {
                break;
            }
            else
            {
                //失败
                file_DelDir(ScaledFramesFolderPath);
                file_mkDir(ScaledFramesFolderPath);
                if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                Delay_sec_sleep(5);
            }
        }
        //===========
        //根据轮数修改参数
        if(ScaleRatio_Current_tmp<ScaleRatio_Max)
        {
            QStringList SplitFolderList;
            if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &SplitFolderList)) { listingFailed(Waifu2x); return 0; }
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) { listingFailed(Waifu2x); return 0; }
            file_mkDir(ScaledFramesFolderPath);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList Frame_fileName_list_scaled;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled)) { listingFailed(Waifu2x); return 0; }
    if(Frame_fileName_list_scaled.size()<NumOfSplitFrames)
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to scale all frames.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //======================================== 组装 ======================================================
    QString video_mp4_scaled_fullpath = "";
    const QString dimensions = CustRes_isEnabled ? QString::number(CustRes_width)+"x"+QString::number(CustRes_height) : QString::number(ScaleRatio)+"x";
    if (!processingVideoOutput(backendClient, SourceFile_fullPath, dimensions, QJsonValue(), &video_mp4_scaled_fullpath)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0;
    }
    const int assemblyResult = video_images2video(video_mp4_fullpath,video_mp4_scaled_fullpath,ScaledFramesFolderPath,AudioPath,CustRes_isEnabled,CustRes_height,CustRes_width,isOverScaled);
    if(assemblyResult < 0 || QFile::exists(video_mp4_scaled_fullpath)==false)//检查是否成功成功生成视频
    {
        if(waifu2x_STOP)
        {
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble pictures into videos.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============================== 删除缓存文件 ====================================================
    if(ui->checkBox_KeepVideoCache->isChecked()==false)
    {
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        QFile::remove(AudioPath);
        if(SourceFile_fullPath!=video_mp4_fullpath)QFile::remove(video_mp4_fullpath);
    }
    else
    {
        DelOriginal=false;
    }
    //============================= 删除原文件 &  & 更新table status ============================
    if(DelOriginal)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath,video_mp4_scaled_fullpath);
        if (replacement == ReplacementResult::Failed) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0; }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
        }
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(video_mp4_scaled_fullpath,SourceFile_fullPath);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //===========================  ==============================
    return 0;
}
/*
#### 分段处理 ####
调用realser-ncnn-vulkan处理视频
读取设置,拆分,创建放大子线程,组装视频
*/
int MainWindow::Realsr_NCNN_Vulkan_Video_BySegment(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool isVideoConfigChanged = true;
    int SegmentDuration = ui->spinBox_SegmentDuration->value();
    //========================= 拆解map得到参数 =============================
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_video->item(rowNum,2)->text();
    auto listingFailed = [&](QProcess *process = nullptr) {
        if(process) { process->close(); delete process; }
        ReportCurrentFileStop();
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
    };
    if(!QFile::exists(SourceFile_fullPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //==========================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    //===================================================================
    const ResolutionLookup resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to read custom resolution for [") + SourceFile_fullPath + "]: " + resolution.error);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //生成mp4
    QString video_mp4_fullpath=video_To_CFRMp4(SourceFile_fullPath);
    if(!QFile::exists(video_mp4_fullpath))//检查是否成功生成mp4
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Cannot convert video format to mp4.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============ 读取自定义分辨率设定 ==============
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = resolution.record;//res_map["fullpath"],["height"],["width"]
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    //=================
    QJsonObject jobNames;
    if (!processingVideoNames(backendClient, SourceFile_fullPath, &jobNames)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0;
    }
    QString AudioPath = jobNames.value("audio").toString();
    QString SplitFramesFolderPath = jobNames.value("split").toString();
    QString ScaledFramesFolderPath = jobNames.value("scaled").toString();
    //===
    QString VideoClipsFolderPath, VideoClipsFolderName;
    if (!processingVideoClips(backendClient, SourceFile_fullPath, video_getClipsFolderNo(), &VideoClipsFolderPath, &VideoClipsFolderName)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0;
    }
    const ProcessingClipReservation clipReservation(VideoClipsFolderPath);
    //==========================
    //   检测之前的视频配置文件
    //==========================
    QString VideoConfiguration_fullPath = jobNames.value("config").toString();
    if(QFile::exists(VideoConfiguration_fullPath))
    {
        QSettings *configIniRead = new QSettings(VideoConfiguration_fullPath, QSettings::IniFormat);
        configIniRead->setIniCodec(QTextCodec::codecForName("UTF-8"));
        //=================== 加载之前存储的视频信息 =========================
        int ScaleRatio_old = configIniRead->value("/VideoConfiguration/ScaleRatio").toInt();
        bool CustRes_isEnabled_old = configIniRead->value("/VideoConfiguration/CustRes_isEnabled").toBool();
        int CustRes_height_old = configIniRead->value("/VideoConfiguration/CustRes_height").toInt();
        int CustRes_width_old = configIniRead->value("/VideoConfiguration/CustRes_width").toInt();
        QString EngineName_old = configIniRead->value("/VideoConfiguration/EngineName").toString();
        bool isProcessBySegment_old = configIniRead->value("/VideoConfiguration/isProcessBySegment").toBool();
        bool isVideoFrameInterpolationEnabled_old = configIniRead->value("/VideoConfiguration/isVideoFrameInterpolationEnabled").toBool();
        int MultipleOfFPS_old = configIniRead->value("/VideoConfiguration/MultipleOfFPS").toInt();
        //=================== 比对信息 ================================
        if(EngineName_old=="realsr-ncnn-vulkan")
        {
            if(CustRes_isEnabled_old==false&&CustRes_isEnabled==false)
            {
                if(ScaleRatio_old!=ScaleRatio)
                {
                    isVideoConfigChanged=true;
                }
                else
                {
                    isVideoConfigChanged=false;
                }
            }
            else
            {
                if(CustRes_isEnabled_old==true&&CustRes_isEnabled==true)
                {
                    if(CustRes_height_old!=CustRes_height||CustRes_width_old!=CustRes_width)
                    {
                        isVideoConfigChanged=true;
                    }
                    else
                    {
                        isVideoConfigChanged=false;
                    }
                }
                else
                {
                    isVideoConfigChanged=true;
                }
            }
            if(isProcessBySegment_old == false)
            {
                isVideoConfigChanged=true;
            }
            if(isVideoFrameInterpolationEnabled_old != ui->groupBox_FrameInterpolation->isChecked())
            {
                isVideoConfigChanged=true;
            }
            if(MultipleOfFPS_old != ui->spinBox_MultipleOfFPS_VFI->value() && ui->groupBox_FrameInterpolation->isChecked())
            {
                isVideoConfigChanged=true;
            }
        }
        else
        {
            isVideoConfigChanged=true;
        }
        //============ 修正文件夹名称 =============
        QString VideoClipsFolderPath_old = configIniRead->value("/VideoConfiguration/VideoClipsFolderPath").toString();
        QString VideoClipsFolderName_old = configIniRead->value("/VideoConfiguration/VideoClipsFolderName").toString();
        file_mkDir(VideoClipsFolderPath_old);
        if(file_isDirExist(VideoClipsFolderPath_old)==true)
        {
            VideoClipsFolderPath = VideoClipsFolderPath_old;
            VideoClipsFolderName = VideoClipsFolderName_old;
        }
    }
    else
    {
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"realsr-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),ui->spinBox_MultipleOfFPS_VFI->value());
    }
    //=======================
    //   检测缓存是否存在
    //=======================
    if(file_isDirExist(SplitFramesFolderPath))
    {
        if(!isVideoConfigChanged)
        {
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file is detected and processing of the previous video cache will continue. If you want to restart processing of the current video:[")+SourceFile_fullPath+tr("], delete the cache manually."));
        }
        else
        {
            //========
            QFile::remove(VideoConfiguration_fullPath);
            file_DelDir(SplitFramesFolderPath);
            if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
            QFile::remove(AudioPath);
            DelVfiDir(video_mp4_fullpath);
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"realsr-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),ui->spinBox_MultipleOfFPS_VFI->value());
            //=======
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file was detected, but because you changed the settings about the video resolution, the previous cache will be deleted and processing of the video:[")+SourceFile_fullPath+tr("] will restart."));
        }
    }
    else
    {
        //========
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
        QFile::remove(AudioPath);
        DelVfiDir(video_mp4_fullpath);
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"realsr-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),ui->spinBox_MultipleOfFPS_VFI->value());
        //========
    }
    /*====================================
                  提取音频
    ======================================*/
    if(!QFile::exists(AudioPath))
    {
        video_get_audio(video_mp4_fullpath,AudioPath);
    }
    //================================== 开始分段处理视频 =================================================
    int StartTime = 0;//起始时间(秒)
    int VideoDuration = video_get_duration(video_mp4_fullpath);
    bool isSplitComplete = false;
    bool isScaleComplete = false;
    /*
    ============================================
                  开始之前先读取进度
    ============================================
    */
    int OLD_SegmentDuration=-1;
    bool read_OLD_SegmentDuration =false;
    int LastVideoClipNo = -1;
#ifdef PLATFORM_LINUX
    QJsonObject segmentState = video_NextSegment(VideoConfiguration_fullPath, VideoDuration, SegmentDuration);
    if (segmentState.isEmpty()) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); return 0; }
    StartTime = segmentState.value("start_time").toInt();
    isSplitComplete = segmentState.value("split_complete").toBool();
    isScaleComplete = segmentState.value("scale_complete").toBool();
    OLD_SegmentDuration = segmentState.value("old_duration").toInt(-1);
    LastVideoClipNo = segmentState.value("last_clip").toInt(-1);
#else
    if(QFile::exists(VideoConfiguration_fullPath))
    {
        QSettings *configIniRead = new QSettings(VideoConfiguration_fullPath, QSettings::IniFormat);
        configIniRead->setIniCodec(QTextCodec::codecForName("UTF-8"));
        //=================== 加载进度 =========================
        StartTime = configIniRead->value("/Progress/StartTime").toInt();
        isSplitComplete = configIniRead->value("/Progress/isSplitComplete").toBool();
        isScaleComplete = configIniRead->value("/Progress/isScaleComplete").toBool();
        OLD_SegmentDuration = configIniRead->value("/Progress/OLDSegmentDuration").toInt();
        LastVideoClipNo = configIniRead->value("/Progress/LastVideoClipNo").toInt();
    }
#endif
    if(OLD_SegmentDuration>0)
    {
        read_OLD_SegmentDuration = true;
    }
    /*
    加载进度条
    */
    int SegmentDuration_tmp_progressbar = 0;
    if(read_OLD_SegmentDuration)
    {
        SegmentDuration_tmp_progressbar = OLD_SegmentDuration;
    }
    else
    {
        SegmentDuration_tmp_progressbar = SegmentDuration;
    }
    if(ui->checkBox_ShowInterPro->isChecked()&&VideoDuration>SegmentDuration_tmp_progressbar)
    {
        ReportCurrentFileStart(file_name+"."+file_ext,VideoDuration);
        if(StartTime>0)
        {
            ReportCurrentFileAddDuration(StartTime);
        }
    }
    /*
    ============================================
                    正式开始处理
    ============================================
    */
    int SegmentDuration_tmp=0;
#ifndef PLATFORM_LINUX
    int TimeLeft_tmp=0;
#endif
#ifdef PLATFORM_LINUX
    while(true)
#else
    while(VideoDuration>StartTime)
#endif
    {
        /*==========================
                计算视频片段时间
        ==========================*/
#ifdef PLATFORM_LINUX
        segmentState = video_NextSegment(VideoConfiguration_fullPath, VideoDuration, SegmentDuration);
        if (segmentState.isEmpty()) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); return 0; }
        if (segmentState.value("stage").toString() == "finished") break;
        StartTime = segmentState.value("start_time").toInt();
        SegmentDuration_tmp = segmentState.value("duration").toInt();
        isSplitComplete = segmentState.value("split_complete").toBool();
        isScaleComplete = segmentState.value("scale_complete").toBool();
        LastVideoClipNo = segmentState.value("last_clip").toInt(-1);
        read_OLD_SegmentDuration = false;
#else
        TimeLeft_tmp = VideoDuration-StartTime;
        if((TimeLeft_tmp)>=SegmentDuration)
        {
            SegmentDuration_tmp = SegmentDuration;
        }
        else
        {
            SegmentDuration_tmp = TimeLeft_tmp;
        }
        if(read_OLD_SegmentDuration)
        {
            SegmentDuration_tmp = OLD_SegmentDuration;
            read_OLD_SegmentDuration=false;
        }
#endif
        /*==========================
                 拆分视频片段
        ==========================*/
        if(isSplitComplete==false)
        {
            if(file_isDirExist(SplitFramesFolderPath))
            {
                file_DelDir(SplitFramesFolderPath);
                file_mkDir(SplitFramesFolderPath);
            }
            else
            {
                file_mkDir(SplitFramesFolderPath);
            }
            const bool splitSucceeded = video_video2images_ProcessBySegment(video_mp4_fullpath,SplitFramesFolderPath,StartTime,SegmentDuration_tmp);
            if(waifu2x_STOP || QProcess_stop)
            {
                ReportCurrentFileStop();
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                return 0;//如果启用stop位,则直接return
            }
            if(!splitSucceeded)
            {
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
        }
        /*==========================
               处理视频片段的帧
        ==========================*/
        bool isOverScaled=false;
        if(isScaleComplete==false)
        {
            //============================== 扫描获取文件名 ===============================
            QStringList Frame_fileName_list;
            if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list)) { listingFailed(); return 0; }
            if(isSplitComplete==false)
            {
                if(Frame_fileName_list.isEmpty())//检查是否成功拆分为帧
                {
                    emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                    emit Send_progressbar_Add();
                    return 0;//如果启用stop位,则直接return
                }
            }
            /*
            记录进度
            帧拆分成功
            */
            emit Send_video_write_Progress_ProcessBySegment(VideoConfiguration_fullPath,StartTime,true,false,SegmentDuration_tmp,LastVideoClipNo);
            //============================== 放大 =======================================
            //===========建立存储放大后frame的文件夹===========
            if(isSplitComplete==false)
            {
                if(file_isDirExist(ScaledFramesFolderPath))
                {
                    file_DelDir(ScaledFramesFolderPath);
                    file_mkDir(ScaledFramesFolderPath);
                }
                else
                {
                    file_mkDir(ScaledFramesFolderPath);
                }
            }
            //==========开始放大==========================
            //读取放大倍数
            int ScaleRatio_Original = 2;
            if(CustRes_isEnabled == true)
            {
                ScaleRatio_Original = CustRes_CalNewScaleRatio(video_mp4_fullpath,CustRes_height,CustRes_width);
            }
            else
            {
                ScaleRatio_Original = ui->doubleSpinBox_ScaleRatio_video->value();
            }
            int ScaleRatio_Max=Calculate_Temporary_ScaleRatio_RealsrNCNNVulkan(ScaleRatio_Original);
            isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
            //读取初始放大倍率
            int Initial_ScaleRatio = 4;
            if(!Frame_fileName_list.isEmpty())
            {
                QString Full_Path_File = "";
                for(int i = 0; i < Frame_fileName_list.size(); i++)
                {
                    QString tmp = Frame_fileName_list.at(i);
                    Full_Path_File = SplitFramesFolderPath + "/" + tmp;
                    QFileInfo finfo(Full_Path_File);
                    if(finfo.suffix()=="png")break;
                }
#ifdef PLATFORM_LINUX
                const auto dimensions = Image_Gif_Read_Resolution(Full_Path_File);
                if (!dimensions) {
                    emit Send_TextBrowser_NewMessage(tr("Unable to inspect cached frame dimensions: ") + Full_Path_File);
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                    emit Send_progressbar_Add();
                    return 0;
                }
                const int Frame_height = dimensions->value("height");
#else
                QImage qimage_original;
                qimage_original.load(Full_Path_File);
                int Frame_height = qimage_original.height();
#endif
                QMap<QString,int> res_map = video_get_Resolution(SourceFile_fullPath);
                int Video_height = res_map["height"];
                if(Frame_height>0 && Video_height>0 && Frame_height>=Video_height)//判断是否读取失败
                {
                    Initial_ScaleRatio = 4*(Frame_height/Video_height);
                }
            }
            //初始化进度讯息
            QStringList initialScaledFrames;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &initialScaledFrames)) { listingFailed(); return 0; }
            int NumOfSplitFrames = Frame_fileName_list.size()+initialScaledFrames.size();
            int CurrentFileProgress_MAX = 0;
            int CurrentFileProgress_OLD = 0;
            int CurrentFileProgress_New = 0;
            if(ui->checkBox_ShowInterPro->isChecked())
            {
                int NumOfRounds=0;
                for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max; ScaleRatio_Current_tmp*=4)
                {
                    NumOfRounds++;
                }
                CurrentFileProgress_MAX =NumOfSplitFrames*NumOfRounds;
            }
            //读取配置讯息
            QString Realsr_NCNN_Vulkan_Settings_str = Realsr_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_video_internal->value());
            QProcess *Waifu2x = new QProcess();
                    QString program = resolveEnginePath(Current_Path, "realsr-ncnn-vulkan", "realsr-ncnn-vulkan");
            bool waifu2x_qprocess_failed = false;
            int CountFinishedRounds=0;
            //====
            for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max && Frame_fileName_list.isEmpty()==false; ScaleRatio_Current_tmp*=4)
            {
                for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
                {
                    QString ErrorMSG="";
                    QString StanderMSG="";
                    //==========
                    waifu2x_qprocess_failed = false;
                    QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s 4 " + Realsr_NCNN_Vulkan_Settings_str;
                    StartProcessCommand(Waifu2x, cmd);
                    while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
                    while(!Waifu2x->waitForFinished(650)&&!QProcess_stop)
                    {
                        if(waifu2x_STOP)
                        {
                            QStringList FinfishedFileList_FileNames;
                            bool finishedFilesListed = WaitForEngineIO_NcnnVulkan(ScaledFramesFolderPath, &FinfishedFileList_FileNames);
                            Waifu2x->close();
                            //============
                            QString file_name_tmp;
                            QStringList FileNames_ScaledFramesFolderPath;
                            bool scaledFilesListed = file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &FileNames_ScaledFramesFolderPath);
                            if(finishedFilesListed && scaledFilesListed)
                            for(int i=0; i<FileNames_ScaledFramesFolderPath.size(); i++)
                            {
                                file_name_tmp = FileNames_ScaledFramesFolderPath.at(i);
                                if(FinfishedFileList_FileNames.contains(file_name_tmp))
                                {
                                    QFile::remove(SplitFramesFolderPath + "/" + file_name_tmp);
                                }
                                else
                                {
                                    QFile::remove(ScaledFramesFolderPath + "/" + file_name_tmp);
                                }
                            }
                            //=============
                            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                            mutex_ThreadNumRunning.lock();
                            ThreadNumRunning--;
                            mutex_ThreadNumRunning.unlock();
                            return 0;
                        }
                        ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                        StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                        if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                        {
                            waifu2x_qprocess_failed = true;
                            Waifu2x->close();
                            break;
                        }
                        if(ui->checkBox_ShowInterPro->isChecked())
                        {
                            QStringList scaledFrames;
                            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFrames)) { listingFailed(Waifu2x); return 0; }
                            CurrentFileProgress_New = (NumOfSplitFrames*CountFinishedRounds)+scaledFrames.size();
                            if(CurrentFileProgress_New!=CurrentFileProgress_OLD)
                            {
                                emit Send_TextBrowser_NewMessage(tr("File name:[")+SourceFile_fullPath+tr("]  Scale progress:[")+QString::number(CurrentFileProgress_New,10)+"/"+QString::number(CurrentFileProgress_MAX,10)+tr("] Duration progress:[")+QString::number(StartTime,10)+"s/"+QString::number(VideoDuration,10)+"s]");
                                CurrentFileProgress_OLD=CurrentFileProgress_New;
                            }
                        }
                    }
                    //===============
                    if(waifu2x_qprocess_failed==false)
                    {
                        ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                        StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                        if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                        {
                            waifu2x_qprocess_failed = true;
                        }
                    }
                    //========= 检测是否成功,是否需要重试 ============
                    QStringList scaledFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFrames)) { listingFailed(Waifu2x); return 0; }
                    if((NumOfSplitFrames == scaledFrames.size())&&!waifu2x_qprocess_failed)
                    {
                        break;
                    }
                    else
                    {
                        //失败
                        file_DelDir(ScaledFramesFolderPath);
                        file_mkDir(ScaledFramesFolderPath);
                        if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                        emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                        Delay_sec_sleep(5);
                    }
                }
                //===========
                //根据轮数修改参数
                if(ScaleRatio_Current_tmp<ScaleRatio_Max)
                {
                    QStringList SplitFolderList;
                    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &SplitFolderList)) { listingFailed(Waifu2x); return 0; }
                    if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) { listingFailed(Waifu2x); return 0; }
                    file_mkDir(ScaledFramesFolderPath);
                }
                CountFinishedRounds++;
            }
            //================ 扫描放大后的帧文件数量,判断是否放大成功 =======================
            QStringList Frame_fileName_list_scaled;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled)) { listingFailed(Waifu2x); return 0; }
            if(Frame_fileName_list_scaled.size()<NumOfSplitFrames)
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to scale all frames.]"));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;//如果启用stop位,则直接return
            }
            /*
            记录进度
            帧处理成功
            */
            emit Send_video_write_Progress_ProcessBySegment(VideoConfiguration_fullPath,StartTime,true,true,SegmentDuration_tmp,LastVideoClipNo);
        }
        /*==========================
            组装视频片段(由帧到视频)
        ==========================*/
        if(!file_isDirExist(VideoClipsFolderPath))
        {
            file_mkDir(VideoClipsFolderPath);
        }
        int VideoClipNo = LastVideoClipNo+1;
        QString video_mp4_scaled_clip_fullpath = VideoClipsFolderPath+"/"+QString::number(VideoClipNo,10)+".mp4";
        const int assemblyResult = video_images2video(video_mp4_fullpath,video_mp4_scaled_clip_fullpath,ScaledFramesFolderPath,"",CustRes_isEnabled,CustRes_height,CustRes_width,isOverScaled);
        if(assemblyResult < 0 || !QFile::exists(video_mp4_scaled_clip_fullpath))//检查是否成功成功生成视频
        {
            if(waifu2x_STOP)
            {
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                return 0;//如果启用stop位,则直接return
            }
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble pictures into videos.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;//如果启用stop位,则直接return
        }
        /*==========================
              处理完当前片段
        ==========================*/
        if(ui->checkBox_ShowInterPro->isChecked())
        {
            ReportCurrentFileAddDuration(SegmentDuration_tmp);
        }
#ifdef PLATFORM_LINUX
        StartTime = video_AdvanceSegment(VideoConfiguration_fullPath, StartTime, SegmentDuration_tmp, VideoClipNo);
        if (StartTime < 0) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); return 0; }
#else
        StartTime+=SegmentDuration_tmp;
#endif
        isSplitComplete = false;
        isScaleComplete = false;
        LastVideoClipNo=VideoClipNo;
#ifndef PLATFORM_LINUX
        emit Send_video_write_Progress_ProcessBySegment(VideoConfiguration_fullPath,StartTime,false,false,-1,VideoClipNo);
#endif
    }
    ReportCurrentFileStop();
    //======================================================
    //                    组装(片段到成片)
    //======================================================
    QString video_mp4_scaled_fullpath = "";
    const QString dimensions = CustRes_isEnabled ? QString::number(CustRes_width)+"x"+QString::number(CustRes_height) : QString::number(ScaleRatio)+"x";
    if (!processingVideoOutput(backendClient, SourceFile_fullPath, dimensions, QJsonValue(), &video_mp4_scaled_fullpath)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0;
    }
    if(!video_AssembleVideoClips(VideoClipsFolderPath,VideoClipsFolderName,video_mp4_scaled_fullpath,AudioPath)
       || QFile::exists(video_mp4_scaled_fullpath)==false)//检查是否成功生成视频
    {
        if(waifu2x_STOP)
        {
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble video clips.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============================== 删除缓存文件 ====================================================
    if(ui->checkBox_KeepVideoCache->isChecked()==false)
    {
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
        QFile::remove(AudioPath);
        if(SourceFile_fullPath!=video_mp4_fullpath)QFile::remove(video_mp4_fullpath);
    }
    else
    {
        DelOriginal=false;
    }
    //============================= 删除原文件 &  & 更新table status ============================
    if(DelOriginal)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath,video_mp4_scaled_fullpath);
        if (replacement == ReplacementResult::Failed) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0; }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
        }
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(video_mp4_scaled_fullpath,SourceFile_fullPath);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //===========================  ==============================
    return 0;
}


/*
Realsr_NCNN_Vulkan
预读取引擎配置
*/
QString MainWindow::Realsr_NCNN_Vulkan_PreLoad_Settings()
{
    QString Realsr_NCNN_Vulkan_Settings_str = " ";
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()!="auto")
        {
            Realsr_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()+" ");
        }
        //Tile Size
        Realsr_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_TileSize_RealsrNCNNVulkan->value(),10)+" ");
    }
    //TTA
    if(ui->checkBox_TTA_RealsrNCNNVulkan->isChecked())
    {
        Realsr_NCNN_Vulkan_Settings_str.append("-x ");
    }
    //Model
    QString Waifu2x_folder_path = resolveEngineDirectory(Current_Path, "realsr-ncnn-vulkan");
    switch(ui->comboBox_Model_RealsrNCNNVulkan->currentIndex())
    {
        case 0:
            {
                Realsr_NCNN_Vulkan_Settings_str.append("-m \""+Waifu2x_folder_path+"/models-DF2K_JPEG\" ");
                break;
            }
        case 1:
            {
                Realsr_NCNN_Vulkan_Settings_str.append("-m \""+Waifu2x_folder_path+"/models-DF2K\" ");
                break;
            }
    }
    Realsr_NCNN_Vulkan_Settings_str.append("-j 1:1:1 ");
    //=======================================
    return Realsr_NCNN_Vulkan_Settings_str;
}
/*
Realsr_NCNN_Vulkan
读取配置生成配置QString
*/
QString MainWindow::Realsr_NCNN_Vulkan_ReadSettings()
{
    QString Realsr_NCNN_Vulkan_Settings_str = "";
    Realsr_NCNN_Vulkan_Settings_str.append(Realsr_NCNN_Vulkan_PreLoad_Settings_Str);
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked())
    {
        //==========多显卡==========
        QMap<QString,QString> GPUInfo = RealsrNcnnVulkan_MultiGPU();
        //GPU ID
        Realsr_NCNN_Vulkan_Settings_str.append("-g "+GPUInfo["ID"]+" ");
        //Tile Size
        Realsr_NCNN_Vulkan_Settings_str.append("-t "+GPUInfo["TileSize"]+" ");
    }
    //=======================================
    return Realsr_NCNN_Vulkan_Settings_str;
}

/*
================================================================================
                    Realsr NCNN Vulkan 检测可用GPU
=================================================================================
*/
/*
点击检测gpu按键时:
*/
void MainWindow::on_pushButton_DetectGPU_RealsrNCNNVulkan_clicked()
{
    //====
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    Available_GPUID_Realsr_ncnn_vulkan.clear();
#ifdef PLATFORM_LINUX
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::Realsr_ncnn_vulkan_DetectGPU));
#else
    QtConcurrent::run(this, &MainWindow::Realsr_ncnn_vulkan_DetectGPU);
#endif
}
/*
检测可用GPU ID中:
*/
int MainWindow::Realsr_ncnn_vulkan_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
#ifdef PLATFORM_LINUX
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("realsr-ncnn-vulkan"), &Available_GPUID_Realsr_ncnn_vulkan, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_Realsr_ncnn_vulkan_DetectGPU_finished(); return 0; }
#else
    //===============
    QString InputPath = Current_Path + "/Compatibility_Test/Compatibility_Test.jpg";
    QString OutputPath = Current_Path + "/Compatibility_Test/res.png";
    QFile::remove(OutputPath);
    //==============
    QString Waifu2x_folder_path = resolveEngineDirectory(Current_Path, "realsr-ncnn-vulkan");
    QString program = resolveEnginePath(Current_Path, "realsr-ncnn-vulkan", "realsr-ncnn-vulkan");
    QString model_path = Waifu2x_folder_path+"/models-DF2K_JPEG";
    //===========
    int GPU_ID=-1;
    //=========
    while(true)
    {
        QFile::remove(OutputPath);
        QProcess *Waifu2x = new QProcess();
        QString gpu_str = " -g "+QString::number(GPU_ID,10)+" ";
        QString cmd = "\"" + program + "\"" + " -i " + "\"" + InputPath + "\"" + " -o " + "\"" + OutputPath + "\"" + " -s 4 -t 32 -m " + "\"" + model_path + "\" -g "+QString::number(GPU_ID,10);
        StartProcessCommand(Waifu2x, cmd);
        while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
        while(!Waifu2x->waitForFinished(100)&&!QProcess_stop) {}
        if(QFile::exists(OutputPath) && (Waifu2x->readAllStandardError().toLower().contains("failed")||Waifu2x->readAllStandardOutput().toLower().contains("failed"))==false)
        {
            Available_GPUID_Realsr_ncnn_vulkan.append(QString::number(GPU_ID,10));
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
    QFile::remove(OutputPath);
#endif
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_Realsr_ncnn_vulkan.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_Realsr_ncnn_vulkan_DetectGPU_finished();
    return 0;
}
/*
检测完成,向可用gpu列表和多显卡列表内填充数据:
*/
int MainWindow::Realsr_ncnn_vulkan_DetectGPU_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DumpProcessorList_converter->setEnabled(1);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(1);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(1);
    //====
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.clear();
    ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->clear();
    //===
    ui->comboBox_GPUID_RealsrNCNNVulkan->clear();
    ui->comboBox_GPUID_RealsrNCNNVulkan->addItem("auto");
    if(!Available_GPUID_Realsr_ncnn_vulkan.isEmpty())
    {
        for(int i=0; i<Available_GPUID_Realsr_ncnn_vulkan.size(); i++)
        {
            ui->comboBox_GPUID_RealsrNCNNVulkan->addItem(Available_GPUID_Realsr_ncnn_vulkan.at(i));
            AddGPU_MultiGPU_RealsrNcnnVulkan(Available_GPUID_Realsr_ncnn_vulkan.at(i));
        }
    }
    //====
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setText(tr("Detect available GPU ID"));
    //====
    return 0;
}
/*
RealsrNcnnVulkan_MultiGPU
向Realsr_NCNN_Vulkan_ReadSettings()提交显卡信息.
通过 轮流提交显卡信息+多线程 一起实现多显卡
*/
QMap<QString,QString> MainWindow::RealsrNcnnVulkan_MultiGPU()
{
    MultiGPU_QMutex_RealsrNcnnVulkan.lock();
    //====
    int MAX_GPU_ID_RealsrNcnnVulkan = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size()-1;
    if(GPU_ID_RealsrNcnnVulkan_MultiGPU>MAX_GPU_ID_RealsrNcnnVulkan)
    {
        GPU_ID_RealsrNcnnVulkan_MultiGPU=0;
    }
    //======
    QMap<QString,QString> GPUInfo;
    do
    {
        GPUInfo = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(GPU_ID_RealsrNcnnVulkan_MultiGPU);
        if(GPUInfo["isEnabled"] != "true")
        {
            GPU_ID_RealsrNcnnVulkan_MultiGPU++;
            if(GPU_ID_RealsrNcnnVulkan_MultiGPU>MAX_GPU_ID_RealsrNcnnVulkan)
            {
                GPU_ID_RealsrNcnnVulkan_MultiGPU=0;
            }
        }
        else
        {
            break;
        }
    }
    while(true);
    //======
    GPU_ID_RealsrNcnnVulkan_MultiGPU++;
    if(GPU_ID_RealsrNcnnVulkan_MultiGPU>MAX_GPU_ID_RealsrNcnnVulkan)
    {
        GPU_ID_RealsrNcnnVulkan_MultiGPU=0;
    }
    //======
    MultiGPU_QMutex_RealsrNcnnVulkan.unlock();
    return GPUInfo;
}
/*
向多显卡的显卡信息列表中添加显卡信息
*/
void MainWindow::AddGPU_MultiGPU_RealsrNcnnVulkan(QString GPUID)
{
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = "true";
    GPUInfo["TileSize"] = "100";
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.append(GPUInfo);
    ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->addItem(GPUID);
    ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->setCurrentIndex(0);
}

void MainWindow::on_checkBox_MultiGPU_RealsrNcnnVulkan_stateChanged(int)
{
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked())
    {
        ui->comboBox_GPUID_RealsrNCNNVulkan->setEnabled(0);
        ui->frame_TileSize_RealsrNcnnVulkan->setEnabled(0);
        ui->groupBox_GPUSettings_MultiGPU_RealsrNcnnVulkan->setEnabled(1);
    }
    else
    {
        ui->comboBox_GPUID_RealsrNCNNVulkan->setEnabled(1);
        ui->frame_TileSize_RealsrNcnnVulkan->setEnabled(1);
        ui->groupBox_GPUSettings_MultiGPU_RealsrNcnnVulkan->setEnabled(0);
    }
}

void MainWindow::on_checkBox_MultiGPU_RealsrNcnnVulkan_clicked()
{
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked())
    {
        if(GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please detect available GPU ID before enable Multi-GPU."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_RealsrNcnnVulkan->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available GPUs."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_RealsrNcnnVulkan->setChecked(0);
            return;
        }
    }
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan_currentIndexChanged(int)
{
    if(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
    ui->checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan->setChecked(GPUInfo["isEnabled"] == "true");
    ui->spinBox_TileSize_CurrentGPU_MultiGPU_RealsrNcnnVulkan->setValue(GPUInfo["TileSize"].toInt());
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
    if(ui->checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan->isChecked())
    {
        GPUInfo["isEnabled"] = "true";
    }
    else
    {
        GPUInfo["isEnabled"] = "false";
    }
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_RealsrNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex(),GPUInfo);
        ui->checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan->setChecked(1);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 GPUs need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_RealsrNcnnVulkan_valueChanged(int)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
    GPUInfo["TileSize"] = QString::number(ui->spinBox_TileSize_CurrentGPU_MultiGPU_RealsrNcnnVulkan->value(),10);
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex(),GPUInfo);
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_RealsrNcnnVulkan_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(GPU_ID);
        if(GPUInfo["isEnabled"] != "true")
        {
            continue;
        }
        else
        {
            MultiGPUSettings_str.append("GPU ID:["+GPUInfo["ID"]+"] | "+tr("Tile size:")+"["+GPUInfo["TileSize"]+"]\n\n");
        }
    }
    //=========
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Current Multi-GPU settings"));
    MSG->setText(MultiGPUSettings_str);
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
}
/*
RealSR 块大小调整按钮
*/
void MainWindow::on_pushButton_Add_TileSize_RealsrNCNNVulkan_clicked()
{
    ui->spinBox_TileSize_RealsrNCNNVulkan->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealsrNCNNVulkan->value()));
}

void MainWindow::on_pushButton_Minus_TileSize_RealsrNCNNVulkan_clicked()
{
    ui->spinBox_TileSize_RealsrNCNNVulkan->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealsrNCNNVulkan->value()));
}

/*
计算 临时放大倍率
*/
int MainWindow::Calculate_Temporary_ScaleRatio_RealsrNCNNVulkan(int ScaleRatio)
{
    int ScaleRatio_tmp=0;
    //如果设定的scaleRatio不是偶数,则+1,并输出到tmp
    if((ScaleRatio%2)==0)
    {
        ScaleRatio_tmp = ScaleRatio;
    }
    else
    {
        ScaleRatio_tmp = ScaleRatio+1;
    }
    //判断是否为4的幂数
    if((((ScaleRatio_tmp&(ScaleRatio_tmp-1))==0)&&(ScaleRatio_tmp&0x555555555))!=true)
    {
        for(int i=1; true; i++)
        {
            int pow_ =pow(4,i);
            if(pow_>=ScaleRatio_tmp)
            {
                ScaleRatio_tmp=pow_;
                break;
            }
        }
    }
    return ScaleRatio_tmp;
}

/*
Realsr_NCNN_Vulkan
读取引擎配置
*/
QString MainWindow::Realsr_NCNN_Vulkan_ReadSettings_Video_GIF(int ThreadNum)
{
    QString Realsr_NCNN_Vulkan_Settings_str = " ";
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()!="auto")
        {
            Realsr_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()+" ");
        }
        //Tile Size
        Realsr_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_TileSize_RealsrNCNNVulkan->value(),10)+" ");
        //线程数量
        QString jobs_num_str = QString("%1").arg(ThreadNum);
        Realsr_NCNN_Vulkan_Settings_str.append("-j "+jobs_num_str+":"+jobs_num_str+":"+jobs_num_str+" ");
    }
    else
    {
        //==============多显卡================
        int NumOfGPUs_Available = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size();//获取显卡总数
        int NumOfGPUs_Enabled = 0;
        QString GPU_ID_cmd = "-g ";
        QString TileSize_cmd = "-t ";
        for(int i=0; i<NumOfGPUs_Available; i++)
        {
            QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(i);
            if(GPUInfo["isEnabled"] != "true")continue;
            NumOfGPUs_Enabled++;
            if(i==0)
            {
                GPU_ID_cmd.append(GPUInfo["ID"]);
                TileSize_cmd.append(GPUInfo["TileSize"]);
            }
            else
            {
                GPU_ID_cmd.append(","+GPUInfo["ID"]);
                TileSize_cmd.append(","+GPUInfo["TileSize"]);
            }
        }
        Realsr_NCNN_Vulkan_Settings_str.append(GPU_ID_cmd+" ");
        Realsr_NCNN_Vulkan_Settings_str.append(TileSize_cmd+" ");
        //线程数量
        int NumOfThreads_PerGPU = ThreadNum/NumOfGPUs_Enabled;
        if(NumOfThreads_PerGPU<1)NumOfThreads_PerGPU=1;
        int LoadAndWrite_tnum = NumOfGPUs_Enabled*NumOfThreads_PerGPU;
        QString Jobs_cmd = "";
        for(int i=0; i<NumOfGPUs_Enabled; i++)
        {
            if(i==0)
            {
                Jobs_cmd.append(QString("%1").arg(NumOfThreads_PerGPU));
            }
            else
            {
                Jobs_cmd.append(QString(",%1").arg(NumOfThreads_PerGPU));
            }
        }
        Realsr_NCNN_Vulkan_Settings_str.append(QString("-j %1:").arg(LoadAndWrite_tnum)+Jobs_cmd+QString(":%1 ").arg(LoadAndWrite_tnum));
    }
    //TTA
    if(ui->checkBox_TTA_RealsrNCNNVulkan->isChecked())
    {
        Realsr_NCNN_Vulkan_Settings_str.append("-x ");
    }
    //Model
    QString Waifu2x_folder_path = resolveEngineDirectory(Current_Path, "realsr-ncnn-vulkan");
    switch(ui->comboBox_Model_RealsrNCNNVulkan->currentIndex())
    {
        case 0:
            {
                Realsr_NCNN_Vulkan_Settings_str.append("-m \""+Waifu2x_folder_path+"/models-DF2K_JPEG\" ");
                break;
            }
        case 1:
            {
                Realsr_NCNN_Vulkan_Settings_str.append("-m \""+Waifu2x_folder_path+"/models-DF2K\" ");
                break;
            }
    }
    //=======================================
    return Realsr_NCNN_Vulkan_Settings_str;
}
/*
放大 APNG
*/
bool MainWindow::APNG_RealsrNCNNVulkan(QString splitFramesFolder,QString scaledFramesFolder,QString sourceFileFullPath,QStringList framesFileName_qStrList,QString resultFileFullPath)
{
    CurrentFileProgressScope progressScope(this);
    auto listingFailed = [&](QProcess *process) {
        if(process) { process->close(); delete process; }
        ReportCurrentFileStop();
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Unable to list frames.]"));
    };
    const ResolutionLookup resolution = CustRes_lookup(sourceFileFullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to read custom resolution for [") + sourceFileFullPath + "]: " + resolution.error);
        return false;
    }
    //生成文件夹
    file_DelDir(scaledFramesFolder);
    file_mkDir(scaledFramesFolder);
    //============================================================
    //开始放大
    //读取放大倍数
    int ScaleRatio_Original = 2;
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        QMap<QString, QString> Res_map = resolution.record;//res_map["fullpath"],["height"],["width"]
        ScaleRatio_Original = CustRes_CalNewScaleRatio(sourceFileFullPath,Res_map["height"].toInt(),Res_map["width"].toInt());
    }
    else
    {
        ScaleRatio_Original = ui->doubleSpinBox_ScaleRatio_gif->value();
    }
    int ScaleRatio_Max=Calculate_Temporary_ScaleRatio_RealsrNCNNVulkan(ScaleRatio_Original);
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    //初始化进度讯息
    int NumOfSplitFrames = framesFileName_qStrList.size();
    if(ui->checkBox_ShowInterPro->isChecked())
    {
        int NumOfRounds=0;
        for(int ScaleRatio_Current_tmp=4; ScaleRatio_Current_tmp<=ScaleRatio_Max; ScaleRatio_Current_tmp*=4)
        {
            NumOfRounds++;
        }
        ReportCurrentFileStart(file_getBaseName(sourceFileFullPath)+"."+sourceFileFullPath.split(".").last(),NumOfSplitFrames*NumOfRounds);
    }
    //读取配置讯息
    QString Realsr_NCNN_Vulkan_Settings_str = Realsr_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value());
    QProcess *Waifu2x = new QProcess();
    QString program = resolveEnginePath(Current_Path, "realsr-ncnn-vulkan", "realsr-ncnn-vulkan");
    bool waifu2x_qprocess_failed = false;
    int CountFinishedRounds=0;
    //====
    for(int ScaleRatio_Current_tmp=4; ScaleRatio_Current_tmp<=ScaleRatio_Max && framesFileName_qStrList.isEmpty()==false; ScaleRatio_Current_tmp*=4)
    {
        for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
        {
            QString ErrorMSG="";
            QString StanderMSG="";
            //==========
            waifu2x_qprocess_failed = false;
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + splitFramesFolder + "\"" + " -o " + "\"" + scaledFramesFolder + "\"" + " -s 4 " + Realsr_NCNN_Vulkan_Settings_str;
            StartProcessCommand(Waifu2x, cmd);
            while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
            while(!Waifu2x->waitForFinished(650)&&!QProcess_stop)
            {
                if(waifu2x_STOP)
                {
                    Waifu2x->close();
                    mutex_ThreadNumRunning.lock();
                    ThreadNumRunning--;
                    mutex_ThreadNumRunning.unlock();
                    return false;
                }
                ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    waifu2x_qprocess_failed = true;
                    Waifu2x->close();
                    break;
                }
                if(ui->checkBox_ShowInterPro->isChecked())
                {
                    QStringList scaledFrames;
                    if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &scaledFrames)) { listingFailed(Waifu2x); return false; }
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+scaledFrames.size());
                }
            }
            //===============
            if(waifu2x_qprocess_failed==false)
            {
                ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    waifu2x_qprocess_failed = true;
                }
            }
            //========= 检测是否成功,是否需要重试 ============
            QStringList scaledFrames;
            if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &scaledFrames)) { listingFailed(Waifu2x); return false; }
            if((NumOfSplitFrames == scaledFrames.size())&&!waifu2x_qprocess_failed)
            {
                break;
            }
            else
            {
                //失败
                file_DelDir(scaledFramesFolder);
                file_mkDir(scaledFramesFolder);
                if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                Delay_sec_sleep(5);
            }
        }
        //===========
        //根据轮数修改参数
        if(ScaleRatio_Current_tmp<ScaleRatio_Max)
        {
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(scaledFramesFolder, splitFramesFolder, true)) { listingFailed(Waifu2x); return false; }
            file_mkDir(scaledFramesFolder);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList framesFileName_qStrList_scaled;
    if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &framesFileName_qStrList_scaled)) { listingFailed(Waifu2x); return false; }
    if(NumOfSplitFrames!=framesFileName_qStrList_scaled.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Failed to scale frames.]"));
        return false;
    }
    //============================================================
    //组装apng
    return APNG_Frames2APNG(sourceFileFullPath, scaledFramesFolder, resultFileFullPath, isOverScaled);
}
