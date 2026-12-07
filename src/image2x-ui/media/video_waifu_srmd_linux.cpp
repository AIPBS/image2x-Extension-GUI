#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "cancellable_request.h"
#include "caffe_settings.h"
#include "gif_engine_settings.h"
#include "engine_identity.h"
#include "gpu_selection_request.h"
#include "video_plan_request.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QMutexLocker>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>

// Called on the UI thread after the queue reserves this row.
QJsonObject MainWindow::VideoUpscaleChoices(int rowNum, int engineIndex)
{
    const QString source = Table_model_video->item(rowNum, 2)->text();
    QJsonArray waifu, converter, srmd;
    {
        QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
        waifu = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan);
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
        converter = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
        srmd = GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
    }
    return {
        {"kind", "video_upscale"}, {"row", rowNum}, {"source", source}, {"timeout_ms", 3600000},
        {"completion", VideoPlan::completionValues(ui, OutPutFolder_main, ForceRetryCount,
            QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked(),
            QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked())},
        {"interpolation", VideoPlan::interpolationInput(ui, rowNum)},
        {"devices", QJsonObject{{"devices_waifu", waifu}, {"devices_converter", converter},
            {"devices_srmd", srmd}, {"device_choices", CaffeSettings::capture(ui)}}},
        {"choices", QJsonObject{
            {"engine_index", engineIndex}, {"scale", ui->doubleSpinBox_ScaleRatio_video->value()},
            {"denoise", ui->spinBox_DenoiseLevel_video->value()},
            {"threads", ui->spinBox_ThreadNum_video_internal->value()},
            {"aspect_mode", int(CustRes_AspectRatioMode)},
            {"style_2d", ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex()},
            {"model_2d", ui->comboBox_Model_2D_Waifu2xCaffe->currentIndex()},
            {"model_3d", ui->comboBox_Model_3D_Waifu2xCaffe->currentIndex()},
            {"process_mode", ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex()},
            {"anime_widgets", GifEngineSettings::captureWidgets(ui, 3)},
            {"waifu_variant", ui->comboBox_model_vulkan->currentIndex()},
            {"waifu_style", ui->comboBox_ImageStyle->currentIndex()},
            {"waifu_version", ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex()},
            {"multi_waifu", ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked()},
            {"multi_converter", ui->checkBox_MultiGPU_Waifu2xConverter->isChecked()},
            {"multi_srmd", ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked()},
            {"gpu_waifu", ui->comboBox_GPUID->currentText()},
            {"gpu_converter", ui->comboBox_TargetProcessor_converter->currentText()},
            {"gpu_srmd", ui->comboBox_GPUID_srmd->currentText()},
            {"tile_waifu", ui->spinBox_TileSize->value()},
            {"tile_converter", ui->spinBox_BlockSize_converter->value()},
            {"tile_srmd", ui->spinBox_TileSize_srmd->value()},
            {"tta_caffe", ui->checkBox_TTA_Waifu2xCaffe->isChecked()},
            {"tta_waifu", ui->checkBox_TTA_vulkan->isChecked()},
            {"tta_converter", ui->checkBox_TTA_converter->isChecked()},
            {"tta_srmd", ui->checkBox_TTA_srmd->isChecked()},
            {"converter_disable_gpu", ui->checkBox_DisableGPU_converter->isChecked()},
            {"converter_force_opencl", ui->checkBox_ForceOpenCL_converter->isChecked()}}}
    };
}

int MainWindow::Video_WaifuSrmd_Whole(int rowNum, int engineIndex)
{
    CurrentFileProgressScope progressScope(this);
    const QString source = Table_model_video->item(rowNum, 2)->text();
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    const auto fail = [this, rowNum](const QString &message, bool interrupted) {
        if (!message.isEmpty()) emit Send_TextBrowser_NewMessage(message);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, interrupted ? "Interrupted" : "Failed");
        if (!interrupted) emit Send_progressbar_Add();
    };
    const auto resolution = CustRes_lookup(source);
    if (!backendClient || resolution.status == ResolutionLookup::Status::Error) {
        fail(tr("Unable to inspect video settings: ") + source, false);
        return 0;
    }
    QJsonArray devicesWaifu, devicesConverter, devicesSrmd;
    {
        QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
        devicesWaifu = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan);
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_Waifu2xConverter);
        devicesConverter = GpuSelection::devices(GPUIDs_List_MultiGPU_Waifu2xConverter);
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
        devicesSrmd = GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
    }
    const QString animeDeviceText = ui->lineEdit_GPUs_Anime4k->text();
    const QJsonObject deviceChoices = CaffeSettings::choices(ui, &animeDeviceText);
    const QJsonObject caffe = deviceChoices.value("caffe").toObject().value("settings").toObject();
    const QJsonObject anime = GifEngineSettings::read(ui, 3,
        EngineIdentity::resolve(backendClient, QStringLiteral("gif"), 3), &deviceChoices);
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const VideoPlan::Outcome plan = VideoPlan::upscale(backendClient, {
        {"engine_index", engineIndex},
        {"scale", ui->doubleSpinBox_ScaleRatio_video->value()},
        {"denoise", ui->spinBox_DenoiseLevel_video->value()},
        {"threads", ui->spinBox_ThreadNum_video_internal->value()},
        {"custom", custom},
        {"custom_width", resolution.record.value("width").toInt()},
        {"custom_height", resolution.record.value("height").toInt()},
        {"aspect_mode", int(CustRes_AspectRatioMode)},
        {"style_2d", ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex()},
        {"model_2d", ui->comboBox_Model_2D_Waifu2xCaffe->currentIndex()},
        {"model_3d", ui->comboBox_Model_3D_Waifu2xCaffe->currentIndex()},
        {"process_mode", ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex()},
        {"caffe", caffe}, {"anime", anime}, {"anime_devices", animeDeviceText},
        {"waifu_variant", ui->comboBox_model_vulkan->currentIndex()},
        {"waifu_style", ui->comboBox_ImageStyle->currentIndex()},
        {"waifu_version", ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex()},
        {"multi_waifu", ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked()},
        {"multi_converter", ui->checkBox_MultiGPU_Waifu2xConverter->isChecked()},
        {"multi_srmd", ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked()},
        {"gpu_waifu", ui->comboBox_GPUID->currentText()},
        {"gpu_converter", ui->comboBox_TargetProcessor_converter->currentText()},
        {"gpu_srmd", ui->comboBox_GPUID_srmd->currentText()},
        {"tile_waifu", ui->spinBox_TileSize->value()},
        {"tile_converter", ui->spinBox_BlockSize_converter->value()},
        {"tile_srmd", ui->spinBox_TileSize_srmd->value()},
        {"tta_caffe", ui->checkBox_TTA_Waifu2xCaffe->isChecked()},
        {"tta_waifu", ui->checkBox_TTA_vulkan->isChecked()},
        {"tta_converter", ui->checkBox_TTA_converter->isChecked()},
        {"tta_srmd", ui->checkBox_TTA_srmd->isChecked()},
        {"converter_disable_gpu", ui->checkBox_DisableGPU_converter->isChecked()},
        {"converter_force_opencl", ui->checkBox_ForceOpenCL_converter->isChecked()},
        {"devices_waifu", devicesWaifu},
        {"devices_converter", devicesConverter},
        {"devices_srmd", devicesSrmd},
        {"interpolation", VideoPlan::interpolationInput(ui, rowNum)},
        {"completion", VideoPlan::completionValues(ui, OutPutFolder_main, ForceRetryCount,
            QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked(),
            QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked())}});
    if (!plan.ok()) {
        fail(VideoPlan::rejection(plan), false);
        return 0;
    }
    const QString id = QStringLiteral("video-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    QJsonObject request = plan.request;
    request.insert("type", "video_upscale");
    request.insert("id", id);
    request.insert("source", source);
    request.insert("timeout_ms", timeout);
    bool accepted = false;
    QString shownStage;
    int shownTotal = -1;
    bool showingProgress = false;
    bool progressWarning = false;
    bool uhdReported = false;
    const bool watchUhd = request.contains("interpolation");
    qint64 shownVideoSeconds = -1;
    qint64 shownVideoDuration = -1;
    const bool showProgress = ui->checkBox_ShowInterPro->isChecked();
    const QJsonObject response = CancellableRequest::run(backendClient, request, timeout + 5000, id,
        [this] { return waifu2x_STOP || QProcess_stop; }, nullptr, &accepted,
        [this, id, source, showProgress, &shownStage, &shownTotal, &showingProgress, &progressWarning,
         &shownVideoSeconds, &shownVideoDuration, &uhdReported, watchUhd] {
            if ((!showProgress && (!watchUhd || uhdReported)) || waifu2x_STOP || QProcess_stop) return;
            const QString pollId = QStringLiteral("video-progress-") + id;
            const QJsonObject reply = backendClient->runRequestBlocking({
                {"type", "video_job_progress"}, {"id", pollId}, {"target_id", id}}, 1000);
            if (waifu2x_STOP || QProcess_stop) return;
            if (reply.value("id").toString() != pollId || !reply.value("ok").toBool()
                || reply.value("event").toString() != QStringLiteral("video_job_progress")) {
                if (showProgress && !progressWarning) {
                    emit Send_TextBrowser_NewMessage(tr("Live video progress is temporarily unavailable."));
                    progressWarning = true;
                }
                return;
            }
            progressWarning = false;
            const QJsonObject data = reply.value("data").toObject();
            if (!data.value("active").toBool()) return;
            if (!uhdReported && data.value("automatic_uhd").toBool()) {
                emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
                uhdReported = true;
            }
            if (!showProgress) return;
            const QString phase = data.value("stage").toString();
            const QString units = data.value("units").toString();
            const QJsonValue completedValue = data.value("completed");
            const QJsonValue totalValue = data.value("total");
            if (phase.isEmpty() || !completedValue.isDouble() || !totalValue.isDouble()) return;
            const double completed = completedValue.toDouble(-1);
            const double total = totalValue.toDouble(-1);
            if (!std::isfinite(completed) || !std::isfinite(total) || completed < 0 || total < 0
                || (total > 0 && completed > total)) return;
            const QJsonValue videoDone = data.value("video_completed_seconds");
            const QJsonValue videoTotal = data.value("video_duration_seconds");
            if (videoDone.isDouble() && videoTotal.isDouble()) {
                const double done = videoDone.toDouble();
                const double duration = videoTotal.toDouble();
                if (std::isfinite(done) && std::isfinite(duration) && done >= 0 && duration > 0
                    && done <= duration && duration <= 4294967295.0
                    && done == double(qint64(done)) && duration == double(qint64(duration))
                    && (shownVideoSeconds != qint64(done) || shownVideoDuration != qint64(duration))) {
                    shownVideoSeconds = qint64(done);
                    shownVideoDuration = qint64(duration);
                    emit Send_TextBrowser_NewMessage(tr("Video progress: %1 / %2 seconds [%3]")
                        .arg(shownVideoSeconds).arg(shownVideoDuration).arg(source));
                }
            }
            const int pass = data.value("pass").toInt(-1);
            const int passes = data.value("passes").toInt(-1);
            const int attempt = data.value("attempt").toInt(-1);
            const int segment = data.value("segment_start_seconds").toInt(-1);
            const QString stage = QStringLiteral("%1/%2/%3/%4/%5")
                .arg(phase, units).arg(pass).arg(attempt).arg(segment);
            const bool countable = units == QStringLiteral("frames") || units == QStringLiteral("seconds");
            const double maxValue = double(std::numeric_limits<int>::max());
            const int range = total > maxValue ? 10000 : int(total);
            if (stage != shownStage || (countable && (!showingProgress || shownTotal != range))
                || (!countable && showingProgress)) {
                if (showingProgress) ReportCurrentFileStop();
                showingProgress = countable;
                QString label;
                if (phase == "extracting") label = tr("Extracting frames");
                else if (phase == "scaling") label = tr("Scaling frames");
                else if (phase == "interpolating") label = tr("Interpolating frames");
                else if (phase == "segment_assembly") label = tr("Assembling segment");
                else if (phase == "assembling") label = tr("Assembling video");
                else if (phase == "audio") label = tr("Preparing audio");
                else if (phase == "converting") label = tr("Preparing video");
                else if (phase == "identifying_source") label = tr("Preparing source");
                else if (phase == "verifying_source") label = tr("Confirming source");
                else label = tr("Preparing video");
                if ((phase == "scaling" || phase == "interpolating") && pass >= 0 && passes > 0)
                    label += tr(" (pass %1 of %2)").arg(pass + 1).arg(passes);
                if (attempt > 1) label += tr(" (attempt %1)").arg(attempt);
                if (phase == "segment_assembly" && segment >= 0)
                    label += tr(" (from %1 s)").arg(segment);
                if (countable && total == 0) label += tr(" (total unknown)");
                if (showingProgress) ReportCurrentFileStart(QFileInfo(source).fileName() + " - " + label, range);
                else emit Send_TextBrowser_NewMessage(label + " [" + source + "]");
                shownStage = stage;
                shownTotal = range;
            }
            if (showingProgress) {
                const int value = total > maxValue
                    ? int(std::min(10000.0, completed / total * 10000.0))
                    : int(std::min(completed, maxValue));
                ReportCurrentFileSet(value);
            }
        });
    if (showingProgress) ReportCurrentFileStop();
    const QJsonObject data = response.value("data").toObject();
    if (!uhdReported && data.value("automatic_uhd").toBool())
        emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
    const QString status = data.value("status").toString();
    const QString output = data.value("output_path").toString();
    const QString warning = data.value("warning").toString();
    if (!warning.isEmpty()) emit Send_TextBrowser_NewMessage(warning);
    const QString cache = data.value("cache_path").toString();
    if (!cache.isEmpty()) emit Send_TextBrowser_NewMessage(tr("Video cache retained at: ") + cache);
    const QString recovery = data.value("recovery").toString();
    if (!recovery.isEmpty()) emit Send_TextBrowser_NewMessage(tr("Video recovery path reported: ") + recovery);
    for (const QJsonValue &value : data.value("previous_outputs").toArray()) {
        if (value.isString() && !value.toString().isEmpty())
            emit Send_TextBrowser_NewMessage(tr("Previous output path reported: ") + value.toString());
    }
    QString diagnostic = data.value("message").toString();
    if (diagnostic.isEmpty()) diagnostic = data.value("diagnostic").toString();
    if (response.value("id").toString() != id) {
        if (diagnostic.isEmpty()) diagnostic = tr("The backend did not return a terminal result.");
        if (waifu2x_STOP || QProcess_stop) {
            fail(tr("Video processing was interrupted: ") + diagnostic, true);
            return 0;
        }
        fail(tr("Video outcome and cleanup could not be confirmed: ") + diagnostic, false);
        return 0;
    }
    if (!response.value("ok").toBool()) {
        if (diagnostic.isEmpty()) diagnostic = tr("Video processing failed.");
        if (accepted)
            emit Send_TextBrowser_NewMessage(tr("Stop was accepted; see the diagnostic for cleanup and retained data."));
        fail(diagnostic, accepted);
        return 0;
    }
    if (response.value("event").toString() != "video_upscale_result"
        || accepted || !data.value("status").isString()
        || !data.value("output_path").isString() || output.isEmpty()
        || (status != "Finished" && status != "Finished, original file deleted")) {
        fail(tr("The video outcome could not be confirmed; inspect the output before retrying."), false);
        return 0;
    }
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, status);
    emit Send_progressbar_Add();
    return 0;
}

int MainWindow::Video_WaifuSrmd_Segmented(int rowNum, int engineIndex)
{
    return Video_WaifuSrmd_Whole(rowNum, engineIndex);
}
