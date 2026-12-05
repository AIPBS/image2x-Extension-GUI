#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "cancellable_request.h"
#include "device_control_request.h"
#include "engine_identity.h"
#include "gif_engine_settings.h"
#include "gpu_selection_request.h"
#include "media_planning_request.h"
#include <QDebug>
#include <QJsonArray>
#include <QUuid>

namespace {
// The core answers every animation flow action; this only carries the request.
QJsonObject animationFlow(BackendClient *backend, QJsonObject request)
{
    request.insert(QStringLiteral("type"), QStringLiteral("animation_flow"));
    request.insert(QStringLiteral("id"),
        QStringLiteral("animation-flow-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    const QJsonObject response = backend->runRequestBlocking(
        request, backend->requestDeadline(QStringLiteral("animation_flow")));
    if (!response.value(QStringLiteral("ok")).toBool())
        qWarning().noquote() << "Animation workflow:"
            << response.value(QStringLiteral("data")).toObject()
                   .value(QStringLiteral("message")).toString();
    return response;
}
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
    if (!backendClient) {
        fail(tr("Unable to inspect APNG or custom resolution: ") + source);
        return;
    }
    const int engineIndex = ui->comboBox_Engine_GIF->currentIndex();
    const EngineIdentity::Record identity =
        EngineIdentity::resolve(backendClient, QStringLiteral("gif"), engineIndex);
    QJsonObject settings = GifEngineSettings::read(ui, engineIndex, identity);
    const QJsonObject gifPlan = MediaPlanning::gifPlan(backendClient, {
        {"engine", settings.value("engine")}, {"model", settings.value("model")},
        {"variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
        {"denoise", ui->spinBox_DenoiseLevel_gif->value()},
        {"realcugan_denoise", ui->comboBox_Denoise_RealCUGAN->currentIndex()},
        {"gpu_on_demand", settings.value("gpu_on_demand").toBool()},
        {"aspect_mode", static_cast<int>(CustRes_AspectRatioMode)}});
    if (gifPlan.isEmpty()) {
        fail(tr("The selected APNG engine is unavailable on Linux."));
        return;
    }
    const QString engine = gifPlan.value("engine").toString();
    const QString model = gifPlan.value("model").toString();
    const auto resolution = CustRes_lookup(source);
    const auto sourceSize = Image_Gif_Read_Resolution(source);
    if (resolution.status == ResolutionLookup::Status::Error || !sourceSize) {
        fail(tr("Unable to inspect APNG or custom resolution: ") + source);
        return;
    }
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const double requested = ui->doubleSpinBox_ScaleRatio_gif->value();
    const int originalWidth = sourceSize->value("width");
    const int originalHeight = sourceSize->value("height");
    if (originalWidth <= 0 || originalHeight <= 0) {
        fail(tr("Invalid APNG dimensions: ") + source);
        return;
    }
    QString geometryDiagnostic;
    const QJsonObject geometry = MediaPlanning::apngGeometry(backendClient, originalWidth,
        originalHeight, requested,
        custom ? QJsonValue(resolution.record.value("width").toInt()) : QJsonValue(),
        custom ? QJsonValue(resolution.record.value("height").toInt()) : QJsonValue(),
        &geometryDiagnostic);
    if (geometry.isEmpty()) {
        fail(tr("Invalid APNG output dimensions: ") + source);
        return;
    }
    const int scale = geometry.value("scale").toInt();
    const bool resize = geometry.value("resize_mode").toString() == QStringLiteral("exact");
    const int width = geometry.value("width").toInt();
    const int height = geometry.value("height").toInt();
    const QJsonObject plan = animationFlow(backendClient, {
        {"action", "plan"}, {"source", source}, {"scale", requested},
        {"scale_label", QString("%1").arg(requested)}, {"denoise", ui->spinBox_DenoiseLevel_gif->value()},
        {"custom_width", custom ? QJsonValue(width) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(height) : QJsonValue()}});
    if (!plan.value("ok").toBool()) {
        fail(tr("Unable to plan APNG processing: ") + plan.value("data").toObject().value("message").toString());
        return;
    }
    const QJsonObject data = plan.value("data").toObject();
    const QString workspace = data.value("workspace").toString();
    const QString output = data.value("result").toString();
    const auto cleanup = [this, source, workspace] {
        const QJsonObject result = animationFlow(backendClient, {
            {"action", "cleanup"}, {"source", source}, {"workspace", workspace}});
        if (!result.value("ok").toBool())
            emit Send_TextBrowser_NewMessage(tr("Unable to remove APNG workspace: ")
                + result.value("data").toObject().value("message").toString());
    };
    if (gifPlan.value("converter_devices_required").toBool()) {
        QJsonArray rows;
        {
            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
            rows = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
        }
        // The core owns the converter row rules and their notice codes.
        const QJsonObject control = DeviceControl::converter(backendClient, rows);
        if (control.isEmpty() || control.value("notice").toString() != QStringLiteral("none")) {
            cleanup();
            fail(control.value("notice").toString() == QStringLiteral("no_device")
                ? tr("No Converter processor is enabled.")
                : tr("Invalid Converter processor settings."));
            return;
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
    QStringList options;
    if (gifPlan.value("realcugan").toBool()) {
        QJsonArray devices;
        {
            QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
            devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealCUGAN);
        }
        QString diagnostic;
        const QJsonObject plan = MediaPlanning::realcuganOptions(backendClient, {
            {"multi_gpu", gpuOnDemand},
            {"gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
            {"tile", QString::number(ui->spinBox_retry->value())},
            {"threads", ui->spinBox_ThreadNum_gif_internal->value()},
            {"tta", gpuOnDemand},
            {"variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
            {"devices", devices}}, &diagnostic);
        if (plan.isEmpty()) {
            cleanup();
            fail(tr("No Real-CUGAN GPU is enabled."));
            return;
        }
        const QJsonArray composed = plan.value("options").toArray();
        for (const QJsonValue &option : composed) options.append(option.toString());
    }
    QString retryDiagnostic;
    const QJsonObject retry = MediaPlanning::retryCount(backendClient,
        ui->spinBox_retry->value(), ForceRetryCount, &retryDiagnostic);
    if (retry.isEmpty()) {
        cleanup();
        fail(tr("Unable to plan APNG processing: ") + retryDiagnostic);
        return;
    }
    const QString id = QStringLiteral("apng-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    const bool showProgress = ui->checkBox_ShowInterPro->isChecked();
    const QJsonObject finishPolicy{
        {"delete_original", ui->checkBox_DelOriginal->isChecked()},
        {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
        {"trash_original", QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
        {"trash_replaced", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
        {"output_directory", ui->checkBox_OutPath_isEnabled->isChecked() ? QJsonValue(OutPutFolder_main) : QJsonValue()},
        {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
        {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()},
        {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}};
    // The core classifies the raw finish flags before this request can touch a file.
    QJsonObject classification = finishPolicy;
    classification.insert(QStringLiteral("action"), QStringLiteral("classify"));
    const QJsonObject destruction = animationFlow(backendClient, classification);
    const QJsonObject destructionData = destruction.value(QStringLiteral("data")).toObject();
    if (!destruction.value(QStringLiteral("ok")).toBool()
        || !destructionData.value(QStringLiteral("destructive")).isBool()
        || !destructionData.value(QStringLiteral("status")).isString()) {
        cleanup();
        fail(tr("Unable to classify APNG completion: ")
            + destructionData.value(QStringLiteral("message")).toString());
        return;
    }
    const QString finishedStatus = destructionData.value(QStringLiteral("status")).toString();
    QJsonObject request{
        {"type", "process_apng"}, {"id", id}, {"input_path", source}, {"output_path", output},
        {"engine", engine}, {"scale", scale}, {"always_use_2x", settings.value("always_use_2x")},
        {"denoise", gifPlan.value("denoise")}, {"model", model},
        {"options", QJsonArray::fromStringList(options)}, {"resize_mode", resize ? "exact" : "none"},
        {"width", width}, {"height", height}, {"disable_resize", false}, {"optimize", false},
        {"retry_count", retry.value("retry_count")},
        {"timeout_ms", timeout}, {"gpu_on_demand", gpuOnDemand},
        {"finish", finishPolicy}};
    if (gifPlan.value("include_engine_settings").toBool())
        request.insert(QStringLiteral("engine_settings"), settings);
    if (isFromImageList) {
        QMutexLocker lock(&animationRetryMutex);
        animationRetryJob = id;
    }
    bool cancellationAccepted = false;
    bool stopObserved = false;
    QMap<qint64, QPair<QString, QString>> allocations;
    int displayedPass = -1;
    const QJsonObject response = CancellableRequest::run(backendClient, request, timeout + 5000, id,
        [this] { return waifu2x_STOP || QProcess_stop; }, &stopObserved, &cancellationAccepted,
        [this, id, source, engine, gpuOnDemand, showProgress, &allocations, &displayedPass] {
            if (waifu2x_STOP || QProcess_stop) return;
            if (gpuOnDemand) {
                const QJsonObject poll = backendClient->runRequestBlocking({
                    {"type", "srmd_gpu_poll"}, {"id", "animation-gpu-poll"}, {"target_id", id}}, 1000);
                const QJsonObject data = poll.value("data").toObject();
                const QJsonValue stageValue = data.value("stage"), generationValue = data.value("generation");
                const int stage = stageValue.toInt(-1);
                const double generation = generationValue.toDouble(-1);
                if (poll.value("ok").toBool() && poll.value("event").toString() == "srmd_gpu_poll"
                    && stageValue.isDouble() && stage >= 0 && stageValue.toDouble() == stage
                    && generationValue.isDouble() && generation >= 1 && generation <= 9007199254740991.0
                    && double(qint64(generation)) == generation) {
                    const qint64 key = qint64(generation);
                    if (waifu2x_STOP || QProcess_stop) return;
                    if (!allocations.contains(key)) {
                        QJsonArray devices;
                        if (engine == "waifu2x-ncnn-vulkan") {
                            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
                            devices = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan);
                        } else if (engine == "waifu2x-converter") {
                            QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
                            devices = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
                        } else if (engine == "anime4k") {
                            devices = Anime4kDevices::platforms(backendClient, ui->lineEdit_GPUs_Anime4k->text());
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
                        if (!GpuSelection::next(backendClient, engine, devices, &gpu, &tile,
                                                &selectionError)) {
                            emit Send_TextBrowser_NewMessage(tr("No enabled GPU is available for the selected APNG engine."));
                            backendClient->cancelFramesBlocking(id);
                            return;
                        }
                        allocations.insert(key, qMakePair(gpu, tile));
                    }
                    const auto selected = allocations.value(key);
                    if (waifu2x_STOP || QProcess_stop) return;
                    backendClient->runRequestBlocking({
                        {"type", "srmd_gpu_supply"}, {"id", "animation-gpu-supply"}, {"target_id", id},
                        {"stage", stage}, {"generation", generation}, {"gpu", selected.first},
                        {"tile", selected.second}}, 1000);
                }
            }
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
    cleanup();
    const QJsonObject outcome = response.value("data").toObject();
    const QString finalStatus = outcome.value("status").toString();
    const QString finalOutput = outcome.value("output_path").toString();
    if (!response.value("ok").toBool() || response.value("event").toString() != "apng_result"
        || cancellationAccepted || finalStatus != finishedStatus
        || finalOutput.isEmpty() || !QFileInfo(finalOutput).isFile()) {
        fail(outcome.value("message").toString(tr("APNG processing failed.")),
             cancellationAccepted);
        return;
    }
    if (!outcome.value("message").toString().isEmpty())
        emit Send_TextBrowser_NewMessage(outcome.value("message").toString() + " [" + source + "]");
    status(finalStatus);
    emit Send_progressbar_Add();
}
