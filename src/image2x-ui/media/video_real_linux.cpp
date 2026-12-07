#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "cancellable_request.h"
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
QJsonObject MainWindow::VideoRealChoices(int row, int engineIndex)
{
    const QString source = Table_model_video->item(row, 2)->text();
    QJsonArray realsr, realesrgan;
    {
        QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
        realsr = GpuSelection::devices(GPUIDs_List_MultiGPU_RealsrNcnnVulkan);
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
        realesrgan = GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN);
    }
    return {
        {"kind", "video_real"}, {"row", row}, {"source", source}, {"timeout_ms", 3600000},
        {"completion", VideoPlan::completionValues(ui, OutPutFolder_main, ForceRetryCount,
            QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked(),
            QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked())},
        {"interpolation", VideoPlan::interpolationInput(ui, row)},
        {"devices", QJsonObject{{"devices_realsr", realsr}, {"devices_realesrgan", realesrgan}}},
        {"choices", QJsonObject{
            {"engine_index", engineIndex}, {"scale", ui->doubleSpinBox_ScaleRatio_video->value()},
            {"threads", ui->spinBox_ThreadNum_video_internal->value()},
            {"aspect_mode", int(CustRes_AspectRatioMode)}, {"denoise", ui->spinBox_DenoiseLevel_video->value()},
            {"realsr_model", ui->comboBox_Model_RealsrNCNNVulkan->currentIndex()},
            {"realsr_gpu", ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()},
            {"realsr_tile", ui->spinBox_TileSize_RealsrNCNNVulkan->value()},
            {"realsr_tta", ui->checkBox_TTA_RealsrNCNNVulkan->isChecked()},
            {"realsr_multi", ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked()},
            {"realesrgan_style_2d", ui->comboBox_ImageStyle_RealESRGAN->currentIndex()},
            {"realesrgan_model_2d", ui->comboBox_Model_2D_RealESRGAN->currentText()},
            {"realesrgan_model_3d", ui->comboBox_Model_3D_RealESRGAN->currentText()},
            {"realesrgan_gpu", ui->comboBox_GPUID_RealESRGAN->currentText()},
            {"realesrgan_tile", ui->spinBox_TileSize_RealESRGAN->value()},
            {"realesrgan_tta", ui->checkBox_TTA_RealESRGAN->isChecked()},
            {"realcugan_variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
            {"realcugan_denoise", ui->comboBox_Denoise_RealCUGAN->currentIndex()},
            {"realcugan_gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
            {"realcugan_tile", ui->spinBox_TileSize_RealCUGAN->value()},
            {"realcugan_tta", ui->checkBox_TTA_RealCUGAN->isChecked()},
            {"realcugan_always_use_2x", ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()}}}
    };
}

int MainWindow::Video_RealNCNN(int row)
{
    CurrentFileProgressScope progressScope(this);
    const QString source = Table_model_video->item(row, 2)->text();
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, "Processing");
    const auto fail = [this, row](const QString &message, bool interrupted = false) {
        if (!message.isEmpty()) emit Send_TextBrowser_NewMessage(message);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, interrupted ? "Interrupted" : "Failed");
        if (!interrupted) emit Send_progressbar_Add();
    };
    const auto resolution = CustRes_lookup(source);
    if (!backendClient || resolution.status == ResolutionLookup::Status::Error) {
        fail(tr("Unable to inspect video resolution settings: ") + resolution.error);
        return 0;
    }
    QJsonArray devicesRealsr, devicesRealEsrgan;
    {
        QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
        devicesRealsr = GpuSelection::devices(GPUIDs_List_MultiGPU_RealsrNcnnVulkan);
    }
    {
        QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
        devicesRealEsrgan = GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN);
    }
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const VideoPlan::Outcome plan = VideoPlan::real(backendClient, {
        {"engine_index", ui->comboBox_Engine_Video->currentIndex()},
        {"scale", ui->doubleSpinBox_ScaleRatio_video->value()},
        {"threads", ui->spinBox_ThreadNum_video_internal->value()},
        {"custom", custom},
        {"custom_width", resolution.record.value("width").toInt()},
        {"custom_height", resolution.record.value("height").toInt()},
        {"aspect_mode", int(CustRes_AspectRatioMode)},
        {"denoise", ui->spinBox_DenoiseLevel_video->value()},
        {"realsr_model", ui->comboBox_Model_RealsrNCNNVulkan->currentIndex()},
        {"realsr_gpu", ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()},
        {"realsr_tile", ui->spinBox_TileSize_RealsrNCNNVulkan->value()},
        {"realsr_tta", ui->checkBox_TTA_RealsrNCNNVulkan->isChecked()},
        {"realsr_multi", ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked()},
        {"realesrgan_style_2d", ui->comboBox_ImageStyle_RealESRGAN->currentIndex()},
        {"realesrgan_model_2d", ui->comboBox_Model_2D_RealESRGAN->currentText()},
        {"realesrgan_model_3d", ui->comboBox_Model_3D_RealESRGAN->currentText()},
        {"realesrgan_gpu", ui->comboBox_GPUID_RealESRGAN->currentText()},
        {"realesrgan_tile", ui->spinBox_TileSize_RealESRGAN->value()},
        {"realesrgan_tta", ui->checkBox_TTA_RealESRGAN->isChecked()},
        {"realcugan_variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
        {"realcugan_denoise", ui->comboBox_Denoise_RealCUGAN->currentIndex()},
        {"realcugan_gpu", ui->comboBox_GPUID_RealCUGAN->currentText()},
        {"realcugan_tile", ui->spinBox_TileSize_RealCUGAN->value()},
        {"realcugan_tta", ui->checkBox_TTA_RealCUGAN->isChecked()},
        {"realcugan_always_use_2x", ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()},
        {"devices_realsr", devicesRealsr},
        {"devices_realesrgan", devicesRealEsrgan},
        {"interpolation", VideoPlan::interpolationInput(ui, row)},
        {"completion", VideoPlan::completionValues(ui, OutPutFolder_main, ForceRetryCount,
            QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked(),
            QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked())}});
    if (!plan.ok()) {
        fail(VideoPlan::rejection(plan));
        return 0;
    }
    const QString id = QStringLiteral("video-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    QJsonObject request = plan.request;
    request.insert("type", "process_video_real");
    request.insert("id", id);
    request.insert("input_path", source);
    request.insert("timeout_ms", timeout);
    bool stopped = false, accepted = false;
    QString displayedStage;
    QString reportedStage;
    int displayedTotal = -1;
    bool showingProgress = false;
    bool progressWarning = false;
    bool uhdReported = false;
    const bool watchUhd = request.contains("interpolation");
    const bool showProgress = ui->checkBox_ShowInterPro->isChecked();
    const QJsonObject response = CancellableRequest::run(backendClient, request, timeout + 5000, id,
        [this] { return waifu2x_STOP || QProcess_stop; }, &stopped, &accepted,
        [this, id, source, &displayedStage, &displayedTotal, &reportedStage,
         &showingProgress, &progressWarning, &uhdReported, watchUhd, showProgress] {
            if ((!showProgress && (!watchUhd || uhdReported)) || waifu2x_STOP || QProcess_stop) return;
            const QString pollId = QStringLiteral("video-progress-") + id;
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "video_job_progress"}, {"id", pollId}, {"target_id", id}}, 1000);
            if (waifu2x_STOP || QProcess_stop) return;
            if (poll.value("id").toString() != pollId || !poll.value("ok").toBool()
                || poll.value("event").toString() != QStringLiteral("video_job_progress")) {
                if (showProgress && !progressWarning) {
                    emit Send_TextBrowser_NewMessage(tr("Live video progress is temporarily unavailable."));
                    progressWarning = true;
                }
                return;
            }
            progressWarning = false;
            const QJsonObject data = poll.value("data").toObject();
            if (!data.value("active").toBool()) return;
            if (!uhdReported && data.value("automatic_uhd").toBool()) {
                emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
                uhdReported = true;
            }
            if (!showProgress) return;
            const QJsonValue completedValue = data.value("completed");
            const QJsonValue totalValue = data.value("total");
            if (!completedValue.isDouble() || !totalValue.isDouble()) return;
            const double count = completedValue.toDouble(-1);
            const double total = totalValue.toDouble(-1);
            if (!std::isfinite(count) || !std::isfinite(total) || count < 0 || total < 0
                || (total > 0 && count > total)) return;
            const QString activeStage = data.value("stage").toString();
            const QJsonValue videoCompleted = data.value("video_completed_seconds");
            const QJsonValue videoDuration = data.value("video_duration_seconds");
            QString context;
            if (videoCompleted.isDouble() && videoDuration.isDouble()) {
                const double done = videoCompleted.toDouble(), duration = videoDuration.toDouble();
                if (done >= 0 && duration > 0 && done <= duration && duration <= 4294967295.0
                    && done == double(qint64(done)) && duration == double(qint64(duration)))
                    context = QStringLiteral(" (%1/%2 s)").arg(qint64(done)).arg(qint64(duration));
            }
            const QString reported = activeStage + context;
            if (!activeStage.isEmpty() && reported != reportedStage) {
                reportedStage = reported;
                emit Send_TextBrowser_NewMessage(tr("Video stage: ") + reported);
            }
            const QString units = data.value("units").toString();
            const bool countable = units == QStringLiteral("frames") || units == QStringLiteral("seconds");
            const QString stage = data.value("stage").toString()
                + QStringLiteral(":") + data.value("pass").toVariant().toString()
                + QStringLiteral(":") + units
                + QStringLiteral(":") + data.value("attempt").toVariant().toString()
                + QStringLiteral(":") + data.value("segment_start_seconds").toVariant().toString();
            const double maxValue = double(std::numeric_limits<int>::max());
            const int range = total > maxValue ? 10000 : int(total);
            if (displayedStage != stage || (countable && (!showingProgress || displayedTotal != range))
                || (!countable && showingProgress)) {
                if (showingProgress) ReportCurrentFileStop();
                showingProgress = countable;
                if (showingProgress) {
                    const QString label = total == 0 ? tr(" (total unknown)") : QString();
                    ReportCurrentFileStart(QFileInfo(source).fileName() + label, range);
                }
                displayedStage = stage;
                displayedTotal = range;
            }
            if (showingProgress) {
                const int value = total > maxValue
                    ? int(std::min(10000.0, count / total * 10000.0))
                    : int(std::min(count, maxValue));
                ReportCurrentFileSet(value);
            }
        });
    if (showingProgress) ReportCurrentFileStop();
    const QJsonObject data = response.value("data").toObject();
    if (!uhdReported && data.value("automatic_uhd").toBool())
        emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
    const QString audioWarning = data.value("audio_warning").toString();
    if (!audioWarning.isEmpty()) emit Send_TextBrowser_NewMessage(audioWarning);
    const QString assemblyWarning = data.value("warning").toString();
    if (!assemblyWarning.isEmpty()) emit Send_TextBrowser_NewMessage(assemblyWarning);
    const QString cachePath = data.value("cache_path").toString();
    if (!cachePath.isEmpty()) emit Send_TextBrowser_NewMessage(tr("Video cache retained at: ") + cachePath);
    const QString recoveryWorkspace = data.value("recovery_workspace").toString();
    if (!recoveryWorkspace.isEmpty() && recoveryWorkspace != cachePath)
        emit Send_TextBrowser_NewMessage(tr("Video recovery data retained at: ") + recoveryWorkspace);
    const QString recoveryNotice = data.value("recovery_notice").toString();
    if (!recoveryNotice.isEmpty()) emit Send_TextBrowser_NewMessage(recoveryNotice);
    const QString recovery = data.value("recovery").toString();
    if (!recovery.isEmpty()) emit Send_TextBrowser_NewMessage(tr("Video recovery path reported: ") + recovery);
    for (const QJsonValue &value : data.value("previous_outputs").toArray()) {
        if (value.isString() && !value.toString().isEmpty())
            emit Send_TextBrowser_NewMessage(tr("Previous output path reported: ") + value.toString());
    }
    const QString status = data.value("status").toString();
    const QString output = data.value("output_path").toString();
    QString diagnostic = data.value("message").toString();
    if (diagnostic.isEmpty()) diagnostic = data.value("diagnostic").toString();
    if (response.value("id").toString() != id) {
        if (diagnostic.isEmpty()) diagnostic = tr("The backend did not return a terminal result.");
        if (waifu2x_STOP || QProcess_stop) {
            fail(tr("Video processing was interrupted: ") + diagnostic, true);
            return 0;
        }
        fail(tr("Video outcome and cleanup could not be confirmed: ") + diagnostic);
        return 0;
    }
    if (!response.value("ok").toBool()) {
        if (diagnostic.isEmpty()) diagnostic = tr("Video processing failed.");
        if (accepted)
            emit Send_TextBrowser_NewMessage(tr("Stop was accepted; see the diagnostic for cleanup and retained data."));
        fail(diagnostic, stopped && accepted);
        return 0;
    }
    if (response.value("event").toString() != "video_real_result"
        || accepted || !data.value("status").isString()
        || (status != "Finished" && status != "Finished, original file deleted")
        || !data.value("output_path").isString() || output.isEmpty()) {
        fail(tr("The video outcome could not be confirmed; inspect the output before retrying."));
        return 0;
    }
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, status);
    emit Send_progressbar_Add();
    return 0;
}
