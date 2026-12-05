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
#include "image_request.h"
#endif
#include "ui_mainwindow.h"
#include "processing_names.h"

int MainWindow::RealESRGAN_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
#ifdef PLATFORM_LINUX
    const QString original = Table_model_image->item(rowNum, 2)->text();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    const auto resolution = CustRes_lookup(original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + resolution.error);
        return 0;
    }
    const bool hasCustom = resolution.status == ResolutionLookup::Status::Found;
    const QJsonValue custom = hasCustom
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_TTA_RealESRGAN->isChecked();
    const QString id = QStringLiteral("realesrgan-image-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject job{
        {"type", "realesrgan_full_job"}, {"id", id}, {"original", original},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", custom},
        {"denoise", ui->spinBox_DenoiseLevel_image->value()},
        {"style_index", ui->comboBox_ImageStyle_RealESRGAN->currentIndex()},
        {"anime_model_index", ui->comboBox_Model_2D_RealESRGAN->currentIndex()},
        {"photo_model_index", ui->comboBox_Model_3D_RealESRGAN->currentIndex()},
        {"tta", multiGpu}, {"gpu", ui->comboBox_GPUID_RealESRGAN->currentText()},
        {"tile", ui->spinBox_TileSize_RealESRGAN->value()},
        {"configured_retry_count", ui->spinBox_retry->value()}, {"force_retry_count", ForceRetryCount},
        {"timeout_ms", 120000},
        {"aspect", Image_AspectMode()}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"reprocessing", ReProcess_MissingAlphaChannel},
        {"scale_text", QString("%1").arg(ui->doubleSpinBox_ScaleRatio_image->value())},
        {"custom_label", hasCustom ? QJsonValue(QJsonArray{
            resolution.record.value("width"), resolution.record.value("height")}) : QJsonValue(QJsonValue::Null)}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(job, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QJsonArray>()](const QString &jobId) mutable {
            if (!multiGpu) return;
            const QString pollId = QStringLiteral("realesrgan-poll-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "waifu_gpu_poll"}, {"id", pollId}, {"job_id", jobId}}, 1000);
            if (poll.value("id").toString() != pollId || !poll.value("ok").toBool()
                || poll.value("event").toString() != QStringLiteral("waifu_gpu_poll")) return;
            const QJsonObject data = poll.value("data").toObject();
            if (!data.value("count").isDouble() || data.value("count").toDouble() != 1) return;
            const QJsonValue generationValue = data.value("generation");
            const double number = generationValue.toDouble(-1);
            if (!generationValue.isDouble() || number < 0 || number > 9007199254740991.0) return;
            const qint64 generation = qint64(number);
            if (double(generation) != number) return;
            if (!allocations.contains(generation)) {
                // The mutex also protects animated workers' cursor. It is held
                // only for this bounded selection request, never for an engine.
                QMutexLocker locker(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
                QJsonArray devices;
                for (const auto &device : GPUIDs_List_MultiGPU_RealESRGAN) {
                    devices.append(QJsonObject{{"id", device.value("ID")},
                        {"tile", device.value("TileSize")},
                        {"enabled", device.value("isEnabled") == QStringLiteral("true")}});
                }
                const QString selectId = QStringLiteral("realesrgan-select-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
                const QJsonObject response = backendClient->runRequestBlocking({
                    {"type", "realesrgan_gpu_selection"}, {"id", selectId},
                    {"gpus", devices}, {"cursor", GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU}
                }, 1000);
                const QJsonObject selected = response.value("data").toObject();
                const QJsonValue next = selected.value("next_cursor");
                const QJsonValue tile = selected.value("tile");
                if (response.value("id").toString() == selectId && response.value("ok").toBool()
                    && response.value("event").toString() == QStringLiteral("realesrgan_gpu_selection")
                    && !selected.value("gpu").toString().isEmpty() && tile.isDouble()
                    && next.isDouble() && next.toInt(-1) >= 0 && next.toInt(-1) < devices.size()) {
                    allocations.insert(generation, QJsonArray{QJsonObject{
                        {"gpu", selected.value("gpu")}, {"tile", tile}}});
                    GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU = next.toInt();
                }
            }
            if (!allocations.contains(generation)) {
                backendClient->cancelFramesBlocking(jobId);
                return;
            }
            backendClient->runRequestBlocking({
                {"type", "waifu_gpu_reply"}, {"id", QStringLiteral("realesrgan-gpu-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
                {"job_id", jobId}, {"generation", number}, {"devices", allocations.value(generation)}}, 1000);
        });
    const QJsonObject result = response.value("data").toObject();
    const QString output = result.value("output_path").toString();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("realesrgan_still_result") || output.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to process the image: ") + result.value("message").toString());
        return 0;
    }
    if (result.value("retried_alpha").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
    const QString stagingDiagnostic = result.value("diagnostic").toString();
    if (!stagingDiagnostic.isEmpty())
        emit Send_TextBrowser_NewMessage(stagingDiagnostic);
    FinishStillImageOutcome(rowNum, original, output);
    return 0;
#else
    //============================= 读取设置 ================================
    int DenoiseLevel = ui->spinBox_DenoiseLevel_image->value();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
#ifndef PLATFORM_LINUX
    const QStringList animeModels{
        QStringLiteral("realesr-animevideov3-x2"),
        QStringLiteral("realesr-animevideov3-x3"),
        QStringLiteral("realesr-animevideov3-x4"),
        QStringLiteral("realesrgan-x4plus-anime"),
        QStringLiteral("RealESRGANv2-animevideo-xsx2"),
        QStringLiteral("RealESRGANv2-animevideo-xsx4")};
    const QStringList photoModels{
        QStringLiteral("realesrgan-x4plus"),
        QStringLiteral("realesr-general-x4v3"),
        QStringLiteral("realesr-general-wdn-x4v3")};
    const bool animeStyle = ui->comboBox_ImageStyle_RealESRGAN->currentIndex() == 0;
    const QStringList selectedModels = animeStyle ? animeModels : photoModels;
    const int selectedModelIndex = animeStyle
        ? ui->comboBox_Model_2D_RealESRGAN->currentIndex()
        : ui->comboBox_Model_3D_RealESRGAN->currentIndex();
    const QString modelRecord = selectedModelIndex >= 0
        && selectedModelIndex < selectedModels.size()
        ? selectedModels.at(selectedModelIndex)
        : QString();
#else
    const bool animeStyle = ui->comboBox_ImageStyle_RealESRGAN->currentIndex() == 0;
    const int selectedModelIndex = animeStyle
        ? ui->comboBox_Model_2D_RealESRGAN->currentIndex()
        : ui->comboBox_Model_3D_RealESRGAN->currentIndex();
    QString modelRecord;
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
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    QString OutPut_Path = file_path + "/" + file_name + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_"+QString::number(DenoiseLevel, 10)+"n_"+file_ext+".png";
    //============================== 放大 =======================================
    int ScaleRatio_tmp = 0;
    QList<BackendImageStage> stages;
    QString planningError;
#ifdef PLATFORM_LINUX
    QJsonObject request{
        {"type", "plan_realesrgan_image"}, {"id", "realesrgan-image-plan"},
        {"input_path", SourceFile_fullPath}, {"directory", file_path},
        {"base_name", file_name}, {"extension", file_ext}, {"scale", ScaleRatio},
        {"denoise", DenoiseLevel}, {"anime", animeStyle}, {"model_index", selectedModelIndex},
        {"tta", ui->checkBox_TTA_RealESRGAN->isChecked()},
        {"gpu_on_demand", ui->checkBox_TTA_RealESRGAN->isChecked()},
        {"tile", ui->spinBox_TileSize_RealESRGAN->value()}
    };
    const QString gpu = ui->comboBox_GPUID_RealESRGAN->currentText();
    if (gpu != QStringLiteral("auto")) request.insert("gpu", gpu);
    const QJsonObject response = backendClient->runRequestBlocking(request, 5000);
    const QJsonObject data = response.value("data").toObject();
    if (planningError.isEmpty() && (!response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("realesrgan_image_plan")))
        planningError = data.value("message").toString(QStringLiteral("Unable to plan Real-ESRGAN image."));
    if (planningError.isEmpty())
    {
        modelRecord = data.value("model").toString();
        ScaleRatio_tmp = data.value("scale").toInt();
        const QJsonValue stageValues = data.value("stages");
        if (!stageValues.isArray()) planningError = QStringLiteral("Invalid Real-ESRGAN image plan.");
        for (const QJsonValue &value : stageValues.toArray())
        {
            const QJsonObject stage = value.toObject();
            const QString input = stage.value("input_path").toString();
            const QString output = stage.value("output_path").toString();
            const QJsonValue argumentsValue = stage.value("args");
            QStringList arguments;
            bool valid = !input.isEmpty() && !output.isEmpty() && argumentsValue.isArray();
            for (const QJsonValue &argument : argumentsValue.toArray()) {
                if (!argument.isString()) valid = false;
                arguments.append(argument.toString());
            }
            if (!valid) {
                planningError = QStringLiteral("Invalid Real-ESRGAN image plan.");
                break;
            }
            stages.append(BackendImageStage{input, output, arguments});
        }
        if (modelRecord.isEmpty() || ScaleRatio_tmp < 2 || stages.isEmpty())
            planningError = QStringLiteral("Invalid Real-ESRGAN image plan.");
    }
#else
    QString program = backendClient->runtimeExecutable(
        QStringLiteral("realesrgan-ncnn-vulkan"));
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealESRGAN_NCNNVulkan(ScaleRatio);
    ScaleRatio_tmp=result_map["ScaleRatio_tmp"];
    int Initial_ScaleRatio=result_map["Initial_ScaleRatio"];
    QString inputPath = SourceFile_fullPath;
    for(int i=Initial_ScaleRatio; i<=ScaleRatio_tmp; i*=Initial_ScaleRatio)
    {
        const QString outputPath = file_path + "/" + file_name + "_waifu2x_"
            + QString::number(i, 10) + "x_" + QString::number(DenoiseLevel, 10)
            + "n_" + file_ext + ".png";
        const QString cmd = "\"" + program + "\" -i \"" + inputPath
            + "\" -o \"" + outputPath + "\" -s "
            + QString::number(Initial_ScaleRatio, 10) + " "
            + RealESRGAN_NCNN_Vulkan_ReadSettings();
        const QStringList commandParts = QProcess::splitCommand(cmd);
        stages.append(BackendImageStage{inputPath, outputPath, commandParts.mid(1)});
        inputPath = outputPath;
    }
#endif
#ifdef PLATFORM_LINUX
    const QString scaleLabel = customResolution.status == ResolutionLookup::Status::Found
        ? customResolution.record.value("width") + "x" + customResolution.record.value("height")
        : QString("%1x").arg(ui->doubleSpinBox_ScaleRatio_image->value());
    QJsonObject finishRequest{
        {"original_path", SourceFile_fullPath_Original}, {"prepared_path", SourceFile_fullPath},
        {"output_path", stages.isEmpty() ? QString() : stages.last().outputPath},
        {"scale", ScaleRatio}, {"actual_scale", ScaleRatio_tmp}, {"aspect", Image_AspectMode()},
        {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"reprocessing", ReProcess_MissingAlphaChannel}, {"scale_label", scaleLabel},
        {"denoise", DenoiseLevel}
    };
    if (CustRes_isEnabled) {
        finishRequest.insert("custom_width", CustRes_width);
        finishRequest.insert("custom_height", CustRes_height);
    }
    QJsonObject jobResponse;
    if (planningError.isEmpty()) {
        const QString jobId = QStringLiteral("realesrgan-still-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const int retryCount = ui->spinBox_retry->value() + ForceRetryCount - 1;
        const QJsonObject job{{"type", "realesrgan_still_job"}, {"id", jobId},
            {"plan", request}, {"finish", finishRequest},
            {"model", modelRecord}, {"retry_count", retryCount}, {"timeout_ms", 120000},
            {"preprocess_enabled", ui->checkBox_PreProcessImage->isChecked()}};
        const qint64 maxWait = qMin<qint64>(2000000000,
            7200000LL + 240000LL * qMax(1, int(stages.size())) * (qint64(qMax(0, retryCount)) + 1));
        auto future = std::async(std::launch::async, [this, job, maxWait] {
            return backendClient->runRequestBlocking(job, int(maxWait));
        });
        bool cancelled = false;
        bool stopObserved = false;
        QMap<qint64, QJsonArray> allocatedDevices;
        while (future.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready) {
            if (waifu2x_STOP || QProcess_stop) {
                stopObserved = true;
                if (!cancelled) cancelled = backendClient->cancelFramesBlocking(jobId);
                continue;
            }
            if (!ui->checkBox_TTA_RealESRGAN->isChecked()) continue;
            const QString pollId = QStringLiteral("realesrgan-poll-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "waifu_gpu_poll"}, {"id", pollId}, {"job_id", jobId}
            }, 1000);
            if (poll.value("id").toString() != pollId || !poll.value("ok").toBool()
                || poll.value("event").toString() != QStringLiteral("waifu_gpu_poll")) continue;
            const QJsonObject pollData = poll.value("data").toObject();
            const QJsonValue countValue = pollData.value("count");
            const int count = countValue.toInt(-1);
            if (!countValue.isDouble() || count != 1
                || countValue.toDouble() != count || count < 1) continue;
            const QJsonValue generationValue = pollData.value("generation");
            const double number = generationValue.toDouble(-1);
            if (!generationValue.isDouble() || number < 0 || number > 9007199254740991.0) continue;
            const qint64 generation = qint64(number);
            if (double(generation) != number) continue;
            if (!allocatedDevices.contains(generation)) {
                // Allocate against the same cursor used by animated jobs, without
                // holding the lock while either engine process runs.
                QMutexLocker locker(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
                const int size = GPUIDs_List_MultiGPU_RealESRGAN.size();
                int cursor = size ? qMax(0, GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU) % size : 0;
                QJsonArray devices;
                for (int pass = 0; pass < count && size; ++pass) {
                    int searched = 0;
                    while (searched < size && GPUIDs_List_MultiGPU_RealESRGAN.at(cursor).value("isEnabled") != "true") {
                        cursor = (cursor + 1) % size;
                        ++searched;
                    }
                    if (searched == size) break;
                    const auto selected = GPUIDs_List_MultiGPU_RealESRGAN.at(cursor);
                    bool validTile = false;
                    const uint tile = selected.value("TileSize").toUInt(&validTile);
                    if (!validTile || selected.value("ID").isEmpty()) break;
                    devices.append(QJsonObject{{"gpu", selected.value("ID")}, {"tile", double(tile)}});
                    cursor = (cursor + 1) % size;
                }
                if (devices.size() == count) {
                    allocatedDevices.insert(generation, devices);
                    GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU = cursor;
                }
            }
            if (!allocatedDevices.contains(generation)) {
                backendClient->cancelFramesBlocking(jobId);
                continue;
            }
            backendClient->runRequestBlocking({
                {"type", "waifu_gpu_reply"},
                {"id", QStringLiteral("realesrgan-gpu-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
                {"job_id", jobId}, {"generation", number}, {"devices", allocatedDevices.value(generation)}
            }, 1000);
        }
        jobResponse = future.get();
        if (stopObserved && jobResponse.value("ok").toBool())
            planningError = cancelled
                ? QStringLiteral("Cancellation was accepted but the image job reported success.")
                : QStringLiteral("Image cancellation was not confirmed; output was retained.");
    }
    const QJsonObject jobData = jobResponse.value("data").toObject();
    if (!planningError.isEmpty() || !jobResponse.value("ok").toBool()
        || jobResponse.value("event").toString() != QStringLiteral("realesrgan_still_result")
        || jobData.value("output_path").toString().isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to process the image: ")
            + (planningError.isEmpty() ? jobData.value("message").toString() : planningError));
        return 0;
    }
    OutPutPath_Final = jobData.value("output_path").toString();
    if (jobData.value("retried_alpha").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
#else
    BackendProcessResult result;
    if (planningError.isEmpty())
        result = backendClient->runImageStagesBlocking(
            QStringLiteral("realesrgan-ncnn-vulkan"), modelRecord, stages, 120000,
            ui->spinBox_retry->value() + ForceRetryCount - 1);
    else
        result.diagnostic = planningError;
    QString OutputPath_tmp = stages.isEmpty() ? QString() : stages.last().outputPath;
    if (!result.succeeded() || !QFile::exists(OutputPath_tmp))
    {
        qWarning().noquote() << "[image2x] realesrgan-ncnn-vulkan failed:"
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
        QString OutPut_Path_CustRes = file_path + "/" + file_name + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height, 10)+"_"+QString::number(DenoiseLevel, 10)+"n_"+file_ext+".png";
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
            return RealESRGAN_NCNN_Vulkan_Image(rowNum,true);
        }
    }
#endif
    //============================= 删除原文件 &  & 更新table status ============================
    if(SourceFile_fullPath_Original!=SourceFile_fullPath)
    {
#ifndef PLATFORM_LINUX
        QFile::remove(SourceFile_fullPath);
#endif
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
  ============================= RealESRGAN_NCNN_Vulkan_GIF =======================================
  =============================================================================================
  =============================================================================================

*/

int MainWindow::RealESRGAN_NCNN_Vulkan_GIF(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_gif->value();
    int DenoiseLevel = ui->spinBox_DenoiseLevel_gif->value();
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
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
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
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealESRGAN_NCNNVulkan(ScaleRatio_Original);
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
    QString RealESRGAN_NCNN_Vulkan_Settings_str = RealESRGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value());
    QProcess *Waifu2x = new QProcess();
    QString program = resolveEnginePath(Current_Path, "realesrgan-ncnn-vulkan", "realesrgan-ncnn-vulkan");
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
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealESRGAN_NCNN_Vulkan_Settings_str;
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
                    QStringList listedFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &listedFrames))
                    {
                        Waifu2x->close();
                        delete Waifu2x;
                        ReportCurrentFileStop();
                        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                        emit Send_progressbar_Add();
                        return 0;
                    }
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+listedFrames.size());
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
            QStringList listedFrames;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &listedFrames))
            {
                Waifu2x->close();
                delete Waifu2x;
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
            if((NumOfSplitFrames == listedFrames.size())&&!waifu2x_qprocess_failed)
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
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) {
                ReportCurrentFileStop();
                emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
            file_mkDir(ScaledFramesFolderPath);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList Frame_fileName_list_scaled;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled))
    {
        Waifu2x->close();
        delete Waifu2x;
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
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
}

/*

  =============================================================================================
  =============================================================================================
  ============================= RealESRGAN_NCNN_Vulkan_Video =======================================
  =============================================================================================
  =============================================================================================


*/

int MainWindow::RealESRGAN_NCNN_Vulkan_Video(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    int DenoiseLevel = ui->spinBox_DenoiseLevel_video->value();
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
        if(EngineName_old=="realesrgan-ncnn-vulkan")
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
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realesrgan-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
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
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realesrgan-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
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
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realesrgan-ncnn-vulkan",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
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
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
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
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealESRGAN_NCNNVulkan(ScaleRatio_Original);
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
    QStringList listedFrames;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &listedFrames))
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    int NumOfSplitFrames = Frame_fileName_list.size()+listedFrames.size();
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
    QString RealESRGAN_NCNN_Vulkan_Settings_str = RealESRGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_video_internal->value());
    QProcess *Waifu2x = new QProcess();
    QString program = resolveEnginePath(Current_Path, "realesrgan-ncnn-vulkan", "realesrgan-ncnn-vulkan");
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
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealESRGAN_NCNN_Vulkan_Settings_str;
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
                    QStringList listedFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &listedFrames))
                    {
                        Waifu2x->close();
                        delete Waifu2x;
                        ReportCurrentFileStop();
                        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                        emit Send_progressbar_Add();
                        return 0;
                    }
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+listedFrames.size());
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
            QStringList listedFrames;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &listedFrames))
            {
                Waifu2x->close();
                delete Waifu2x;
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
            if((NumOfSplitFrames == listedFrames.size())&&!waifu2x_qprocess_failed)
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
            if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &SplitFolderList))
            {
                Waifu2x->close();
                delete Waifu2x;
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) {
                ReportCurrentFileStop();
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
            file_mkDir(ScaledFramesFolderPath);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //================ 扫描放大后的帧文件数量,判断是否放大成功 =======================
    QStringList Frame_fileName_list_scaled;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled))
    {
        Waifu2x->close();
        delete Waifu2x;
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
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
调用RealESRGAN-NCNN-Vulkan处理视频
读取设置,拆分,创建放大子线程,组装视频
*/
int MainWindow::RealESRGAN_NCNN_Vulkan_Video_BySegment(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    int DenoiseLevel = ui->spinBox_DenoiseLevel_video->value();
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
        if(EngineName_old=="realesrgan-ncnn-vulkan")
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
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realesrgan-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),0);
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
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realesrgan-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),0);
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
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,DenoiseLevel,CustRes_isEnabled,CustRes_height,CustRes_width,"realesrgan-ncnn-vulkan",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),0);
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
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealESRGAN_NCNNVulkan(ScaleRatio_Original);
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
            QStringList Frame_fileName_list;
            if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list))
            {
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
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
            QString RealESRGAN_NCNN_Vulkan_Settings_str = RealESRGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_video_internal->value());
            QProcess *Waifu2x = new QProcess();
            QString program = resolveEnginePath(Current_Path, "realesrgan-ncnn-vulkan", "realesrgan-ncnn-vulkan");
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
                    QString cmd = "\"" + program + "\"" + " -i " + "\"" + SplitFramesFolderPath + "\"" + " -o " + "\"" + ScaledFramesFolderPath + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealESRGAN_NCNN_Vulkan_Settings_str;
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
                            QStringList listedFrames;
                            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &listedFrames))
                            {
                                Waifu2x->close();
                                delete Waifu2x;
                                ReportCurrentFileStop();
                                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                                emit Send_progressbar_Add();
                                return 0;
                            }
                            ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+listedFrames.size());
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
                    QStringList listedFrames;
                    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &listedFrames))
                    {
                        Waifu2x->close();
                        delete Waifu2x;
                        ReportCurrentFileStop();
                        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                        emit Send_progressbar_Add();
                        return 0;
                    }
                    if((NumOfSplitFrames == listedFrames.size())&&!waifu2x_qprocess_failed)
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
                    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &SplitFolderList))
                    {
                        Waifu2x->close();
                        delete Waifu2x;
                        ReportCurrentFileStop();
                        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                        emit Send_progressbar_Add();
                        return 0;
                    }
                    if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(ScaledFramesFolderPath, SplitFramesFolderPath, true)) {
                        ReportCurrentFileStop();
                        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                        emit Send_progressbar_Add();
                        return 0;
                    }
                    file_mkDir(ScaledFramesFolderPath);
                }
                CountFinishedRounds++;
            }
            //======================= 检查是否成功放大所有帧 ===========================
            QStringList Frame_fileName_list_scaled;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled))
            {
                Waifu2x->close();
                delete Waifu2x;
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + SourceFile_fullPath + "].");
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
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
RealESRGAN_NCNN_Vulkan
预读取引擎配置
*/
QString MainWindow::RealESRGAN_NCNN_Vulkan_PreLoad_Settings()
{
    QString RealESRGAN_NCNN_Vulkan_Settings_str = " ";
    if(ui->checkBox_TTA_RealESRGAN->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID_RealESRGAN->currentText()!="auto")
        {
            RealESRGAN_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID_RealESRGAN->currentText()+" ");
        }
        //Tile Size
        RealESRGAN_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_TileSize_RealESRGAN->value(),10)+" ");
    }
    //TTA
    if(ui->checkBox_TTA_RealESRGAN->isChecked())
    {
        RealESRGAN_NCNN_Vulkan_Settings_str.append("-x ");
    }
    //Model - depends on image style, select from 2D or 3D combobox
    //Model is NOT cached in PreLoad because it depends on per-image style
    RealESRGAN_NCNN_Vulkan_Settings_str.append("-j 1:1:1 ");
    //=======================================
    return RealESRGAN_NCNN_Vulkan_Settings_str;
}
/*
RealESRGAN_NCNN_Vulkan
读取配置生成配置QString
*/
QString MainWindow::RealESRGAN_NCNN_Vulkan_ReadSettings()
{
    QString RealESRGAN_NCNN_Vulkan_Settings_str = "";
    RealESRGAN_NCNN_Vulkan_Settings_str.append(RealESRGAN_NCNN_Vulkan_PreLoad_Settings_Str);
    if(ui->checkBox_TTA_RealESRGAN->isChecked())
    {
        //==========多显卡==========
        QMap<QString,QString> GPUInfo = RealESRGAN_NCNN_Vulkan_MultiGPU();
        //GPU ID
        RealESRGAN_NCNN_Vulkan_Settings_str.append("-g "+GPUInfo["ID"]+" ");
        //Tile Size
        RealESRGAN_NCNN_Vulkan_Settings_str.append("-t "+GPUInfo["TileSize"]+" ");
    }
    //Model - select based on image style
    QString model_path = "";
    QString model_name = "";
    QString engine_folder = resolveEngineDirectory(Current_Path, "realesrgan-ncnn-vulkan");
    if(ui->comboBox_ImageStyle_RealESRGAN->currentIndex()==0)
    {
        //2D Anime models
        switch(ui->comboBox_Model_2D_RealESRGAN->currentIndex())
        {
            case 0: model_name = "realesr-animevideov3-x2"; break;
            case 1: model_name = "realesr-animevideov3-x3"; break;
            case 2: model_name = "realesr-animevideov3-x4"; break;
            case 3: model_name = "realesrgan-x4plus-anime"; break;
            case 4: model_name = "RealESRGANv2-animevideo-xsx2"; break;
            case 5: model_name = "RealESRGANv2-animevideo-xsx4"; break;
        }
    }
    else
    {
        //3D Photo models
        switch(ui->comboBox_Model_3D_RealESRGAN->currentIndex())
        {
            case 0: model_name = "realesrgan-x4plus"; break;
            case 1: model_name = "realesr-general-x4v3"; break;
            case 2: model_name = "realesr-general-wdn-x4v3"; break;
        }
    }
    #ifdef PLATFORM_LINUX
    model_path = "models";
    #else
    model_path = engine_folder + "/models";
    #endif
    RealESRGAN_NCNN_Vulkan_Settings_str.append("-m \""+model_path+"\" ");
    RealESRGAN_NCNN_Vulkan_Settings_str.append("-n \""+model_name+"\" ");
    //=======================================
    return RealESRGAN_NCNN_Vulkan_Settings_str;
}

/*
================================================================================
                    RealESRGAN NCNN Vulkan 检测可用GPU
=================================================================================
*/
/*
点击检测gpu按键时:
*/
void MainWindow::on_pushButton_DetectGPU_RealESRGAN_clicked()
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
    Available_GPUID_RealESRGAN_ncnn_vulkan.clear();
#ifdef PLATFORM_LINUX
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU));
#else
    QtConcurrent::run(this, &MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU);
#endif
}
/*
检测可用GPU ID中:
*/
int MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
#ifdef PLATFORM_LINUX
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("realesrgan-ncnn-vulkan"), &Available_GPUID_RealESRGAN_ncnn_vulkan, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_RealESRGAN_ncnn_vulkan_DetectGPU_finished(); return 0; }
#else
    //===============
    QString InputPath = Current_Path + "/Compatibility_Test/Compatibility_Test.jpg";
    QString OutputPath = Current_Path + "/Compatibility_Test/res.png";
    QFile::remove(OutputPath);
    //==============
    QString engine_folder = resolveEngineDirectory(Current_Path, "realesrgan-ncnn-vulkan");
    QString program = resolveEnginePath(Current_Path, "realesrgan-ncnn-vulkan", "realesrgan-ncnn-vulkan");
    QString model_path = engine_folder+"/models/realesrgan-x4plus";
    //===========
    int GPU_ID=-1;
    //=========
    while(true)
    {
        QFile::remove(OutputPath);
        QProcess *Waifu2x = new QProcess();
        QString cmd = "\"" + program + "\"" + " -i " + "\"" + InputPath + "\"" + " -o " + "\"" + OutputPath + "\"" + " -s 4 -n -1 -t 32 -m " + "\"" + model_path + "\" -g "+QString::number(GPU_ID,10);
        StartProcessCommand(Waifu2x, cmd);
        while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
        while(!Waifu2x->waitForFinished(100)&&!QProcess_stop) {}
        if(QFile::exists(OutputPath) && (Waifu2x->readAllStandardError().toLower().contains("failed")||Waifu2x->readAllStandardOutput().toLower().contains("failed"))==false)
        {
            Available_GPUID_RealESRGAN_ncnn_vulkan.append(QString::number(GPU_ID,10));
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
    if(Available_GPUID_RealESRGAN_ncnn_vulkan.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_RealESRGAN_ncnn_vulkan_DetectGPU_finished();
    return 0;
}
/*
检测完成,向可用gpu列表和多显卡列表内填充数据:
*/
int MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DumpProcessorList_converter->setEnabled(1);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(1);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    //====
    GPUIDs_List_MultiGPU_RealESRGAN.clear();
    ui->comboBox_GPUID_RealESRGAN->clear();
    //===
    ui->comboBox_GPUID_RealESRGAN->clear();
    ui->comboBox_GPUID_RealESRGAN->addItem("auto");
    if(!Available_GPUID_RealESRGAN_ncnn_vulkan.isEmpty())
    {
        for(int i=0; i<Available_GPUID_RealESRGAN_ncnn_vulkan.size(); i++)
        {
            ui->comboBox_GPUID_RealESRGAN->addItem(Available_GPUID_RealESRGAN_ncnn_vulkan.at(i));
            AddGPU_MultiGPU_RealESRGAN(Available_GPUID_RealESRGAN_ncnn_vulkan.at(i));
        }
    }
    //====
    ui->pushButton_DetectGPUID_srmd->setText(tr("Detect available GPU ID"));
    //====
    return 0;
}
/*
RealESRGAN_NCNN_Vulkan_MultiGPU
向RealESRGAN_NCNN_Vulkan_ReadSettings()提交显卡信息.
通过 轮流提交显卡信息+多线程 一起实现多显卡
*/
QMap<QString,QString> MainWindow::RealESRGAN_NCNN_Vulkan_MultiGPU()
{
    MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan.lock();
    //====
    int MAX_GPU_ID_RealESRGAN = GPUIDs_List_MultiGPU_RealESRGAN.size()-1;
    if(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_RealESRGAN)
    {
        GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU=0;
    }
    //======
    QMap<QString,QString> GPUInfo;
    do
    {
        GPUInfo = GPUIDs_List_MultiGPU_RealESRGAN.at(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU);
        if(GPUInfo["isEnabled"] != "true")
        {
            GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU++;
            if(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_RealESRGAN)
            {
                GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU=0;
            }
        }
        else
        {
            break;
        }
    }
    while(true);
    //======
    GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU++;
    if(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_RealESRGAN)
    {
        GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU=0;
    }
    //======
    MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan.unlock();
    return GPUInfo;
}
/*
向多显卡的显卡信息列表中添加显卡信息
*/
void MainWindow::AddGPU_MultiGPU_RealESRGAN(QString GPUID)
{
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = "true";
    GPUInfo["TileSize"] = "100";
    GPUIDs_List_MultiGPU_RealESRGAN.append(GPUInfo);
    ui->comboBox_GPUID_RealESRGAN->addItem(GPUID);
    ui->comboBox_GPUID_RealESRGAN->setCurrentIndex(0);
}

void MainWindow::on_checkBox_MultiGPU_RealESRGAN_stateChanged(int)
{
    if(ui->checkBox_TTA_RealESRGAN->isChecked())
    {
        ui->comboBox_GPUID_RealESRGAN->setEnabled(0);
    }
    else
    {
        ui->comboBox_GPUID_RealESRGAN->setEnabled(1);
    }
}

void MainWindow::on_checkBox_MultiGPU_RealESRGAN_clicked()
{
    if(ui->checkBox_TTA_RealESRGAN->isChecked())
    {
        if(GPUIDs_List_MultiGPU_RealESRGAN.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please detect available GPU ID before enable Multi-GPU."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_TTA_RealESRGAN->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_RealESRGAN.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available GPUs."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_TTA_RealESRGAN->setChecked(0);
            return;
        }
    }
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_RealESRGAN_currentIndexChanged(int)
{
    if(ui->comboBox_GPUID_RealESRGAN->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_RealESRGAN_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
    if(GPUInfo["isEnabled"] == "true")
    {
        GPUInfo["isEnabled"] = "false";
    }
    else
    {
        GPUInfo["isEnabled"] = "true";
    }
    GPUIDs_List_MultiGPU_RealESRGAN.replace(ui->comboBox_GPUID_RealESRGAN->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_RealESRGAN.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_RealESRGAN.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_RealESRGAN.replace(ui->comboBox_GPUID_RealESRGAN->currentIndex(),GPUInfo);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 GPUs need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_RealESRGAN_valueChanged(int arg1)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
    GPUInfo["TileSize"] = QString::number(arg1,10);
    GPUIDs_List_MultiGPU_RealESRGAN.replace(ui->comboBox_GPUID_RealESRGAN->currentIndex(),GPUInfo);
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_RealESRGAN_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_RealESRGAN.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealESRGAN.at(GPU_ID);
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
RealESRGAN 块大小调整按钮
*/
void MainWindow::on_pushButton_Add_TileSize_RealESRGAN_clicked()
{
    ui->spinBox_TileSize_RealESRGAN->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealESRGAN->value()));
}

void MainWindow::on_pushButton_Minus_TileSize_RealESRGAN_clicked()
{
    ui->spinBox_TileSize_RealESRGAN->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealESRGAN->value()));
}

/*
计算 临时放大倍率
result_map["ScaleRatio_tmp"] = ScaleRatio_tmp;
result_map["Initial_ScaleRatio"] = Initial_ScaleRatio;
*/
QMap<QString,int> MainWindow::Calculate_ScaleRatio_RealESRGAN_NCNNVulkan(int ScaleRatio)
{
    int ScaleRatio_tmp=0;
    int Initial_ScaleRatio=0;
    do
    {
        //判断是否为1
        if(ScaleRatio<=1)
        {
            ScaleRatio_tmp = 2;
            Initial_ScaleRatio = 2;
            break;
        }
        //判断是否为原生支持的倍率
        if(ScaleRatio>=2&&ScaleRatio<=4)
        {
            ScaleRatio_tmp=ScaleRatio;
            Initial_ScaleRatio=ScaleRatio;
            break;
        }
        //若不是原生支持,则判断是否为2,3,4中某个数的幂
        //开始判断是否是3的幂
        if(387420489%ScaleRatio==0)
        {
            ScaleRatio_tmp = ScaleRatio;
            Initial_ScaleRatio = 3;
            break;
        }
        //开始判断是否是2和4的幂,先转换为偶数
        if((ScaleRatio%2)==0)
        {
            ScaleRatio_tmp = ScaleRatio;
        }
        else
        {
            ScaleRatio_tmp = ScaleRatio+1;
        }
        //判断是否是4的幂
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
        //当倍率为非原生时
        Initial_ScaleRatio=2;
        //如果设定的scaleRatio不是偶数,则+1,并输出到tmp
        if((ScaleRatio%2)==0)
        {
            ScaleRatio_tmp = ScaleRatio;
        }
        else
        {
            ScaleRatio_tmp = ScaleRatio+1;
        }
        //判断是否为2的幂数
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
RealESRGAN_NCNN_Vulkan
读取引擎配置
*/
QString MainWindow::RealESRGAN_NCNN_Vulkan_ReadSettings_Video_GIF(int ThreadNum)
{
    QString RealESRGAN_NCNN_Vulkan_Settings_str = " ";
    if(ui->checkBox_TTA_RealESRGAN->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID_RealESRGAN->currentText()!="auto")
        {
            RealESRGAN_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID_RealESRGAN->currentText()+" ");
        }
        //Tile Size
        RealESRGAN_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_TileSize_RealESRGAN->value(),10)+" ");
        //线程数量
        QString jobs_num_str = QString("%1").arg(ThreadNum);
        RealESRGAN_NCNN_Vulkan_Settings_str.append("-j "+jobs_num_str+":"+jobs_num_str+":"+jobs_num_str+" ");
    }
    else
    {
        //==============多显卡================
        int NumOfGPUs_Available = GPUIDs_List_MultiGPU_RealESRGAN.size();//获取显卡总数
        int NumOfGPUs_Enabled = 0;
        QString GPU_ID_cmd = "-g ";
        QString TileSize_cmd = "-t ";
        for(int i=0; i<NumOfGPUs_Available; i++)
        {
            QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealESRGAN.at(i);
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
        RealESRGAN_NCNN_Vulkan_Settings_str.append(GPU_ID_cmd+" ");
        RealESRGAN_NCNN_Vulkan_Settings_str.append(TileSize_cmd+" ");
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
        RealESRGAN_NCNN_Vulkan_Settings_str.append(QString("-j %1:").arg(LoadAndWrite_tnum)+Jobs_cmd+QString(":%1 ").arg(LoadAndWrite_tnum));
    }
    //TTA
    if(ui->checkBox_TTA_RealESRGAN->isChecked())
    {
        RealESRGAN_NCNN_Vulkan_Settings_str.append("-x ");
    }
    //Model
    QString engine_folder = resolveEngineDirectory(Current_Path, "realesrgan-ncnn-vulkan");
    QString model_path = "";
    if(ui->comboBox_ImageStyle->currentIndex()==0)
    {
        //2D Anime models
        switch(ui->comboBox_Model_2D_RealESRGAN->currentIndex())
        {
            case 0: model_path = engine_folder + "/models/Anime-HQ-W4xEX"; break;
            case 1: model_path = engine_folder + "/models/AnimeVideo-MiniV1.8-W2xEX"; break;
            case 2: model_path = engine_folder + "/models/realesr-animevideov3-x2"; break;
            case 3: model_path = engine_folder + "/models/realesr-animevideov3-x3"; break;
            case 4: model_path = engine_folder + "/models/realesr-animevideov3-x4"; break;
            case 5: model_path = engine_folder + "/models/realesrgan-x4plus-anime"; break;
            case 6: model_path = engine_folder + "/models/RealESRGANv2-animevideo-xsx2"; break;
            case 7: model_path = engine_folder + "/models/RealESRGANv2-animevideo-xsx4"; break;
        }
    }
    else
    {
        //3D Photo models
        switch(ui->comboBox_Model_3D_RealESRGAN->currentIndex())
        {
            case 0: model_path = engine_folder + "/models/Omni-TurboV1.5-W2xEX"; break;
            case 1: model_path = engine_folder + "/models/Omni-MiniV2-W2xEX"; break;
            case 2: model_path = engine_folder + "/models/Omni-Smallv2-W2xEX"; break;
            case 3: model_path = engine_folder + "/models/Photo-HQ-W4xEX"; break;
            case 4: model_path = engine_folder + "/models/Photo-Small-W2xEX"; break;
            case 5: model_path = engine_folder + "/models/Universal-FastV2-W2xEX"; break;
            case 6: model_path = engine_folder + "/models/Photo-Conservative-x4"; break;
            case 7: model_path = engine_folder + "/models/realesrgan-x4plus"; break;
            case 8: model_path = engine_folder + "/models/realesr-general-x4v3"; break;
            case 9: model_path = engine_folder + "/models/realesr-general-wdn-x4v3"; break;
        }
    }
    RealESRGAN_NCNN_Vulkan_Settings_str.append("-m \""+model_path+"\" ");
    //=======================================
    return RealESRGAN_NCNN_Vulkan_Settings_str;
}
/*
放大 APNG
*/
bool MainWindow::APNG_RealESRGAN_NCNNVulkan(QString splitFramesFolder,QString scaledFramesFolder,QString sourceFileFullPath,QStringList framesFileName_qStrList,QString resultFileFullPath)
{
    CurrentFileProgressScope progressScope(this);
    const auto customResolution = CustRes_lookup(sourceFileFullPath);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + customResolution.error);
        ReportCurrentFileStop();
        return false;
    }
    //生成文件夹
    file_DelDir(scaledFramesFolder);
    file_mkDir(scaledFramesFolder);
    //============================================================
    //开始放大
    //读取放大倍数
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
    QMap<QString,int> result_map = Calculate_ScaleRatio_RealESRGAN_NCNNVulkan(ScaleRatio_Original);
    int ScaleRatio_Max=result_map["ScaleRatio_tmp"];
    int Initial_ScaleRatio=result_map["Initial_ScaleRatio"];
    bool isOverScaled = (ScaleRatio_Max!=ScaleRatio_Original);
    //初始化进度讯息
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
    //读取配置讯息
    QString RealESRGAN_NCNN_Vulkan_Settings_str = RealESRGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value());
    QProcess *Waifu2x = new QProcess();
    QString program = resolveEnginePath(Current_Path, "realesrgan-ncnn-vulkan", "realesrgan-ncnn-vulkan");
    bool waifu2x_qprocess_failed = false;
    int DenoiseLevel_tmp = ui->spinBox_DenoiseLevel_gif->value();
    int CountFinishedRounds=0;
    //====
    for(int ScaleRatio_Current_tmp=Initial_ScaleRatio; ScaleRatio_Current_tmp<=ScaleRatio_Max && framesFileName_qStrList.isEmpty()==false; ScaleRatio_Current_tmp*=Initial_ScaleRatio)
    {
        for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
        {
            QString ErrorMSG="";
            QString StanderMSG="";
            //==========
            waifu2x_qprocess_failed = false;
            QString cmd = "\"" + program + "\"" + " -i " + "\"" + splitFramesFolder + "\"" + " -o " + "\"" + scaledFramesFolder + "\"" + " -s " + QString("%1").arg(Initial_ScaleRatio) + " -n " + QString::number(DenoiseLevel_tmp, 10) + RealESRGAN_NCNN_Vulkan_Settings_str;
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
                    QStringList listedFrames;
                    if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &listedFrames))
                    {
                        Waifu2x->close();
                        delete Waifu2x;
                        ReportCurrentFileStop();
                        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + sourceFileFullPath + "].");
                        return false;
                    }
                    ReportCurrentFileSet((NumOfSplitFrames*CountFinishedRounds)+listedFrames.size());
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
            QStringList listedFrames;
            if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &listedFrames))
            {
                Waifu2x->close();
                delete Waifu2x;
                ReportCurrentFileStop();
                emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + sourceFileFullPath + "].");
                return false;
            }
            if((NumOfSplitFrames == listedFrames.size())&&!waifu2x_qprocess_failed)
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
        DenoiseLevel_tmp = -1;
        if(ScaleRatio_Current_tmp<ScaleRatio_Max)
        {
            if (!file_MoveFiles_Folder_NcnnVulkanFolderProcess(scaledFramesFolder, splitFramesFolder, true)) {
                ReportCurrentFileStop();
                return false;
            }
            file_mkDir(scaledFramesFolder);
        }
        CountFinishedRounds++;
    }
    ReportCurrentFileStop();//停止当前文件进度条
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList framesFileName_qStrList_scaled;
    if(!file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &framesFileName_qStrList_scaled))
    {
        Waifu2x->close();
        delete Waifu2x;
        emit Send_TextBrowser_NewMessage(tr("Unable to list frames while processing [") + sourceFileFullPath + "].");
        return false;
    }
    if(NumOfSplitFrames!=framesFileName_qStrList_scaled.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Failed to scale frames.]"));
        return false;
    }
    //============================================================
    //组装apng
    return APNG_Frames2APNG(sourceFileFullPath, scaledFramesFolder, resultFileFullPath, isOverScaled);
}

void MainWindow::on_checkBox_TTA_RealESRGAN_clicked()
{
}

void MainWindow::on_checkBox_TTA_RealESRGAN_stateChanged(int)
{
}
