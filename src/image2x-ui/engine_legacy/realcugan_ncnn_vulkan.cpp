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
#include "../ipc/gpu_detection_request.h"
#include "cancellable_request.h"
#include "ui_mainwindow.h"
#include "engine_identity.h"
#include "gif_engine_settings.h"
#include "gpu_selection_request.h"
#include "media_planning_request.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMutexLocker>
#include <QUuid>
#include <QTemporaryDir>

int MainWindow::RealCUGAN_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    //============================= 读取设置 ================================
    int DenoiseLevel = ui->comboBox_Denoise_RealCUGAN->currentIndex();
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
        {"gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
        {"gpu_ids", multiGpu ? QJsonValue(ui->lineEdit_RealCUGAN_ImageGPUIds->text()) : QJsonValue()},
        {"tile", QString::number(ui->spinBox_TileSize_RealCUGAN->value())}, {"timeout_ms", 120000},
        {"configured_retry_count", ui->spinBox_retry->value()},
        {"force_retry_count", ForceRetryCount},
        {"aspect", Image_AspectMode()}, {"format", format}, {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel},
        {"source_has_alpha", sourceAlpha}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QPair<QString, QString>>()](const QString &jobId) mutable {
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
                const QJsonValue devicesValue = data.value("devices");
                const QJsonValue tileValue = data.value("tile");
                if (!devicesValue.isArray() || !tileValue.isString() || devicesValue.toArray().isEmpty()) return;
                QJsonArray devices;
                for (const QJsonValue &device : devicesValue.toArray()) {
                    if (!device.isString() || device.toString().isEmpty()) return;
                    devices.append(QJsonObject{{"id", device.toString()}, {"tile", tileValue.toString()},
                                               {"enabled", true}});
                }
                QString gpu, tile, selectionError;
                if (!GpuSelection::next(backendClient, QStringLiteral("realcugan-ncnn-vulkan"), devices,
                                        &gpu, &tile, &selectionError)) return;
                allocations.insert(key, qMakePair(gpu, tile));
            }
            const auto selected = allocations.value(key);
            backendClient->runRequestBlocking({
                {"type", "srmd_gpu_supply"}, {"id", "real-gpu-supply"}, {"target_id", jobId},
                {"stage", stage}, {"generation", generation}, {"gpu", selected.first},
                {"tile", selected.second}}, 1000);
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
    FinishStillImageOutcome(rowNum, SourceFile_fullPath_Original, OutPutPath_Final);
    return 0;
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
    const int engineIndex = ui->comboBox_Engine_GIF->currentIndex();
    QJsonObject settings = GifEngineSettings::read(ui, engineIndex,
        EngineIdentity::resolve(backendClient, QStringLiteral("gif"), engineIndex));
    const QString engine = settings.value("engine").toString();
    const bool realcugan = engineIndex == 8;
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
    if (realcugan) {
        QJsonArray devices;
        {
            QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
            devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealCUGAN);
        }
        QString diagnostic;
        const QJsonObject plan = MediaPlanning::realcuganOptions(backendClient, {
            {"multi_gpu", ui->checkBox_OutPath_isEnabled->isChecked()},
            {"gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
            {"tile", QString::number(ui->spinBox_retry->value())},
            {"threads", ui->spinBox_ThreadNum_gif_internal->value()},
            {"tta", ui->checkBox_OutPath_isEnabled->isChecked()},
            {"variant", variant}, {"devices", devices}}, &diagnostic);
        if (plan.isEmpty()) {
            emit Send_TextBrowser_NewMessage(tr("Invalid GIF engine settings."));
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
        const QJsonArray composed = plan.value("options").toArray();
        for (const QJsonValue &option : composed) options.append(option.toString());
    }
    if (engineIndex == 1 && settings.value("gpu_on_demand").toBool()) {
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
    const QString aspect = CustRes_AspectRatioMode == Qt::IgnoreAspectRatio ? QStringLiteral("exact")
        : CustRes_AspectRatioMode == Qt::KeepAspectRatio ? QStringLiteral("fit")
        : QStringLiteral("expand");
    QString retryDiagnostic;
    const QJsonObject retry = MediaPlanning::retryCount(backendClient,
        ui->spinBox_retry->value(), ForceRetryCount, &retryDiagnostic);
    if (retry.isEmpty()) {
        emit Send_TextBrowser_NewMessage(tr("Invalid GIF engine settings."));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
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
        {QStringLiteral("retry_count"), retry.value("retry_count")},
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
    QMap<qint64, QPair<QString, QString>> allocations;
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
                QJsonArray devices;
                if (engine == "waifu2x-ncnn-vulkan") {
                    QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan);
                } else if (engine == "waifu2x-converter") {
                    QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
                } else if (engine == "anime4k") {
                    devices = GpuSelection::anime4kDevices(ui->lineEdit_GPUs_Anime4k->text());
                } else if (engine == "srmd-ncnn-vulkan") {
                    QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
                } else if (engine == "realsr-ncnn-vulkan") {
                    QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealsrNcnnVulkan);
                } else if (engine == "realesrgan-ncnn-vulkan") {
                    QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN);
                } else if (engine == "realcugan-ncnn-vulkan") {
                    QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealCUGAN);
                }
                QString gpu, tile, selectionError;
                if (!GpuSelection::next(backendClient, engine, devices, &gpu, &tile, &selectionError)
                    || gpu.isEmpty() || tile.isEmpty()) {
                    emit Send_TextBrowser_NewMessage(tr("No enabled GPU is available for the selected GIF engine."));
                    backendClient->cancelFramesBlocking(id);
                    return;
                }
                allocations.insert(key, qMakePair(gpu, tile));
            }
            const auto selected = allocations.value(key);
            if (waifu2x_STOP || QProcess_stop) return;
            backendClient->runRequestBlocking({
                {"type", "srmd_gpu_supply"}, {"id", "gif-gpu-supply"}, {"target_id", id},
                {"stage", stage}, {"generation", generation}, {"gpu", selected.first},
                {"tile", selected.second}}, 1000);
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
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::RealCUGAN_ncnn_vulkan_DetectGPU));
}

int MainWindow::RealCUGAN_ncnn_vulkan_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("realcugan-ncnn-vulkan"), &Available_GPUID_RealCUGAN_ncnn_vulkan, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_RealCUGAN_ncnn_vulkan_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_RealCUGAN_ncnn_vulkan.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_RealCUGAN_ncnn_vulkan_DetectGPU_finished();
    return 0;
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

void MainWindow::on_checkBox_TTA_RealCUGAN_clicked()
{
}

void MainWindow::on_checkBox_TTA_RealCUGAN_stateChanged(int)
{
}
