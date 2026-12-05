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
#ifdef PLATFORM_LINUX
#include "../ipc/gpu_detection_request.h"
#endif
#ifdef PLATFORM_LINUX
#include "cancellable_request.h"
#include "image_request.h"
#endif
#include "ui_mainwindow.h"
#include "gif_engine_settings.h"
#include "processing_names.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMutexLocker>
#ifdef PLATFORM_LINUX
#include <QImageReader>
#include <QUuid>
#include <QTemporaryDir>
#include <chrono>
#include <future>
#endif

int MainWindow::RealCUGAN_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    //============================= 读取设置 ================================
    int DenoiseLevel = ui->comboBox_Denoise_RealCUGAN->currentIndex();
#ifndef PLATFORM_LINUX
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
#endif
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
    //========= 转换到 PNG =========
    QString SourceFile_fullPath_Original = SourceFile_fullPath;
#ifdef PLATFORM_LINUX
    QTemporaryDir staging(QFileInfo(SourceFile_fullPath_Original).absolutePath() + QStringLiteral("/.image2x-XXXXXX"));
    if (!staging.isValid()) {
        Image_ProcessingFailed(rowNum, tr("Unable to create image staging directory."));
        return 0;
    }
    const auto resolution = CustRes_lookup(SourceFile_fullPath_Original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + resolution.error);
        return 0;
    }
    const QJsonValue customSize = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const QJsonValue customLabel = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width"), resolution.record.value("height")})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_RealCUGAN_ImageMultiGPU->isChecked();
    const QString format = ui->comboBox_ImageSaveFormat->currentText();
    QJsonValue sourceAlpha(QJsonValue::Null);
    if ((format == "jpg" || format == "tga") && ui->checkBox_AutoDetectAlphaChannel->isChecked()) {
        const QImage image(SourceFile_fullPath_Original);
        if (!image.isNull()) sourceAlpha = image.hasAlphaChannel();
    }
    const QString requestId = QStringLiteral("real-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {"type", "real_image"}, {"id", requestId}, {"engine", "realcugan-ncnn-vulkan"},
        {"original", SourceFile_fullPath_Original}, {"directory", staging.path()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", customSize},
        {"denoise", DenoiseLevel}, {"variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
        {"always_use_2x", ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
        {"tta", ui->checkBox_TTA_RealCUGAN->isChecked()}, {"multi_gpu", multiGpu},
        {"gpu", multiGpu ? QStringLiteral("auto") : ui->comboBox_GPUID_RealCUGAN->currentText()},
        {"gpu_ids", multiGpu ? QJsonValue(ui->lineEdit_RealCUGAN_ImageGPUIds->text()) : QJsonValue()},
        {"tile", QString::number(ui->spinBox_TileSize_RealCUGAN->value())}, {"timeout_ms", 120000},
        {"retry_count", ui->spinBox_retry->value() + ForceRetryCount - 1},
        {"aspect", Image_AspectMode()}, {"format", format}, {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel},
        {"scale_text", QString("%1").arg(ui->doubleSpinBox_ScaleRatio_image->value())},
        {"custom_label", customLabel}, {"source_has_alpha", sourceAlpha}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QMap<QString, QString>>()](const QString &jobId) mutable {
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
                const QJsonValue devices = data.value("devices");
                const QJsonValue tileValue = data.value("tile");
                if (!devices.isArray() || !tileValue.isString() || devices.toArray().isEmpty()) return;
                QStringList ids;
                for (const QJsonValue &device : devices.toArray()) {
                    if (!device.isString() || device.toString().isEmpty()) return;
                    ids.append(device.toString());
                }
                {
                    // Keep the cursor shared with existing workers, without holding its lock during IPC.
                    QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
                    const QString tile = tileValue.toString();
                    bool matches = GPUIDs_List_MultiGPU_RealCUGAN.size() == ids.size();
                    for (int i = 0; matches && i < ids.size(); ++i) {
                        const auto &gpu = GPUIDs_List_MultiGPU_RealCUGAN.at(i);
                        matches = gpu.value("ID") == ids.at(i) && gpu.value("TileSize") == tile
                            && gpu.value("isEnabled") == "true";
                    }
                    if (!matches) {
                        const int previous = GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU;
                        const QString next = previous >= 0 && previous < GPUIDs_List_MultiGPU_RealCUGAN.size()
                            ? GPUIDs_List_MultiGPU_RealCUGAN.at(previous).value("ID") : QString();
                        GPUIDs_List_MultiGPU_RealCUGAN.clear();
                        for (const QString &id : ids)
                            GPUIDs_List_MultiGPU_RealCUGAN.append(QMap<QString, QString>{
                                {"ID", id}, {"TileSize", tile}, {"isEnabled", "true"}});
                        GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU = qMax(0, ids.indexOf(next));
                    }
                    if (GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU < 0
                        || GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU >= ids.size())
                        GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU = 0;
                    const int selected = GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU;
                    allocations.insert(key, GPUIDs_List_MultiGPU_RealCUGAN.at(selected));
                    GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU = (selected + 1) % ids.size();
                }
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
        if (diagnostic == QStringLiteral("Enter distinct numeric Real-CUGAN GPU IDs.")) {
            Image_ProcessingFailed(rowNum, tr("Enter distinct numeric Real-CUGAN GPU IDs."));
            return 0;
        }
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
    const auto customResolution = CustRes_lookup(SourceFile_fullPath_Original);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + customResolution.error);
        return 0;
    }
    if(customResolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = customResolution.record;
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
    QJsonObject names;
    if (!processingImageNames(backendClient, SourceFile_fullPath, SourceFile_fullPath, ScaleRatio,
                              DenoiseLevel, CustRes_isEnabled, CustRes_width, CustRes_height, &names))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan image output names."));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();
        return 0;
    }
    const QString file_name = names.value("base_name").toString();
    const QString file_ext = names.value("extension").toString();
    const QString file_path = names.value("directory").toString();
    const QString OutPut_Path = names.value("output").toString();
    //============================== 放大 =======================================
    int ScaleRatio_tmp = 0;
    int Initial_ScaleRatio = 0;
    QList<BackendImageStage> stages;
    QString planningError;
    QString modelRecord;
#ifdef PLATFORM_LINUX
    QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("plan_realcugan_image")},
        {QStringLiteral("id"), QStringLiteral("realcugan-image-plan")},
        {QStringLiteral("input_path"), SourceFile_fullPath},
        {QStringLiteral("directory"), file_path},
        {QStringLiteral("base_name"), file_name},
        {QStringLiteral("extension"), file_ext},
        {QStringLiteral("scale"), ScaleRatio},
        {QStringLiteral("denoise"), DenoiseLevel},
        {QStringLiteral("always_use_2x"), ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
    };
    QJsonObject response = backendClient->runRequestBlocking(request, 5000);
    QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("realcugan_image_plan")
        && data.value(QStringLiteral("stages")).isArray())
    {
        QJsonArray devices;
        const bool multiGpu = ui->checkBox_OutPath_isEnabled->isChecked();
        for (const QJsonValue &stage : data.value(QStringLiteral("stages")).toArray())
        {
            Q_UNUSED(stage);
            if (multiGpu)
            {
                const QMap<QString, QString> gpu = RealCUGAN_NCNN_Vulkan_MultiGPU();
                devices.append(QJsonObject{{QStringLiteral("gpu"), gpu.value(QStringLiteral("ID"))},
                                           {QStringLiteral("tile"), gpu.value(QStringLiteral("TileSize"))}});
            }
            else
            {
                devices.append(QJsonObject{
                    {QStringLiteral("gpu"), ui->comboBox_GPUID_RealCUGAN->currentText()},
                    {QStringLiteral("tile"), QString::number(ui->spinBox_retry->value())}});
            }
        }
        request.insert(QStringLiteral("settings"), QJsonObject{
            {QStringLiteral("variant"), ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
            {QStringLiteral("multi_gpu"), multiGpu},
            {QStringLiteral("devices"), devices}});
        response = backendClient->runRequestBlocking(request, 5000);
        data = response.value(QStringLiteral("data")).toObject();
    }
    if (!response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("realcugan_image_plan"))
    {
        planningError = data.value(QStringLiteral("message")).toString();
        if (planningError.isEmpty())
            planningError = QStringLiteral("Rust backend did not provide a Real-CUGAN image plan.");
    }
    else
    {
        ScaleRatio_tmp = data.value(QStringLiteral("scale")).toInt();
        Initial_ScaleRatio = data.value(QStringLiteral("initial_scale")).toInt();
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
                planningError = QStringLiteral("Rust backend returned an invalid Real-CUGAN image plan.");
                break;
            }
            stages.append(BackendImageStage{input, output, arguments});
        }
        if (stages.isEmpty() || ScaleRatio_tmp < 2 || Initial_ScaleRatio < 2 || modelRecord.isEmpty())
            planningError = QStringLiteral("Rust backend returned an invalid Real-CUGAN image plan.");
    }
#else
    QString program = backendClient->runtimeExecutable(
        QStringLiteral("realcugan-ncnn-vulkan"));
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealCUGAN_NCNNVulkan(ScaleRatio);
    ScaleRatio_tmp=result_map["ScaleRatio_tmp"];
    Initial_ScaleRatio=result_map["Initial_ScaleRatio"];
    QString inputPath = SourceFile_fullPath;
    int denoiseLevel = DenoiseLevel;
    for(int i=Initial_ScaleRatio; i<=ScaleRatio_tmp; i*=Initial_ScaleRatio)
    {
        const QString outputPath = file_path + "/" + file_name + "_waifu2x_"
            + QString::number(i, 10) + "x_" + QString::number(DenoiseLevel, 10)
            + "n_" + file_ext + ".png";
        const QString cmd = "\"" + program + "\" -i \"" + inputPath
            + "\" -o \"" + outputPath + "\" -s "
            + QString::number(Initial_ScaleRatio, 10) + " -n "
            + QString::number(denoiseLevel, 10) + " "
            + RealCUGAN_NCNN_Vulkan_ReadSettings();
        const QStringList commandParts = QProcess::splitCommand(cmd);
        stages.append(BackendImageStage{inputPath, outputPath, commandParts.mid(1)});
        inputPath = outputPath;
        denoiseLevel = -1;
    }
    modelRecord = QStringLiteral("realcugan-%1-up%2x-%3")
        .arg(ui->comboBox_ModelVariant_RealCUGAN->currentText().mid(7))
        .arg(Initial_ScaleRatio)
        .arg(ui->comboBox_Denoise_RealCUGAN->currentText());
#endif
    //======
    BackendProcessResult result;
    if (planningError.isEmpty())
        result = backendClient->runImageStagesBlocking(
            QStringLiteral("realcugan-ncnn-vulkan"), modelRecord, stages, 120000,
            ui->spinBox_retry->value() + ForceRetryCount - 1);
    else
        result.diagnostic = planningError;
    QString OutputPath_tmp = stages.isEmpty() ? QString() : stages.last().outputPath;
    if (!result.succeeded() || !QFile::exists(OutputPath_tmp))
    {
        qWarning().noquote() << "[image2x] realcugan-ncnn-vulkan failed:"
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
        QString OutPut_Path_CustRes = names.value("custom_output").toString();
#ifdef PLATFORM_LINUX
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
        QFile::remove(OutPut_Path_CustRes);
        QFile::rename(OutPut_Path,OutPut_Path_CustRes);
#endif
        OutPutPath_Final = OutPut_Path_CustRes;
    }
    //=========================== 另存为JPG&压缩JPG ===========================================
    OutPutPath_Final = SaveImageAs_FormatAndQuality(SourceFile_fullPath_Original,OutPutPath_Final,true,DenoiseLevel);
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
            return RealCUGAN_NCNN_Vulkan_Image(rowNum,true);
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
  ============================= RealCUGAN_NCNN_Vulkan_GIF =======================================
  =============================================================================================
  =============================================================================================

*/

int MainWindow::RealCUGAN_NCNN_Vulkan_GIF(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
#ifdef PLATFORM_LINUX
    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    const QString source = Table_model_gif->item(rowNum, 2)->text();
    if (!backendClient)
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to read GIF or access the Rust backend: ") + source);
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    const double requestedScale = ui->doubleSpinBox_ScaleRatio_gif->value();
    const auto customResolution = CustRes_lookup(source);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + customResolution.error);
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    const bool custom = customResolution.status == ResolutionLookup::Status::Found;
    QJsonObject settings = GifEngineSettings::read(ui);
    const QString engine = settings.value("engine").toString();
    const bool realcugan = engine == QStringLiteral("realcugan-ncnn-vulkan");
    const int denoise = realcugan ? ui->comboBox_Denoise_RealCUGAN->currentIndex()
                                  : ui->spinBox_DenoiseLevel_gif->value();
    const QStringList variants{QStringLiteral("models-se"), QStringLiteral("models-pro"),
                               QStringLiteral("models-nose")};
    const int variant = ui->comboBox_ModelVariant_RealCUGAN->currentIndex();
    if (engine.isEmpty() || settings.value("model").toString().isEmpty()
        || (realcugan && (variant < 0 || variant >= variants.size())))
    {
        emit Send_TextBrowser_NewMessage(tr("Invalid GIF engine settings."));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    QStringList options;
    if (realcugan) options = QProcess::splitCommand(
        RealCUGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value()));
    if (engine == QStringLiteral("waifu2x-converter") && settings.value("gpu_on_demand").toBool()) {
        QJsonArray devices;
        {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
            for (const auto &device : GPUIDs_List_MultiGPU_Waifu2xConverter) {
                if (device.value("isEnabled") != "true") continue;
                bool validId = false, validTile = false;
                const uint id = device.value("ID").toUInt(&validId);
                const uint tile = device.value("TileSize").toUInt(&validTile);
                if (!validId || !validTile) {
                    emit Send_TextBrowser_NewMessage(tr("Invalid Converter processor settings."));
                    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                    emit Send_progressbar_Add();
                    return 0;
                }
                devices.append(QJsonObject{{"id", QString::number(id)}, {"tile", double(tile)}});
            }
        }
        if (devices.isEmpty()) {
            emit Send_TextBrowser_NewMessage(tr("No Converter processor is enabled."));
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
        settings.insert("devices", devices);
        settings.insert("gpu_on_demand", false);
    }
    const bool gpuOnDemand = settings.value("gpu_on_demand").toBool();
    const int modelIndex = options.indexOf(QStringLiteral("-m"));
    if (modelIndex >= 0 && modelIndex + 1 < options.size())
    {
        options.removeAt(modelIndex + 1);
        options.removeAt(modelIndex);
    }
    const QString aspect = CustRes_AspectRatioMode == Qt::IgnoreAspectRatio ? QStringLiteral("exact")
        : CustRes_AspectRatioMode == Qt::KeepAspectRatio ? QStringLiteral("fit")
        : QStringLiteral("expand");
    const QString id = QStringLiteral("gif-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeoutMs = 3600000;
    QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("process_gif")},
        {QStringLiteral("id"), id},
        {QStringLiteral("input_path"), source},
        {QStringLiteral("engine"), engine},
        {QStringLiteral("requested_scale"), requestedScale},
        {QStringLiteral("custom_width"), custom ? QJsonValue(customResolution.record.value("width").toInt()) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("custom_height"), custom ? QJsonValue(customResolution.record.value("height").toInt()) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("aspect"), aspect},
        {QStringLiteral("always_use_2x"), ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
        {QStringLiteral("denoise"), denoise},
        {QStringLiteral("model"), settings.value("model")},
        {QStringLiteral("options"), QJsonArray::fromStringList(options)},
        {QStringLiteral("disable_resize"), ui->checkBox_DisableResize_gif->isChecked()},
        {QStringLiteral("optimize"), ui->checkBox_OptGIF->isChecked()},
        {QStringLiteral("retry_count"), qMax(0, ui->spinBox_retry->value() + ForceRetryCount - 1)},
        {QStringLiteral("gpu_on_demand"), gpuOnDemand},
        {QStringLiteral("timeout_ms"), timeoutMs},
        {QStringLiteral("delete_original"), ui->checkBox_DelOriginal->isChecked()},
        {QStringLiteral("replace_original"), ui->checkBox_ReplaceOriginalFile->isChecked()},
        {QStringLiteral("trash_original"), QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
        {QStringLiteral("trash_replaced"), QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
        {QStringLiteral("output_directory"), ui->checkBox_OutPath_isEnabled->isChecked() ? QJsonValue(OutPutFolder_main) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("keep_name"), ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
        {QStringLiteral("keep_parent"), ui->checkBox_KeepParentFolder->isChecked()},
        {QStringLiteral("overwrite"), ui->checkBox_OutPath_Overwrite->isChecked()},
    };
    if (!realcugan) request.insert(QStringLiteral("engine_settings"), settings);
    bool cancelled = false, cancellationAccepted = false;
    QMap<qint64, QMap<QString, QString>> allocations;
    const bool showProgress = ui->checkBox_ShowInterPro->isChecked();
    int displayedPass = -1;
    const QJsonObject response = CancellableRequest::run(
        backendClient, request, timeoutMs + 5000, id,
        [this] { return waifu2x_STOP || QProcess_stop; }, &cancelled, &cancellationAccepted,
        [this, &id, source, engine, gpuOnDemand, showProgress, &allocations, &displayedPass] {
          const auto supplyGpu = [&] {
            if (!gpuOnDemand) return;
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "srmd_gpu_poll"}, {"id", "gif-gpu-poll"}, {"target_id", id}}, 1000);
            const QJsonObject data = poll.value("data").toObject();
            const QJsonValue stageValue = data.value("stage");
            const QJsonValue generationValue = data.value("generation");
            const int stage = stageValue.toInt(-1);
            const double generation = generationValue.toDouble(-1);
            if (!poll.value("ok").toBool() || poll.value("event").toString() != "srmd_gpu_poll"
                || !stageValue.isDouble() || stage < 0 || double(stage) != stageValue.toDouble()
                || !generationValue.isDouble() || generation < 1 || generation > 9007199254740991.0
                || double(qint64(generation)) != generation) return;
            const qint64 key = qint64(generation);
            if (!allocations.contains(key)) {
                QMap<QString, QString> selected;
                if (engine == "waifu2x-ncnn-vulkan") selected = Waifu2x_NCNN_Vulkan_MultiGPU();
                else if (engine == "waifu2x-converter") selected = Waifu2xConverter_MultiGPU();
                else if (engine == "anime4k") {
                    const QStringList parts = QProcess::splitCommand(Anime4k_GetGPUInfo());
                    if (parts.size() == 4 && parts.at(0) == "-h" && parts.at(2) == "-d") {
                        selected["ID"] = parts.at(1);
                        selected["TileSize"] = parts.at(3);
                    }
                }
                else if (engine == "srmd-ncnn-vulkan") selected = SrmdNcnnVulkan_MultiGPU();
                else if (engine == "realsr-ncnn-vulkan") selected = RealsrNcnnVulkan_MultiGPU();
                else if (engine == "realesrgan-ncnn-vulkan") selected = RealESRGAN_NCNN_Vulkan_MultiGPU();
                else if (engine == "realcugan-ncnn-vulkan") selected = RealCUGAN_NCNN_Vulkan_MultiGPU();
                allocations.insert(key, selected);
            }
            const auto selected = allocations.value(key);
            if (selected.value("ID").isEmpty() || selected.value("TileSize").isEmpty()) {
                emit Send_TextBrowser_NewMessage(tr("No enabled GPU is available for the selected GIF engine."));
                backendClient->cancelFramesBlocking(id);
                return;
            }
            if (waifu2x_STOP || QProcess_stop) return;
            backendClient->runRequestBlocking({
                {"type", "srmd_gpu_supply"}, {"id", "gif-gpu-supply"}, {"target_id", id},
                {"stage", stage}, {"generation", generation}, {"gpu", selected.value("ID")},
                {"tile", selected.value("TileSize")}}, 1000);
          };
          supplyGpu();
          if (!showProgress || waifu2x_STOP || QProcess_stop) return;
          const QJsonObject progress = backendClient->runRequestBlocking({
              {"type", "gif_progress"}, {"id", "gif-progress"}, {"target_id", id}}, 1000);
          const QJsonObject data = progress.value("data").toObject();
          const int pass = data.value("pass").toInt(-1);
          const int total = data.value("total").toInt(-1);
          const int completed = data.value("completed").toInt(-1);
          if (!progress.value("ok").toBool() || progress.value("event").toString() != "gif_progress"
              || !data.value("active").toBool() || pass < 0 || total <= 0
              || completed < 0 || completed > total) return;
          if (pass != displayedPass) {
              if (displayedPass >= 0) ReportCurrentFileStop();
              ReportCurrentFileStart(QFileInfo(source).fileName(), total);
              displayedPass = pass;
          }
          ReportCurrentFileSet(completed);
        });
    if (displayedPass >= 0) ReportCurrentFileStop();
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    const QString status = data.value(QStringLiteral("status")).toString();
    const QString output = data.value(QStringLiteral("output_path")).toString();
    if (!response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("gif_result")
        || (status != QStringLiteral("Finished")
            && status != QStringLiteral("Finished, original file deleted"))
        || output.isEmpty() || !QFileInfo(output).isFile()
        || cancellationAccepted)
    {
        QString diagnostic = data.value(QStringLiteral("diagnostic")).toString();
        if (diagnostic.isEmpty()) diagnostic = data.value(QStringLiteral("message")).toString();
        if (diagnostic.isEmpty()) diagnostic = tr("GIF processing failed or its outcome could not be confirmed.");
        emit Send_TextBrowser_NewMessage(diagnostic);
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum,
            cancelled && cancellationAccepted ? "Interrupted" : "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    const QString diagnostic = data.value(QStringLiteral("diagnostic")).toString();
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, status);
    emit Send_progressbar_Add();
    return 0;
#else
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_gif->value();
    int DenoiseLevel = ui->comboBox_Denoise_RealCUGAN->currentIndex();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool OptGIF = ui->checkBox_OptGIF->isChecked();
    QString OutPutPath_Final ="";
    //========================= 拆解map得到参数 =============================
    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_gif->item(rowNum,2)->text();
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
    const auto customResolution = CustRes_lookup(SourceFile_fullPath);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + customResolution.error);
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if(customResolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = customResolution.record;
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    //==========================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    QString ResGIFPath = file_path + "/" + file_name + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_"+QString::number(DenoiseLevel, 10)+"n.gif";
    //=========================== 获取帧时间 ====================================
    int GIF_Duration = Gif_getDuration(SourceFile_fullPath);
    if(GIF_Duration==0)//检查是否成功获取duration
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Can't get Duration value of GIF file.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============================== 拆分 ==========================================
    QString SplitFramesFolderPath = file_path+"/"+file_name+"_SplitFrames_W2xEX";//拆分后存储frame的文件夹
    Gif_splitGif(SourceFile_fullPath,SplitFramesFolderPath);
    //============================== 扫描获取文件名 ===============================
    QProcess *listingProcess = nullptr;
    auto failListing = [&]() {
        if(listingProcess) { listingProcess->close(); delete listingProcess; listingProcess = nullptr; }
        ReportCurrentFileStop();
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [")+SourceFile_fullPath+tr("]."));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    };
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list)) return failListing();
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
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealCUGAN_NCNNVulkan(ScaleRatio_Original);
    int ScaleRatio_Max=result_map["ScaleRatio_tmp"];
    int Initial_ScaleRatio=result_map["Initial_ScaleRatio"];
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    //初始化进度讯息
    int NumOfSplitFrames = Frame_fileName_list.size();
    if(ui->checkBox_ShowInterPro->isChecked())
    {
        int NumOfRounds=0;
        for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
        {
            NumOfRounds++;
        }
        ReportCurrentFileStart(file_name+"."+file_ext,NumOfSplitFrames*NumOfRounds);
    }
    //读取配置讯息
    QString RealCUGAN_NCNN_Vulkan_Settings_str = RealCUGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value());
    QProcess *Waifu2x = new QProcess();
    listingProcess = Waifu2x;
    QString program = resolveEnginePath(Current_Path, "realcugan-ncnn-vulkan", "realcugan-ncnn-vulkan");
    bool waifu2x_qprocess_failed = false;
    int DenoiseLevel_tmp = DenoiseLevel;
    int CountFinishedRounds=0;
    //====
    for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max && Frame_fileName_list.isEmpty()==false; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
    {
        for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
        {
            QString ErrorMSG="";
            QString StanderMSG="";
            //==========
            waifu2x_qprocess_failed = false;
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealCUGAN_NCNN_Vulkan_Settings_str;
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
                    QStringList progressFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &progressFrames)) return failListing();
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+progressFrames.size());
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
            QStringList completedFrames;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &completedFrames)) return failListing();
            if((NumOfSplitFrames == completedFrames.size())&&!waifu2x_qprocess_failed)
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
        DenoiseLevel_tmp = -1;
        if(ScaleRatio_Current_tmp<ScaleRatio_Max)
        {
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) return failListing();
            file_mkDir(ScaledFramesFolderPath);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList Frame_fileName_list_scaled;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled)) return failListing();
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
        ResGIFPath = file_path + "/" + file_name + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height,10)+"_"+QString::number(DenoiseLevel, 10)+"n.gif";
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
            ResGIFPath_compressed = file_path + "/" + file_name + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height,10)+"_"+QString::number(DenoiseLevel, 10)+"n_opt.gif";
        }
        else
        {
            ResGIFPath_compressed = file_path + "/" + file_name + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_"+QString::number(DenoiseLevel, 10)+"n_opt.gif";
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
#endif
}

/*

  =============================================================================================
  =============================================================================================
  ============================= RealCUGAN_NCNN_Vulkan_Video =======================================
  =============================================================================================
  =============================================================================================


*/

int MainWindow::RealCUGAN_NCNN_Vulkan_Video(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    int DenoiseLevel = ui->comboBox_Denoise_RealCUGAN->currentIndex();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool isCacheExists = false;
    bool isVideoConfigChanged = true;
    //========================= 拆解map得到参数 =============================
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_video->item(rowNum,2)->text();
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
    const auto customResolution = CustRes_lookup(SourceFile_fullPath);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + customResolution.error);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if(customResolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = customResolution.record;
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
        int DenoiseLevel_old = configIniRead->value("/VideoConfiguration/DenoiseLevel").toInt();
        bool CustRes_isEnabled_old = configIniRead->value("/VideoConfiguration/CustRes_isEnabled").toBool();
        int CustRes_height_old = configIniRead->value("/VideoConfiguration/CustRes_height").toInt();
        int CustRes_width_old = configIniRead->value("/VideoConfiguration/CustRes_width").toInt();
        QString EngineName_old = configIniRead->value("/VideoConfiguration/EngineName").toString();
        bool isProcessBySegment_old = configIniRead->value("/VideoConfiguration/isProcessBySegment").toBool();
        //=================== 比对信息 ================================
        if(EngineName_old=="realcugan-ncnn-vulkan")
        {
            if(CustRes_isEnabled_old==false&&CustRes_isEnabled==false)
            {
                if(ScaleRatio_old!=ScaleRatio||DenoiseLevel_old!=DenoiseLevel)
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
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realcugan-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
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
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realcugan-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
            //=======
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file was detected, but because you changed the settings about the video resolution or denoise level, the previous cache will be deleted and processing of the video:[")+SourceFile_fullPath+tr("] will restart."));
        }
    }
    else
    {
        //========
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        QFile::remove(AudioPath);
        DelVfiDir(video_mp4_fullpath);
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realcugan-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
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
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        if(!splitSucceeded)
        {
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
    }
    //============================== 扫描获取文件名 ===============================
    QProcess *listingProcess = nullptr;
    auto failListing = [&]() {
        if(listingProcess) { listingProcess->close(); delete listingProcess; listingProcess = nullptr; }
        ReportCurrentFileStop();
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [")+SourceFile_fullPath+tr("]."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    };
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list)) return failListing();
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
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealCUGAN_NCNNVulkan(ScaleRatio_Original);
    int ScaleRatio_Max=result_map["ScaleRatio_tmp"];
    int Initial_ScaleRatio=result_map["Initial_ScaleRatio"];
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    //读取初始放大倍率
    int Start_ScaleRatio_Video = Initial_ScaleRatio;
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
            Start_ScaleRatio_Video = Initial_ScaleRatio*(Frame_height/Video_height);
        }
    }
    //初始化进度讯息
    QStringList initiallyScaledFrames;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &initiallyScaledFrames)) return failListing();
    int NumOfSplitFrames = Frame_fileName_list.size()+initiallyScaledFrames.size();
    if(ui->checkBox_ShowInterPro->isChecked())
    {
        int NumOfRounds=0;
        for(int ScaleRatio_Current_tmp=Start_ScaleRatio_Video; ScaleRatio_Current_tmp<=ScaleRatio_Max; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
        {
            NumOfRounds++;
        }
        ReportCurrentFileStart(file_name+"."+file_ext,NumOfSplitFrames*NumOfRounds);
    }
    //读取配置讯息
    QString RealCUGAN_NCNN_Vulkan_Settings_str = RealCUGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_video_internal->value());
    QProcess *Waifu2x = new QProcess();
    listingProcess = Waifu2x;
    QString program = resolveEnginePath(Current_Path, "realcugan-ncnn-vulkan", "realcugan-ncnn-vulkan");
    bool waifu2x_qprocess_failed = false;
    int DenoiseLevel_tmp = DenoiseLevel;
    int CountFinishedRounds=0;
    //====
    for(int ScaleRatio_Current_tmp=Start_ScaleRatio_Video; ScaleRatio_Current_tmp<=ScaleRatio_Max && Frame_fileName_list.isEmpty()==false; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
    {
        for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
        {
            QString ErrorMSG="";
            QString StanderMSG="";
            //==========
            waifu2x_qprocess_failed = false;
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealCUGAN_NCNN_Vulkan_Settings_str;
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
                    QStringList progressFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &progressFrames)) return failListing();
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+progressFrames.size());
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
            QStringList completedFrames;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &completedFrames)) return failListing();
            if((NumOfSplitFrames == completedFrames.size())&&!waifu2x_qprocess_failed)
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
        DenoiseLevel_tmp = -1;
        if(ScaleRatio_Current_tmp<ScaleRatio_Max)
        {
            QStringList SplitFolderList;
            if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &SplitFolderList)) return failListing();
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) return failListing();
            file_mkDir(ScaledFramesFolderPath);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //================ 扫描放大后的帧文件数量,判断是否放大成功 =======================
    QStringList Frame_fileName_list_scaled;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled)) return failListing();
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
    if (!processingVideoOutput(backendClient, SourceFile_fullPath, dimensions, DenoiseLevel, &video_mp4_scaled_fullpath)) {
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
调用RealCUGAN-NCNN-Vulkan处理视频
读取设置,拆分,创建放大子线程,组装视频
*/
int MainWindow::RealCUGAN_NCNN_Vulkan_Video_BySegment(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    int DenoiseLevel = ui->comboBox_Denoise_RealCUGAN->currentIndex();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool isVideoConfigChanged = true;
    int SegmentDuration = ui->spinBox_SegmentDuration->value();
    //========================= 拆解map得到参数 =============================
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_video->item(rowNum,2)->text();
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
    //生成mp4
    QString video_mp4_fullpath=video_To_CFRMp4(SourceFile_fullPath);
    if(!QFile::exists(video_mp4_fullpath))//检查是否成功生成mp4
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Cannot convert video format to mp4.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============== 读取自定义分辨率设定 ============
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    const auto customResolution = CustRes_lookup(SourceFile_fullPath);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + customResolution.error);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if(customResolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        QMap<QString, QString> Res_map = customResolution.record;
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
        int DenoiseLevel_old = configIniRead->value("/VideoConfiguration/DenoiseLevel").toInt();
        bool CustRes_isEnabled_old = configIniRead->value("/VideoConfiguration/CustRes_isEnabled").toBool();
        int CustRes_height_old = configIniRead->value("/VideoConfiguration/CustRes_height").toInt();
        int CustRes_width_old = configIniRead->value("/VideoConfiguration/CustRes_width").toInt();
        QString EngineName_old = configIniRead->value("/VideoConfiguration/EngineName").toString();
        bool isProcessBySegment_old = configIniRead->value("/VideoConfiguration/isProcessBySegment").toBool();
        //=================== 比对信息 ================================
        if(EngineName_old=="realcugan-ncnn-vulkan")
        {
            if(CustRes_isEnabled_old==false&&CustRes_isEnabled==false)
            {
                if(ScaleRatio_old!=ScaleRatio||DenoiseLevel_old!=DenoiseLevel)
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
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realcugan-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),0);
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
            if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realcugan-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),0);
            //=======
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file was detected, but because you changed the settings about the video resolution or denoise level, the previous cache will be deleted and processing of the video:[")+SourceFile_fullPath+tr("] will restart."));
        }
    }
    else
    {
        //========
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        QFile::remove(AudioPath);
        DelVfiDir(video_mp4_fullpath);
        if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realcugan-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),0);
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
    //==========开始放大前计算放大倍数===========
    int ScaleRatio_Original = 2;
    if(CustRes_isEnabled == true)
    {
        ScaleRatio_Original = CustRes_CalNewScaleRatio(video_mp4_fullpath,CustRes_height,CustRes_width);
    }
    else
    {
        ScaleRatio_Original = ui->doubleSpinBox_ScaleRatio_video->value();
    }
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealCUGAN_NCNNVulkan(ScaleRatio_Original);
    int ScaleRatio_Max=result_map["ScaleRatio_tmp"];
    int Initial_ScaleRatio=result_map["Initial_ScaleRatio"];
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    //===========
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
                return 0;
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
        if(isScaleComplete==false)
        {
            //============================== 扫描获取文件名 ===============================
            QProcess *listingProcess = nullptr;
            auto failListing = [&]() {
                if(listingProcess) { listingProcess->close(); delete listingProcess; listingProcess = nullptr; }
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [")+SourceFile_fullPath+tr("]."));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            };
            QStringList Frame_fileName_list;
            if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list)) return failListing();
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
            //===========建立存储放大后frame的文件夹===========
            if(file_isDirExist(ScaledFramesFolderPath))
            {
                file_DelDir(ScaledFramesFolderPath);
                file_mkDir(ScaledFramesFolderPath);
            }
            else
            {
                file_mkDir(ScaledFramesFolderPath);
            }
            //==========开始放大=================
            int NumOfSplitFrames = Frame_fileName_list.size();
            //读取配置讯息
            QString RealCUGAN_NCNN_Vulkan_Settings_str = RealCUGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_video_internal->value());
            QProcess *Waifu2x = new QProcess();
            listingProcess = Waifu2x;
            QString program = resolveEnginePath(Current_Path, "realcugan-ncnn-vulkan", "realcugan-ncnn-vulkan");
            bool waifu2x_qprocess_failed = false;
            int DenoiseLevel_tmp = DenoiseLevel;
            int CountFinishedRounds=0;
            //====
            for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max && Frame_fileName_list.isEmpty()==false; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
            {
                for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
                {
                    QString ErrorMSG="";
                    QString StanderMSG="";
                    //==========
                    waifu2x_qprocess_failed = false;
                    QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealCUGAN_NCNN_Vulkan_Settings_str;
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
                            QStringList progressFrames;
                            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &progressFrames)) return failListing();
                            ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+progressFrames.size());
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
                    QStringList completedFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &completedFrames)) return failListing();
                    if((NumOfSplitFrames == completedFrames.size())&&!waifu2x_qprocess_failed)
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
                DenoiseLevel_tmp = -1;
                if(ScaleRatio_Current_tmp<ScaleRatio_Max)
                {
                    QStringList SplitFolderList;
                    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &SplitFolderList)) return failListing();
                    if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) return failListing();
                    file_mkDir(ScaledFramesFolderPath);
                }
                CountFinishedRounds++;
            }
            //======================= 检查是否成功放大所有帧 ===========================
            QStringList Frame_fileName_list_scaled;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled)) return failListing();
            if(Frame_fileName_list_scaled.size()<NumOfSplitFrames)
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to scale all frames.]"));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;//如果启用stop位,则直接return
            }
            /*
            记录进度
            帧放大成功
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
        const int assemblyResult = video_images2video(video_mp4_fullpath,video_mp4_scaled_clip_fullpath,ScaledFramesFolderPath,AudioPath,CustRes_isEnabled,CustRes_height,CustRes_width,isOverScaled);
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
        处理完当前片段,时间后移,记录起始时间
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
    if (!processingVideoOutput(backendClient, SourceFile_fullPath, dimensions, DenoiseLevel, &video_mp4_scaled_fullpath)) {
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
    //=========
    return 0;
}

/*
RealCUGAN_NCNN_Vulkan
预读取引擎配置
*/
QString MainWindow::RealCUGAN_NCNN_Vulkan_PreLoad_Settings()
{
    QString RealCUGAN_NCNN_Vulkan_Settings_str = " ";
    if(ui->checkBox_OutPath_isEnabled->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID_RealCUGAN->currentText()!="auto")
        {
            RealCUGAN_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID_RealCUGAN->currentText()+" ");
        }
        //Tile Size
        RealCUGAN_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_retry->value(),10)+" ");
    }
    //TTA
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        RealCUGAN_NCNN_Vulkan_Settings_str.append("-x ");
    }
    RealCUGAN_NCNN_Vulkan_Settings_str.append("-j 1:1:1 ");
    //=======================================
    return RealCUGAN_NCNN_Vulkan_Settings_str;
}
/*
RealCUGAN_NCNN_Vulkan
读取配置生成配置QString
*/
QString MainWindow::RealCUGAN_NCNN_Vulkan_ReadSettings()
{
    QString RealCUGAN_NCNN_Vulkan_Settings_str = "";
    RealCUGAN_NCNN_Vulkan_Settings_str.append(RealCUGAN_NCNN_Vulkan_PreLoad_Settings_Str);
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        //==========多显卡==========
        QMap<QString,QString> GPUInfo = RealCUGAN_NCNN_Vulkan_MultiGPU();
        //GPU ID
        RealCUGAN_NCNN_Vulkan_Settings_str.append("-g "+GPUInfo["ID"]+" ");
        //Tile Size
        RealCUGAN_NCNN_Vulkan_Settings_str.append("-t "+GPUInfo["TileSize"]+" ");
    }
    //Model
    QString engine_folder = resolveEngineDirectory(Current_Path, "realcugan-ncnn-vulkan");
    QString model_variant = "";
    switch(ui->comboBox_ModelVariant_RealCUGAN->currentIndex())
    {
        case 0: model_variant = "models-se"; break;
        case 1: model_variant = "models-pro"; break;
        case 2: model_variant = "models-nose"; break;
    }
#ifdef PLATFORM_LINUX
    RealCUGAN_NCNN_Vulkan_Settings_str.append("-m \""+model_variant+"\" ");
#else
    RealCUGAN_NCNN_Vulkan_Settings_str.append("-m \""+engine_folder+"/"+model_variant+"\" ");
#endif
    //=======================================
    return RealCUGAN_NCNN_Vulkan_Settings_str;
}

/*
================================================================================
                    RealCUGAN NCNN Vulkan 检测可用GPU
=================================================================================
*/
void MainWindow::on_pushButton_DetectGPU_RealCUGAN_clicked()
{
    //====
    ui->pushButton_DetectGPUID_srmd->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    Available_GPUID_RealCUGAN_ncnn_vulkan.clear();
#ifdef PLATFORM_LINUX
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::RealCUGAN_ncnn_vulkan_DetectGPU));
#else
    QtConcurrent::run(this, &MainWindow::RealCUGAN_ncnn_vulkan_DetectGPU);
#endif
}

int MainWindow::RealCUGAN_ncnn_vulkan_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
#ifdef PLATFORM_LINUX
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("realcugan-ncnn-vulkan"), &Available_GPUID_RealCUGAN_ncnn_vulkan, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_RealCUGAN_ncnn_vulkan_DetectGPU_finished(); return 0; }
#else
    //===============
    QString InputPath = Current_Path + "/Compatibility_Test/Compatibility_Test.jpg";
    QString OutputPath = Current_Path + "/Compatibility_Test/res.png";
    QFile::remove(OutputPath);
    //==============
    QString engine_folder = resolveEngineDirectory(Current_Path, "realcugan-ncnn-vulkan");
    QString program = resolveEnginePath(Current_Path, "realcugan-ncnn-vulkan", "realcugan-ncnn-vulkan");
    QString model_path = engine_folder+"/models-se";
    //===========
    int GPU_ID=-1;
    //=========
    while(true)
    {
        QFile::remove(OutputPath);
        QProcess *Waifu2x = new QProcess();
        QString cmd = "\"" + program + "\"" + " -i " + "\"" + InputPath + "\"" + " -o " + "\"" + OutputPath + "\"" + " -s 2 -n -1 -t 32 -m " + "\"" + model_path + "\" -g "+QString::number(GPU_ID,10);
        StartProcessCommand(Waifu2x, cmd);
        while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
        while(!Waifu2x->waitForFinished(100)&&!QProcess_stop) {}
        if(QFile::exists(OutputPath) && (Waifu2x->readAllStandardError().toLower().contains("failed")||Waifu2x->readAllStandardOutput().toLower().contains("failed"))==false)
        {
            Available_GPUID_RealCUGAN_ncnn_vulkan.append(QString::number(GPU_ID,10));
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
    if(Available_GPUID_RealCUGAN_ncnn_vulkan.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_RealCUGAN_ncnn_vulkan_DetectGPU_finished();
    return 0;
}

int MainWindow::RealCUGAN_ncnn_vulkan_DetectGPU_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DumpProcessorList_converter->setEnabled(1);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(1);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    //====
    GPUIDs_List_MultiGPU_RealCUGAN.clear();
    ui->comboBox_GPUID_RealCUGAN->clear();
    //===
    ui->comboBox_GPUID_RealCUGAN->clear();
    ui->comboBox_GPUID_RealCUGAN->addItem("auto");
    if(!Available_GPUID_RealCUGAN_ncnn_vulkan.isEmpty())
    {
        for(int i=0; i<Available_GPUID_RealCUGAN_ncnn_vulkan.size(); i++)
        {
            ui->comboBox_GPUID_RealCUGAN->addItem(Available_GPUID_RealCUGAN_ncnn_vulkan.at(i));
            AddGPU_MultiGPU_RealCUGAN(Available_GPUID_RealCUGAN_ncnn_vulkan.at(i));
        }
    }
    //====
    ui->pushButton_DetectGPUID_srmd->setText(tr("Detect available GPU ID"));
    //====
    return 0;
}

QMap<QString,QString> MainWindow::RealCUGAN_NCNN_Vulkan_MultiGPU()
{
    QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
    const int count = GPUIDs_List_MultiGPU_RealCUGAN.size();
    if (count == 0) return {};
    if (GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU < 0
        || GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU >= count)
        GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU = 0;
    for (int checked = 0; checked < count; ++checked) {
        const auto gpu = GPUIDs_List_MultiGPU_RealCUGAN.at(GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU);
        GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU = (GPU_ID_RealCUGAN_NCNN_Vulkan_MultiGPU + 1) % count;
        if (gpu.value("isEnabled") == "true") return gpu;
    }
    return {};
}

void MainWindow::AddGPU_MultiGPU_RealCUGAN(QString GPUID)
{
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = "true";
    GPUInfo["TileSize"] = "100";
    GPUIDs_List_MultiGPU_RealCUGAN.append(GPUInfo);
    ui->comboBox_GPUID_RealCUGAN->addItem(GPUID);
    ui->comboBox_GPUID_RealCUGAN->setCurrentIndex(0);
}

void MainWindow::on_checkBox_MultiGPU_RealCUGAN_stateChanged(int)
{
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        ui->comboBox_GPUID_RealCUGAN->setEnabled(0);
        ui->spinBox_retry->setEnabled(0);
        ui->groupBox_FrameInterpolation->setEnabled(1);
    }
    else
    {
        ui->comboBox_GPUID_RealCUGAN->setEnabled(1);
        ui->spinBox_retry->setEnabled(1);
        ui->groupBox_FrameInterpolation->setEnabled(0);
    }
}

void MainWindow::on_checkBox_MultiGPU_RealCUGAN_clicked()
{
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        if(GPUIDs_List_MultiGPU_RealCUGAN.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please detect available GPU ID before enable Multi-GPU."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_OutPath_isEnabled->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_RealCUGAN.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available GPUs."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_OutPath_isEnabled->setChecked(0);
            return;
        }
    }
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_RealCUGAN_currentIndexChanged(int)
{
    if(ui->comboBox_GPUID_RealCUGAN->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealCUGAN.at(ui->comboBox_GPUID_RealCUGAN->currentIndex());
    ui->checkBox_OutPath_isEnabled->setChecked(GPUInfo["isEnabled"] == "true");
    ui->spinBox_retry->setValue(GPUInfo["TileSize"].toInt());
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_RealCUGAN_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealCUGAN.at(ui->comboBox_GPUID_RealCUGAN->currentIndex());
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        GPUInfo["isEnabled"] = "true";
    }
    else
    {
        GPUInfo["isEnabled"] = "false";
    }
    GPUIDs_List_MultiGPU_RealCUGAN.replace(ui->comboBox_GPUID_RealCUGAN->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_RealCUGAN.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_RealCUGAN.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealCUGAN.at(ui->comboBox_GPUID_RealCUGAN->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_RealCUGAN.replace(ui->comboBox_GPUID_RealCUGAN->currentIndex(),GPUInfo);
        ui->checkBox_OutPath_isEnabled->setChecked(1);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 GPUs need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_RealCUGAN_valueChanged(int)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealCUGAN.at(ui->comboBox_GPUID_RealCUGAN->currentIndex());
    GPUInfo["TileSize"] = QString::number(ui->spinBox_retry->value(),10);
    GPUIDs_List_MultiGPU_RealCUGAN.replace(ui->comboBox_GPUID_RealCUGAN->currentIndex(),GPUInfo);
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_RealCUGAN_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_RealCUGAN.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealCUGAN.at(GPU_ID);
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

void MainWindow::on_pushButton_Add_TileSize_RealCUGAN_clicked()
{
    ui->spinBox_retry->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_retry->value()));
}

void MainWindow::on_pushButton_Minus_TileSize_RealCUGAN_clicked()
{
    ui->spinBox_retry->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_retry->value()));
}

/*
计算 临时放大倍率
result_map["ScaleRatio_tmp"] = ScaleRatio_tmp;
result_map["Initial_ScaleRatio"] = Initial_ScaleRatio;
*/
QMap<QString,int> MainWindow::Calculate_ScaleRatio_RealCUGAN_NCNNVulkan(int ScaleRatio)
{
    int ScaleRatio_tmp=0;
    int Initial_ScaleRatio=0;
    //检查是否启用了"总是使用2x倍率"
    bool AlwaysUse2x = ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked();
    do
    {
        if(ScaleRatio<=1)
        {
            ScaleRatio_tmp = 2;
            Initial_ScaleRatio = 2;
            break;
        }
        //如果启用了"总是使用2x倍率"
        if(AlwaysUse2x)
        {
            Initial_ScaleRatio = 2;
            if((ScaleRatio%2)==0)
            {
                ScaleRatio_tmp = ScaleRatio;
            }
            else
            {
                ScaleRatio_tmp = ScaleRatio+1;
            }
            if((ScaleRatio_tmp&(ScaleRatio_tmp-1))!=0)
            {
                for(int i=1; true; i++)
                {
                    int pow_ =pow(2,i);
                    if(pow_>=ScaleRatio_tmp)
                    {
                        ScaleRatio_tmp=pow_;
                        break;
                    }
                }
            }
            break;
        }
        //判断是否为原生支持的倍率
        if(ScaleRatio>=2&&ScaleRatio<=4)
        {
            ScaleRatio_tmp=ScaleRatio;
            Initial_ScaleRatio=ScaleRatio;
            break;
        }
        //开始判断是否是3的幂
        if(387420489%ScaleRatio==0)
        {
            ScaleRatio_tmp = ScaleRatio;
            Initial_ScaleRatio = 3;
            break;
        }
        //判断是否是4的幂
        if((ScaleRatio%2)==0)
        {
            ScaleRatio_tmp = ScaleRatio;
        }
        else
        {
            ScaleRatio_tmp = ScaleRatio+1;
        }
        if((((ScaleRatio_tmp&(ScaleRatio_tmp-1))==0)&&(ScaleRatio_tmp&0x555555555))==true)
        {
            Initial_ScaleRatio = 4;
            break;
        }
        //判断是否是2的幂
        if((ScaleRatio_tmp&(ScaleRatio_tmp-1))==0)
        {
            Initial_ScaleRatio = 2;
            break;
        }
        //谁的幂都不是,就比谁更近
        int res_2=0;
        int res_3=0;
        int res_4=0;
        int pow_ = 0;
        for(int i=1; true; i++)
        {
            pow_ =pow(2,i);
            if(pow_>=ScaleRatio)
            {
                res_2=pow_;
                break;
            }
        }
        for(int i=1; true; i++)
        {
            pow_ =pow(3,i);
            if(pow_>=ScaleRatio)
            {
                res_3=pow_;
                break;
            }
        }
        for(int i=1; true; i++)
        {
            pow_ =pow(4,i);
            if(pow_>=ScaleRatio)
            {
                res_4=pow_;
                break;
            }
        }
        QList<int> sort_list;
        sort_list<<res_2<<res_3<<res_4;
        std::sort(sort_list.begin(),sort_list.end());
        int small_res = sort_list.at(0);
        if(small_res == res_4)
        {
            ScaleRatio_tmp=res_4;
            Initial_ScaleRatio=4;
            break;
        }
        if(small_res == res_3)
        {
            ScaleRatio_tmp=res_3;
            Initial_ScaleRatio=3;
            break;
        }
        if(small_res == res_2)
        {
            ScaleRatio_tmp=res_2;
            Initial_ScaleRatio=2;
            break;
        }
        Initial_ScaleRatio=2;
        if((ScaleRatio%2)==0)
        {
            ScaleRatio_tmp = ScaleRatio;
        }
        else
        {
            ScaleRatio_tmp = ScaleRatio+1;
        }
        if((ScaleRatio_tmp&(ScaleRatio_tmp-1))!=0)
        {
            for(int i=1; true; i++)
            {
                int pow_ =pow(2,i);
                if(pow_>=ScaleRatio_tmp)
                {
                    ScaleRatio_tmp=pow_;
                    break;
                }
            }
        }
        break;
    }
    while(false);
    QMap<QString,int> result_map;
    result_map["ScaleRatio_tmp"] = ScaleRatio_tmp;
    result_map["Initial_ScaleRatio"] = Initial_ScaleRatio;
    return result_map;
}

/*
RealCUGAN_NCNN_Vulkan
读取引擎配置
*/
QString MainWindow::RealCUGAN_NCNN_Vulkan_ReadSettings_Video_GIF(int ThreadNum)
{
    QString RealCUGAN_NCNN_Vulkan_Settings_str = " ";
    if(ui->checkBox_OutPath_isEnabled->isChecked()==false)
    {
        //==========单显卡==========
        if(ui->comboBox_GPUID_RealCUGAN->currentText()!="auto")
        {
            RealCUGAN_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID_RealCUGAN->currentText()+" ");
        }
        RealCUGAN_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_retry->value(),10)+" ");
        QString jobs_num_str = QString("%1").arg(ThreadNum);
        RealCUGAN_NCNN_Vulkan_Settings_str.append("-j "+jobs_num_str+":"+jobs_num_str+":"+jobs_num_str+" ");
    }
    else
    {
        int NumOfGPUs_Available = GPUIDs_List_MultiGPU_RealCUGAN.size();
        int NumOfGPUs_Enabled = 0;
        QString GPU_ID_cmd = "-g ";
        QString TileSize_cmd = "-t ";
        for(int i=0; i<NumOfGPUs_Available; i++)
        {
            QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealCUGAN.at(i);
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
        RealCUGAN_NCNN_Vulkan_Settings_str.append(GPU_ID_cmd+" ");
        RealCUGAN_NCNN_Vulkan_Settings_str.append(TileSize_cmd+" ");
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
        RealCUGAN_NCNN_Vulkan_Settings_str.append(QString("-j %1:").arg(LoadAndWrite_tnum)+Jobs_cmd+QString(":%1 ").arg(LoadAndWrite_tnum));
    }
    //TTA
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        RealCUGAN_NCNN_Vulkan_Settings_str.append("-x ");
    }
    //Model - select variant based on comboBox_ModelVariant_RealCUGAN
    QString engine_folder = resolveEngineDirectory(Current_Path, "realcugan-ncnn-vulkan");
    QString model_variant = "";
    switch(ui->comboBox_ModelVariant_RealCUGAN->currentIndex())
    {
        case 0: model_variant = "models-se"; break;
        case 1: model_variant = "models-pro"; break;
        case 2: model_variant = "models-nose"; break;
    }
    RealCUGAN_NCNN_Vulkan_Settings_str.append("-m \""+engine_folder+"/"+model_variant+"\" ");
    //=======================================
    return RealCUGAN_NCNN_Vulkan_Settings_str;
}
/*
放大 APNG
*/
bool MainWindow::APNG_RealCUGAN_NCNNVulkan(QString splitFramesFolder,QString scaledFramesFolder,QString sourceFileFullPath,QStringList framesFileName_qStrList,QString resultFileFullPath)
{
    CurrentFileProgressScope progressScope(this);
    QProcess *listingProcess = nullptr;
    auto failListing = [&]() {
        if(listingProcess) { listingProcess->close(); delete listingProcess; listingProcess = nullptr; }
        ReportCurrentFileStop();
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [")+sourceFileFullPath+tr("]."));
        return false;
    };
    const auto customResolution = CustRes_lookup(sourceFileFullPath);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + customResolution.error);
        ReportCurrentFileStop();
        return false;
    }
    file_DelDir(scaledFramesFolder);
    file_mkDir(scaledFramesFolder);
    //============================================================
    int ScaleRatio_Original = 2;
    if(customResolution.status == ResolutionLookup::Status::Found)
    {
        QMap<QString, QString> Res_map = customResolution.record;
        ScaleRatio_Original = CustRes_CalNewScaleRatio(sourceFileFullPath,Res_map["height"].toInt(),Res_map["width"].toInt());
    }
    else
    {
        ScaleRatio_Original = ui->doubleSpinBox_ScaleRatio_gif->value();
    }
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealCUGAN_NCNNVulkan(ScaleRatio_Original);
    int ScaleRatio_Max=result_map["ScaleRatio_tmp"];
    int Initial_ScaleRatio=result_map["Initial_ScaleRatio"];
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    int NumOfSplitFrames = framesFileName_qStrList.size();
    if(ui->checkBox_ShowInterPro->isChecked())
    {
        int NumOfRounds=0;
        for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
        {
            NumOfRounds++;
        }
        ReportCurrentFileStart(file_getBaseName(sourceFileFullPath)+"."+sourceFileFullPath.split(".").last(),NumOfSplitFrames*NumOfRounds);
    }
    QString RealCUGAN_NCNN_Vulkan_Settings_str = RealCUGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value());
    QProcess *Waifu2x = new QProcess();
    listingProcess = Waifu2x;
    QString program = resolveEnginePath(Current_Path, "realcugan-ncnn-vulkan", "realcugan-ncnn-vulkan");
    Waifu2x->setWorkingDirectory(
        resolveEngineDirectory(Current_Path, "realcugan-ncnn-vulkan"));
    bool waifu2x_qprocess_failed = false;
    int DenoiseLevel_tmp = ui->comboBox_Denoise_RealCUGAN->currentIndex();
    int CountFinishedRounds=0;
    for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max && framesFileName_qStrList.isEmpty()==false; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
    {
        for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
        {
            QString ErrorMSG="";
            QString StanderMSG="";
            waifu2x_qprocess_failed = false;
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + splitFramesFolder + "\"" + " -o " + "\"" + scaledFramesFolder + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealCUGAN_NCNN_Vulkan_Settings_str;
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
                    QStringList progressFrames;
                    if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &progressFrames)) return failListing();
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+progressFrames.size());
                }
            }
            if(waifu2x_qprocess_failed==false)
            {
                ErrorMSG.append(Waifu2x->readAllStandardError().toLower());
                StanderMSG.append(Waifu2x->readAllStandardOutput().toLower());
                if(ErrorMSG.contains("failed")||StanderMSG.contains("failed"))
                {
                    waifu2x_qprocess_failed = true;
                }
            }
            QStringList completedFrames;
            if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &completedFrames)) return failListing();
            if((NumOfSplitFrames == completedFrames.size())&&!waifu2x_qprocess_failed)
            {
                break;
            }
            else
            {
                file_DelDir(scaledFramesFolder);
                file_mkDir(scaledFramesFolder);
                if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                Delay_sec_sleep(5);
            }
        }
        DenoiseLevel_tmp = -1;
        if(ScaleRatio_Current_tmp<ScaleRatio_Max)
        {
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(scaledFramesFolder, splitFramesFolder, true)) return failListing();
            file_mkDir(scaledFramesFolder);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();
    QStringList framesFileName_qStrList_scaled;
    if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &framesFileName_qStrList_scaled)) return failListing();
    if(NumOfSplitFrames!=framesFileName_qStrList_scaled.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Failed to scale frames.]"));
        return false;
    }
    return APNG_Frames2APNG(sourceFileFullPath, scaledFramesFolder, resultFileFullPath, isOverScaled);
}

void MainWindow::on_checkBox_TTA_RealCUGAN_clicked()
{
}

void MainWindow::on_checkBox_TTA_RealCUGAN_stateChanged(int)
{
}
