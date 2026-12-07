#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "cancellable_request.h"
#include "device_control_request.h"
#include "engine_identity.h"
#include "gif_engine_settings.h"
#include "gpu_selection_request.h"
#include "media_planning_request.h"
#include <QJsonArray>
#include <QUuid>

QJsonObject MainWindow::AnimationRawChoices(int rowNum, bool isApng, bool isFromImageList, int engineIndex)
{
    const QString source = isFromImageList ? Table_model_image->item(rowNum, 2)->text()
                                           : Table_model_gif->item(rowNum, 2)->text();
    QJsonObject devices;
    {
        QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
        devices.insert("waifu2x", GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan));
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
        devices.insert("converter", GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter));
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
        devices.insert("srmd", GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan));
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
        devices.insert("realsr", GpuSelection::devices(GPUIDs_List_MultiGPU_RealsrNcnnVulkan));
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
        devices.insert("realesrgan", GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN));
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
        devices.insert("realcugan", GpuSelection::devices(GPUIDs_List_MultiGPU_RealCUGAN));
    }
    const double scale = ui->doubleSpinBox_ScaleRatio_gif->value();
    return {
        {"kind", isApng ? "apng" : "gif"}, {"phase", isFromImageList ? 0 : 1},
        {"row", rowNum}, {"source", source},
        {"id", QStringLiteral("%1-%2").arg(isApng ? "apng" : "gif",
            QUuid::createUuid().toString(QUuid::WithoutBraces))},
        {"choices", QJsonObject{
            {"engine_index", engineIndex},
            {"widgets", GifEngineSettings::captureWidgets(ui, engineIndex)},
            {"device_controls", CaffeSettings::capture(ui)},
            {"scale", scale}, {"scale_label", QString("%1").arg(scale)},
            {"denoise", ui->spinBox_DenoiseLevel_gif->value()},
            {"realcugan_denoise", ui->comboBox_Denoise_RealCUGAN->currentIndex()},
            {"realcugan_variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
            {"realcugan_gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
            {"realcugan_tile", QString::number(ui->spinBox_retry->value())},
            {"output_path_enabled", ui->checkBox_OutPath_isEnabled->isChecked()},
            {"always_use_2x", ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
            {"threads", ui->spinBox_ThreadNum_gif_internal->value()},
            {"aspect_mode", int(CustRes_AspectRatioMode)},
            {"disable_resize", ui->checkBox_DisableResize_gif->isChecked()},
            {"optimize", ui->checkBox_OptGIF->isChecked()},
            {"requested_retry", ui->spinBox_retry->value()}, {"forced_retry", ForceRetryCount},
            {"show_progress", ui->checkBox_ShowInterPro->isChecked()}, {"timeout_ms", 3600000}
        }},
        {"devices", devices}, {"finish", StillImageOutcomeOptions()},
        {"resolution", QJsonObject{{"fullpath", source}}}
    };
}

QJsonObject MainWindow::ApngChoices(int rowNum, bool isFromImageList, int engineIndex, QString *error)
{
    const QString source = isFromImageList ? Table_model_image->item(rowNum, 2)->text()
                                           : Table_model_gif->item(rowNum, 2)->text();
    if (!backendClient) {
        *error = tr("Unable to inspect APNG or custom resolution: ") + source;
        return {};
    }
    const EngineIdentity::Record identity =
        EngineIdentity::resolve(backendClient, QStringLiteral("gif"), engineIndex);
    QJsonObject settings = GifEngineSettings::read(ui, engineIndex, identity);
    const QJsonObject animationPlan{
        {"engine", settings.value("engine")}, {"model", settings.value("model")},
        {"variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
        {"denoise", ui->spinBox_DenoiseLevel_gif->value()},
        {"realcugan_denoise", ui->comboBox_Denoise_RealCUGAN->currentIndex()},
        {"gpu_on_demand", settings.value("gpu_on_demand").toBool()},
        {"aspect_mode", static_cast<int>(CustRes_AspectRatioMode)}};
    const QJsonObject gifPlan = MediaPlanning::gifPlan(backendClient, animationPlan);
    if (gifPlan.isEmpty()) {
        *error = tr("The selected APNG engine is unavailable on Linux.");
        return {};
    }
    const QString engine = gifPlan.value("engine").toString();
    const QString deviceSource = gifPlan.value("device_source").toString();
    const bool realcugan = gifPlan.value("realcugan").toBool();
    const auto resolution = CustRes_lookup(source);
    if (resolution.status == ResolutionLookup::Status::Error) {
        *error = tr("Unable to inspect APNG or custom resolution: ") + source;
        return {};
    }
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const double requested = ui->doubleSpinBox_ScaleRatio_gif->value();
    if (gifPlan.value("converter_devices_required").toBool()) {
        QJsonArray rows;
        {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
            rows = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
        }
        // The core owns the converter row rules and their notice codes.
        const QJsonObject control = DeviceControl::converter(backendClient, rows);
        if (control.isEmpty() || control.value("notice").toString() != QStringLiteral("none")) {
            *error = control.value("notice").toString() == QStringLiteral("no_device")
                ? tr("No Converter processor is enabled.")
                : tr("Invalid Converter processor settings.");
            return {};
        }
        QJsonArray devices;
        for (const QJsonValue &value : control.value("devices").toArray()) {
            const QJsonObject device = value.toObject();
            devices.append(QJsonObject{{"id", device.value("id")},
                {"tile", device.value("tile").toString().toInt()}});
        }
        settings.insert("devices", devices);
        settings.insert("gpu_on_demand", false);
    }
    const bool gpuOnDemand = gifPlan.value("gpu_on_demand").toBool();
    QJsonArray gpuDevices;
    if (gpuOnDemand) {
        if (deviceSource == "waifu2x") {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
            gpuDevices = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan);
        } else if (deviceSource == "converter") {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
            gpuDevices = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
        } else if (deviceSource == "anime4k") {
            gpuDevices = Anime4kDevices::platforms(backendClient, ui->lineEdit_GPUs_Anime4k->text());
        } else if (deviceSource == "srmd") {
            QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
            gpuDevices = GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
        } else if (deviceSource == "realsr") {
            QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
            gpuDevices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealsrNcnnVulkan);
        } else if (deviceSource == "realesrgan") {
            QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
            gpuDevices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN);
        } else if (deviceSource == "realcugan") {
            QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
            gpuDevices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealCUGAN);
        }
    }
    QJsonObject realcuganOptions;
    if (realcugan) {
        QJsonArray devices;
        {
            QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
            devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealCUGAN);
        }
        realcuganOptions = {
            {"multi_gpu", gpuOnDemand},
            {"gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
            {"tile", QString::number(ui->spinBox_retry->value())},
            {"threads", ui->spinBox_ThreadNum_gif_internal->value()},
            {"tta", gpuOnDemand},
            {"variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
            {"devices", devices}};
    }
    const QString id = QStringLiteral("apng-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    const QJsonObject finishPolicy{
        {"delete_original", ui->checkBox_DelOriginal->isChecked()},
        {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
        {"trash_original", QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
        {"trash_replaced", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
        {"output_directory", ui->checkBox_OutPath_isEnabled->isChecked() ? QJsonValue(OutPutFolder_main) : QJsonValue()},
        {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
        {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()},
        {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}};
    QJsonObject request{
        {"type", "process_apng"}, {"id", id}, {"input_path", source},
        {"requested_scale", requested}, {"scale_label", QString("%1").arg(requested)},
        {"naming_denoise", ui->spinBox_DenoiseLevel_gif->value()},
        {"custom_width", custom ? QJsonValue(resolution.record.value("width").toInt()) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(resolution.record.value("height").toInt()) : QJsonValue()},
        {"engine", engine}, {"always_use_2x", settings.value("always_use_2x")},
        {"denoise", ui->spinBox_DenoiseLevel_gif->value()},
        {"model", settings.value("model")}, {"animation_plan", animationPlan},
        {"disable_resize", false}, {"optimize", false},
        {"requested_retry", ui->spinBox_retry->value()}, {"forced_retry", ForceRetryCount},
        {"timeout_ms", timeout}, {"gpu_on_demand", gpuOnDemand}, {"gpu_devices", gpuDevices},
        {"finish", finishPolicy}};
    if (gifPlan.value("include_engine_settings").toBool())
        request.insert(QStringLiteral("engine_settings"), settings);
    else
        request.insert(QStringLiteral("realcugan_options"), realcuganOptions);
    return request;
}

void MainWindow::APNG_Main(int rowNum, bool isFromImageList)
{
    CurrentFileProgressScope progressScope(this);
    const QString source = isFromImageList ? Table_model_image->item(rowNum, 2)->text()
                                           : Table_model_gif->item(rowNum, 2)->text();
    const auto status = [this, rowNum, isFromImageList](const QString &value) {
        if (isFromImageList) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, value);
        else emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, value);
    };
    status("Processing");
    const auto fail = [this, &status](const QString &message, bool interrupted = false) {
        if (!message.isEmpty()) emit Send_TextBrowser_NewMessage(message);
        status(interrupted ? "Interrupted" : "Failed");
        emit Send_progressbar_Add();
    };
    QString error;
    const QJsonObject request = ApngChoices(rowNum, isFromImageList,
        ui->comboBox_Engine_GIF->currentIndex(), &error);
    if (request.isEmpty()) { fail(error); return; }
    const QString id = request.value("id").toString();
    const int timeout = 3600000;
    const bool showProgress = ui->checkBox_ShowInterPro->isChecked();
    const QJsonObject finishPolicy = request.value("finish").toObject();
    if (isFromImageList) {
        QMutexLocker lock(&animationRetryMutex);
        animationRetryJob = id;
    }
    bool cancellationAccepted = false;
    bool stopObserved = false;
    int displayedPass = -1;
    const QJsonObject response = CancellableRequest::run(backendClient, request, timeout + 5000, id,
        [this] { return waifu2x_STOP || QProcess_stop; }, &stopObserved, &cancellationAccepted,
        [this, id, source, showProgress, &displayedPass] {
            if (waifu2x_STOP || QProcess_stop) return;
            if (!showProgress || waifu2x_STOP || QProcess_stop) return;
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "apng_progress"}, {"id", "apng-progress"}, {"target_id", id}}, 1000);
            const QJsonObject data = poll.value("data").toObject();
            const int pass = data.value("pass").toInt(-1);
            const int total = data.value("total").toInt(-1);
            const int completed = data.value("completed").toInt(-1);
            if (!poll.value("ok").toBool() || poll.value("event").toString() != "apng_progress"
                || !data.value("active").toBool() || pass < 0 || total <= 0
                || completed < 0 || completed > total) return;
            if (pass != displayedPass) {
                if (displayedPass < 0) ReportCurrentFileStart(QFileInfo(source).fileName(), total);
                displayedPass = pass;
            }
            ReportCurrentFileSet(completed);
        });
    if (isFromImageList) {
        QMutexLocker lock(&animationRetryMutex);
        if (animationRetryJob == id) animationRetryJob.clear();
    }
    if (displayedPass >= 0) ReportCurrentFileStop();
    const QJsonObject outcome = response.value("data").toObject();
    const QJsonValue classification = outcome.value("classification");
    const QJsonObject result = classification.toObject();
    const QString finalStatus = outcome.value("status").toString();
    const QString output = outcome.value("output_path").toString();
    const QString expectedStatus = finishPolicy.value("delete_original").toBool()
        || finishPolicy.value("replace_original").toBool()
        ? QStringLiteral("Finished, original file deleted") : QStringLiteral("Finished");
    const bool validFields = outcome.value("status").isString()
        && finalStatus == expectedStatus && outcome.value("output_path").isString()
        && !output.isEmpty();
    const bool classifiedSuccess = classification.isUndefined() ? validFields && QFileInfo(output).isFile()
        : validFields && classification.isObject() && result.value("success").isBool()
            && result.value("success").toBool() && result.value("status").isString()
            && result.value("status").toString() == finalStatus;
    if (!response.value("ok").toBool() || response.value("event").toString() != "apng_result"
        || cancellationAccepted || !classifiedSuccess) {
        QString message = outcome.value("message").toString(tr("APNG processing failed."));
        if (message == QStringLiteral("no enabled Real-CUGAN GPU"))
            message = tr("No Real-CUGAN GPU is enabled.");
        fail(message, cancellationAccepted);
        return;
    }
    if (!outcome.value("message").toString().isEmpty())
        emit Send_TextBrowser_NewMessage(outcome.value("message").toString() + " [" + source + "]");
    status(finalStatus);
    emit Send_progressbar_Add();
}
