#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "cancellable_request.h"
#include "engine_identity.h"
#include "media_planning_request.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>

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
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const int selected = ui->comboBox_Engine_Video->currentIndex();
    const EngineIdentity::Record identity =
        EngineIdentity::resolve(backendClient, QStringLiteral("video"), selected);
    if (!identity.isValid()) {
        fail(tr("The selected video engine is unavailable."));
        return 0;
    }
    const QString engine = identity.engine;
    QString model, gpu;
    int tile = 0, denoise = ui->spinBox_DenoiseLevel_video->value();
    bool multi = false, tta = false, always2 = false;
    if (selected == 5) {
        denoise = 0;
        model = ui->comboBox_Model_RealsrNCNNVulkan->currentIndex() == 0 ? "realsr-df2k-jpeg" : "realsr-df2k";
        gpu = ui->comboBox_GPUID_RealsrNCNNVulkan->currentText();
        tile = ui->spinBox_TileSize_RealsrNCNNVulkan->value();
        tta = ui->checkBox_TTA_RealsrNCNNVulkan->isChecked();
        multi = ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked();
    } else if (selected == 7) {
        model = ui->comboBox_ImageStyle_RealESRGAN->currentIndex() == 0
            ? ui->comboBox_Model_2D_RealESRGAN->currentText() : ui->comboBox_Model_3D_RealESRGAN->currentText();
        gpu = ui->comboBox_GPUID_RealESRGAN->currentText();
        tile = ui->spinBox_TileSize_RealESRGAN->value();
        tta = ui->checkBox_TTA_RealESRGAN->isChecked();
        multi = tta;
    } else if (selected == 8) {
        const QStringList variants{"models-se", "models-pro", "models-nose"};
        const int variant = ui->comboBox_ModelVariant_RealCUGAN->currentIndex();
        if (variant < 0 || variant >= variants.size()) { fail(tr("Invalid Real-CUGAN model.")); return 0; }
        model = variants.at(variant);
        gpu = ui->comboBox_GPUID_RealCUGAN->currentText();
        tile = ui->spinBox_TileSize_RealCUGAN->value();
        tta = ui->checkBox_TTA_RealCUGAN->isChecked();
        multi = ui->checkBox_OutPath_isEnabled->isChecked();
        always2 = ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked();
        denoise = ui->comboBox_Denoise_RealCUGAN->currentIndex();
    } else {
        fail(tr("The selected video engine is unavailable."));
        return 0;
    }
    const int threads = ui->spinBox_ThreadNum_video_internal->value();
    QJsonArray devices;
    if (multi) {
        QList<QMap<QString, QString>> selectedDevices;
        if (selected == 5) {
            QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
            selectedDevices = GPUIDs_List_MultiGPU_RealsrNcnnVulkan;
        } else if (selected == 7) {
            QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
            selectedDevices = GPUIDs_List_MultiGPU_RealESRGAN;
        } else {
            QMutexLocker lock(&MultiGPU_QMutex_RealCUGAN_NCNN_Vulkan);
            selectedDevices = GPUIDs_List_MultiGPU_RealCUGAN;
        }
        for (const auto &device : selectedDevices) {
            if (device.value("isEnabled") != "true") continue;
            bool valid = false;
            const uint tileSize = device.value("TileSize").toUInt(&valid);
            if (!valid || device.value("ID").isEmpty()) {
                fail(tr("Invalid video GPU settings."));
                return 0;
            }
            devices.append(QJsonObject{{"id", device.value("ID")}, {"tile", double(tileSize)}});
        }
    }
    const QJsonObject settings{{"model", model}, {"gpu", gpu == "auto" ? QJsonValue() : QJsonValue(gpu)},
        {"tile", tile}, {"threads", QString("%1:%1:%1").arg(threads)}, {"tta", tta},
        {"gpu_on_demand", multi}, {"always_use_2x", always2}};
    const QJsonObject outputSettings{
        {"enabled", ui->groupBox_video_settings->isChecked()},
        {"video_encoder", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_encoder_vid->text().trimmed()))},
        {"audio_encoder", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_encoder_audio->text().trimmed()))},
        {"audio_bitrate_kbps", ui->spinBox_bitrate_audio->value()},
        {"pixel_format", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_pixformat->text().trimmed()))},
        {"extra_options", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_ExCommand_output->text().trimmed()))}
    };
    const QString id = QStringLiteral("video-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    const bool videoSettings = ui->groupBox_video_settings->isChecked();
    QString retryDiagnostic;
    const QJsonObject retry = MediaPlanning::retryCount(backendClient, ui->spinBox_retry->value(),
        ForceRetryCount, &retryDiagnostic);
    if (retry.isEmpty()) {
        fail(tr("Invalid video retry settings: ") + retryDiagnostic);
        return 0;
    }
    QJsonObject request{
        {"type", "process_video_real"}, {"id", id}, {"input_path", source}, {"engine", engine},
        {"settings", settings}, {"requested_scale", ui->doubleSpinBox_ScaleRatio_video->value()},
        {"gpu_devices", multi ? QJsonValue(devices) : QJsonValue()},
        {"gpu_threads", multi ? QJsonValue(threads) : QJsonValue()},
        {"custom_width", custom ? QJsonValue(resolution.record.value("width").toInt()) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(resolution.record.value("height").toInt()) : QJsonValue()},
        {"aspect", CustRes_AspectRatioMode == Qt::IgnoreAspectRatio ? "ignore"
            : CustRes_AspectRatioMode == Qt::KeepAspectRatio ? "fit" : "expand"},
        {"denoise", denoise}, {"retry_count", retry.value("retry_count")},
        {"timeout_ms", timeout}, {"bitrate_kbps", videoSettings ? ui->spinBox_bitrate_vid->value() : 0},
        {"segment_enabled", ui->checkBox_ProcessVideoBySegment->isChecked()},
        {"segment_duration", ui->spinBox_SegmentDuration->value()},
        {"options", QJsonArray()}, {"output_settings", outputSettings},
        {"audio_denoise", ui->checkBox_AudioDenoise->isChecked() ? QJsonValue(ui->doubleSpinBox_AudioDenoiseLevel->value()) : QJsonValue()},
        {"keep_cache", ui->checkBox_KeepVideoCache->isChecked()},
        {"conversion", QJsonObject{{"enabled", videoSettings}, {"ignore_frame_rate_mode", ui->checkBox_IgnoreFrameRateMode->isChecked()},
            {"video_copy", ui->checkBox_vcodec_copy_2mp4->isChecked()}, {"audio_copy", ui->checkBox_acodec_copy_2mp4->isChecked()},
            {"video_bitrate_kbps", ui->spinBox_bitrate_vid_2mp4->value()}, {"audio_bitrate_kbps", ui->spinBox_bitrate_audio_2mp4->value()},
            {"extra_options", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_ExCommand_2mp4->text().trimmed()))}}},
        {"finish", QJsonObject{{"delete_original", ui->checkBox_DelOriginal->isChecked()},
            {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
            {"trash_original", QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
            {"trash_replaced", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
            {"output_directory", ui->checkBox_OutPath_isEnabled->isChecked() ? QJsonValue(OutPutFolder_main) : QJsonValue()},
            {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
            {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()}, {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}}}
    };
    if (ui->groupBox_FrameInterpolation->isChecked()) {
        request.insert("interpolation", Video_InterpolationSettings());
        request.insert("queue_row", row);
    }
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
        || accepted || (status != "Finished" && status != "Finished, original file deleted")
        || output.isEmpty() || !QFileInfo(output).isFile()) {
        fail(tr("The video outcome could not be confirmed; inspect the output before retrying."));
        return 0;
    }
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, status);
    emit Send_progressbar_Add();
    return 0;
}
