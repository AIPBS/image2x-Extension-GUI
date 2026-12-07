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
#include "cancellable_request.h"
#include "device_control_request.h"
#include "ui_mainwindow.h"
#include "engine_identity.h"
#include "gif_engine_settings.h"
#include "gpu_selection_request.h"
#include "media_planning_request.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMutexLocker>
#include <QUuid>
#include <QHash>
#include <functional>

QJsonObject MainWindow::RealcuganStillRawChoices(int rowNum, bool reprocess)
{
    const QString source = Table_model_image->item(rowNum, 2)->text();
    const bool multiGpu = ui->checkBox_RealCUGAN_ImageMultiGPU->isChecked();
    const QString gpuIds = ui->lineEdit_RealCUGAN_ImageGPUIds->text();
    const QString tile = QString::number(ui->spinBox_TileSize_RealCUGAN->value());
    return {
        {"kind", "realcugan-still"}, {"phase", 0}, {"row", rowNum}, {"source", source},
        {"id", QStringLiteral("real-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
        {"choices", QJsonObject{
            {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
            {"always_preprocess_alpha", ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
            {"reprocess", reprocess}, {"scale", ui->doubleSpinBox_ScaleRatio_image->value()},
            {"denoise", ui->comboBox_Denoise_RealCUGAN->currentIndex()},
            {"variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
            {"always_use_2x", ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
            {"tta", ui->checkBox_TTA_RealCUGAN->isChecked()},
            {"multi_gpu", multiGpu},
            {"gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
            {"gpu_ids", gpuIds}, {"tile", tile},
            {"configured_retry_count", ui->spinBox_retry->value()},
            {"force_retry_count", ForceRetryCount},
            {"timeout_ms", 120000},
            {"aspect", int(CustRes_AspectRatioMode)},
            {"format", ui->comboBox_ImageSaveFormat->currentText()},
            {"quality", ui->spinBox_ImageQualityLevel->value()},
            {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()}
        }},
        {"devices", QJsonObject{{"realcugan", multiGpu
            ? QJsonArray{QJsonObject{{"id", gpuIds}, {"tile", tile}, {"enabled", true}}}
            : QJsonArray{}}}}, {"finish", StillImageOutcomeOptions()},
        {"resolution", QJsonObject{{"fullpath", source}}}
    };
}

QJsonObject MainWindow::RealcuganStillChoices(int rowNum, bool ReProcess_MissingAlphaChannel, QString *error)
{
    //============================= 读取设置 ================================
    int DenoiseLevel = ui->comboBox_Denoise_RealCUGAN->currentIndex();
    //========================= 拆解map得到参数 =============================
    //将状态设定到处理中
    //得到原文件路径
    QString SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    //========= 转换到 PNG =========
    QString SourceFile_fullPath_Original = SourceFile_fullPath;
    const auto resolution = CustRes_lookup(SourceFile_fullPath_Original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        *error = tr("Unable to inspect custom resolution: ") + resolution.error;
        return {};
    }
    const QJsonValue customSize = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_RealCUGAN_ImageMultiGPU->isChecked();
    const QString gpuIds = ui->lineEdit_RealCUGAN_ImageGPUIds->text();
    const QString gpuTile = QString::number(ui->spinBox_TileSize_RealCUGAN->value());
    const QString format = ui->comboBox_ImageSaveFormat->currentText();
    const QString requestId = QStringLiteral("real-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    return {
        {"type", "real_image"}, {"id", requestId}, {"engine", "realcugan-ncnn-vulkan"},
        {"original", SourceFile_fullPath_Original}, {"outcome", StillImageOutcomeOptions()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", customSize},
        {"denoise", DenoiseLevel}, {"variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
        {"always_use_2x", ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
        {"tta", ui->checkBox_TTA_RealCUGAN->isChecked()}, {"multi_gpu", multiGpu},
        {"gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
        {"gpu_ids", multiGpu ? QJsonValue(gpuIds) : QJsonValue()},
        {"devices", multiGpu ? QJsonArray{QJsonObject{
            {"id", gpuIds}, {"tile", gpuTile},
            {"enabled", true}}} : QJsonArray()},
        {"tile", gpuTile}, {"timeout_ms", 120000},
        {"configured_retry_count", ui->spinBox_retry->value()},
        {"force_retry_count", ForceRetryCount},
        {"aspect", int(CustRes_AspectRatioMode)}, {"format", format}, {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel}
    };
}

int MainWindow::RealCUGAN_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    const QString SourceFile_fullPath_Original = Table_model_image->item(rowNum, 2)->text();
    QString error;
    const QJsonObject request = RealcuganStillChoices(rowNum, ReProcess_MissingAlphaChannel, &error);
    if (request.isEmpty()) { Image_ProcessingFailed(rowNum, error); return 0; }
    const QString requestId = request.value("id").toString();
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647, {});
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != requestId || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("real_image_result") || !data.value("succeeded").toBool()) {
        QString diagnostic = data.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = data.value("message").toString();
        if (data.value("code").toString() == QStringLiteral("distinct_gpu_ids")) {
            Image_ProcessingFailed(rowNum, tr("Enter distinct numeric Real-CUGAN GPU IDs."));
            return 0;
        }
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture: ") + diagnostic);
        return 0;
    }
    if (data.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
    DisplayStillImageOutcome(rowNum, data);
    return 0;
}

/*

  =============================================================================================
  =============================================================================================
  ============================= RealCUGAN_NCNN_Vulkan_GIF =======================================
  =============================================================================================
  =============================================================================================

*/

QJsonObject MainWindow::GifChoices(int rowNum, int engineIndex, QString *deviceSource, QString *error)
{
    const QString source = Table_model_gif->item(rowNum, 2)->text();
    if (!backendClient)
    {
        *error = tr("Unable to read GIF or access the Rust backend: ") + source;
        return {};
    }
    const double requestedScale = ui->doubleSpinBox_ScaleRatio_gif->value();
    const auto customResolution = CustRes_lookup(source);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        *error = tr("Unable to inspect custom resolution: ") + customResolution.error;
        return {};
    }
    const bool custom = customResolution.status == ResolutionLookup::Status::Found;
    QJsonObject settings = GifEngineSettings::read(ui, engineIndex,
        EngineIdentity::resolve(backendClient, QStringLiteral("gif"), engineIndex));
    const int variant = ui->comboBox_ModelVariant_RealCUGAN->currentIndex();
    const QJsonObject gifPlan = MediaPlanning::gifPlan(backendClient, {
        {"engine", settings.value("engine")}, {"model", settings.value("model")},
        {"variant", variant}, {"denoise", ui->spinBox_DenoiseLevel_gif->value()},
        {"realcugan_denoise", ui->comboBox_Denoise_RealCUGAN->currentIndex()},
        {"gpu_on_demand", settings.value("gpu_on_demand").toBool()},
        {"aspect_mode", static_cast<int>(CustRes_AspectRatioMode)}});
    if (gifPlan.isEmpty())
    {
        *error = tr("Invalid GIF engine settings.");
        return {};
    }
    const QString engine = gifPlan.value("engine").toString();
    QStringList options;
    if (gifPlan.value("realcugan").toBool()) {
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
            *error = tr("Invalid GIF engine settings.");
            return {};
        }
        const QJsonArray composed = plan.value("options").toArray();
        for (const QJsonValue &option : composed) options.append(option.toString());
    }
    if (gifPlan.value("converter_devices_required").toBool()) {
        QJsonArray devices;
        {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
            devices = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
        }
        const QJsonObject control = DeviceControl::converter(backendClient, devices);
        if (control.isEmpty() || control.value("notice").toString() != QStringLiteral("none")) {
            *error = control.value("notice").toString() == QStringLiteral("no_device")
                ? tr("No Converter processor is enabled.")
                : tr("Invalid Converter processor settings.");
            return {};
        }
        QJsonArray rows;
        for (const QJsonValue &value : control.value("devices").toArray()) {
            const QJsonObject device = value.toObject();
            rows.append(QJsonObject{{"id", device.value("id")},
                {"tile", device.value("tile").toString().toInt()}});
        }
        settings.insert("devices", rows);
        settings.insert("gpu_on_demand", false);
    }
    const bool gpuOnDemand = gifPlan.value("gpu_on_demand").toBool();
    // The core names the device list this engine draws from; this owner only
    // says which of its own widgets holds the list with that name.
    using DeviceSource = std::function<QJsonArray()>;
    const QHash<QString, DeviceSource> deviceSources{
        {QStringLiteral("waifu2x"), [this] {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
            return GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan); }},
        {QStringLiteral("converter"), [this] {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
            return GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter); }},
        {QStringLiteral("anime4k"), [this] {
            return Anime4kDevices::platforms(backendClient, ui->lineEdit_GPUs_Anime4k->text()); }},
        {QStringLiteral("srmd"), [this] {
            QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
            return GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan); }},
        {QStringLiteral("realsr"), [this] {
            QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
            return GpuSelection::devices(GPUIDs_List_MultiGPU_RealsrNcnnVulkan); }},
        {QStringLiteral("realesrgan"), [this] {
            QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
            return GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN); }},
        {QStringLiteral("realcugan"), [this] {
            QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
            return GpuSelection::devices(GPUIDs_List_MultiGPU_RealCUGAN); }},
    };
    const QString sourceName = gifPlan.value("device_source").toString();
    QJsonArray gpuDevices;
    if (gpuOnDemand) {
        if (const DeviceSource source = deviceSources.value(sourceName))
            gpuDevices = source();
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
        {QStringLiteral("aspect"), gifPlan.value("aspect")},
        {QStringLiteral("always_use_2x"), ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
        {QStringLiteral("denoise"), gifPlan.value("denoise")},
        {QStringLiteral("model"), gifPlan.value("model")},
        {QStringLiteral("options"), QJsonArray::fromStringList(options)},
        {QStringLiteral("disable_resize"), ui->checkBox_DisableResize_gif->isChecked()},
        {QStringLiteral("optimize"), ui->checkBox_OptGIF->isChecked()},
        {QStringLiteral("requested_retry"), ui->spinBox_retry->value()},
        {QStringLiteral("forced_retry"), ForceRetryCount},
        {QStringLiteral("gpu_on_demand"), gpuOnDemand},
        {QStringLiteral("gpu_devices"), gpuDevices},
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
    if (gifPlan.value("include_engine_settings").toBool())
        request.insert(QStringLiteral("engine_settings"), settings);
    *deviceSource = sourceName;
    return request;
}

int MainWindow::RealCUGAN_NCNN_Vulkan_GIF(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    const QString source = Table_model_gif->item(rowNum, 2)->text();
    QString deviceSource;
    QString error;
    const QJsonObject request = GifChoices(rowNum, ui->comboBox_Engine_GIF->currentIndex(), &deviceSource, &error);
    if (request.isEmpty()) {
        emit Send_TextBrowser_NewMessage(error);
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    const QString id = request.value("id").toString();
    const int timeoutMs = 3600000;
    bool cancelled = false, cancellationAccepted = false;
    const bool showProgress = ui->checkBox_ShowInterPro->isChecked();
    int displayedPass = -1;
    const QJsonObject response = CancellableRequest::run(
        backendClient, request, timeoutMs + 5000, id,
        [this] { return waifu2x_STOP || QProcess_stop; }, &cancelled, &cancellationAccepted,
        [this, &id, source, showProgress, &displayedPass] {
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
    const QString status = data.value("status").toString();
    const QString output = data.value("output_path").toString();
    const QJsonValue classification = data.value("classification");
    const QJsonObject result = classification.toObject();
    const bool validFields = data.value("status").isString()
        && (status == "Finished" || status == "Finished, original file deleted")
        && data.value("output_path").isString() && !output.isEmpty();
    const bool classifiedSuccess = classification.isUndefined() ? validFields && QFileInfo(output).isFile()
        : validFields && classification.isObject() && result.value("success").isBool()
            && result.value("success").toBool() && result.value("status").isString()
            && result.value("status").toString() == status;
    if (!response.value("ok").toBool() || response.value("event").toString() != "gif_result"
        || !classifiedSuccess || cancellationAccepted)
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

void MainWindow::on_checkBox_TTA_RealCUGAN_clicked()
{
}

void MainWindow::on_checkBox_TTA_RealCUGAN_stateChanged(int)
{
}
