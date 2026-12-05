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
    if (realcugan) options = QProcess::splitCommand(
        RealCUGAN_NCNN_Vulkan_ReadSettings_Video_GIF(ui->spinBox_ThreadNum_gif_internal->value()));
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

void MainWindow::on_checkBox_TTA_RealCUGAN_clicked()
{
}

void MainWindow::on_checkBox_TTA_RealCUGAN_stateChanged(int)
{
}
