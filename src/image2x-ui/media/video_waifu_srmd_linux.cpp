#include "mainwindow.h"
#include "ui_mainwindow.h"
#ifdef PLATFORM_LINUX
#include "cancellable_request.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QMutexLocker>
#include <QProcess>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>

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
    if (engineIndex != 0 && engineIndex != 3) {
        fail(tr("The selected video engine is unavailable."), false);
        return 0;
    }
    const auto resolution = CustRes_lookup(source);
    if (!backendClient || resolution.status == ResolutionLookup::Status::Error) {
        fail(tr("Unable to inspect video settings: ") + source, false);
        return 0;
    }
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const bool waifu = engineIndex == 0;
    const QString engine = waifu ? QStringLiteral("waifu2x-ncnn-vulkan") : QStringLiteral("srmd-ncnn-vulkan");
    const QString model = waifu
        ? (ui->comboBox_model_vulkan->currentIndex() == 1 ? QStringLiteral("waifu2x-cunet")
           : ui->comboBox_ImageStyle->currentIndex() == 0 ? QStringLiteral("waifu2x-upconv-anime")
                                                          : QStringLiteral("waifu2x-upconv-photo"))
        : QStringLiteral("srmd");
    const bool multi = waifu
        ? ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked()
            && ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex() == 0
        : ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked();
    QJsonArray devices;
    if (multi) {
        QMutex *mutex = waifu ? &MultiGPU_QMutex_Waifu2xNCNNVulkan : &MultiGPU_QMutex_SrmdNcnnVulkan;
        QMutexLocker lock(mutex);
        const auto &entries = waifu ? GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan : GPUIDs_List_MultiGPU_SrmdNcnnVulkan;
        for (const auto &entry : entries) {
            if (entry.value("isEnabled") != "true") continue;
            bool ok = false;
            const uint tile = entry.value("TileSize").toUInt(&ok);
            if (!ok || entry.value("ID").isEmpty()) {
                fail(tr("Invalid video GPU settings."), false);
                return 0;
            }
            devices.append(QJsonObject{{"id", entry.value("ID")}, {"tile", int(tile)}});
        }
        if (devices.isEmpty()) {
            fail(tr("No video GPU is enabled."), false);
            return 0;
        }
    }
    const QString gpu = waifu ? ui->comboBox_GPUID->currentText() : ui->comboBox_GPUID_srmd->currentText();
    const QString aspect = CustRes_AspectRatioMode == Qt::IgnoreAspectRatio ? QStringLiteral("ignore")
        : CustRes_AspectRatioMode == Qt::KeepAspectRatio ? QStringLiteral("fit") : QStringLiteral("expand");
    const QJsonObject conversion{
        {"enabled", ui->groupBox_video_settings->isChecked()},
        {"ignore_frame_rate_mode", ui->checkBox_IgnoreFrameRateMode->isChecked()},
        {"video_copy", ui->checkBox_vcodec_copy_2mp4->isChecked()},
        {"audio_copy", ui->checkBox_acodec_copy_2mp4->isChecked()},
        {"video_bitrate_kbps", ui->spinBox_bitrate_vid_2mp4->value()},
        {"audio_bitrate_kbps", ui->spinBox_bitrate_audio_2mp4->value()},
        {"extra_options", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_ExCommand_2mp4->text().trimmed()))}};
    QStringList audioOptions;
    if (ui->groupBox_video_settings->isChecked()) {
        const QString codec = ui->lineEdit_encoder_audio->text().trimmed();
        if (!codec.isEmpty()) audioOptions.append(QProcess::splitCommand(QStringLiteral("-c:a ") + codec));
        if (ui->spinBox_bitrate_audio->value() > 0)
            audioOptions << QStringLiteral("-b:a") << QStringLiteral("%1k").arg(ui->spinBox_bitrate_audio->value());
    }
    const QString id = QStringLiteral("video-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    QJsonObject request{
        {"type", "video_upscale"}, {"id", id}, {"source", source}, {"engine", engine}, {"model", model},
        {"scale", ui->doubleSpinBox_ScaleRatio_video->value()},
        {"custom_width", custom ? QJsonValue(resolution.record.value("width").toInt()) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(resolution.record.value("height").toInt()) : QJsonValue()},
        {"denoise", ui->spinBox_DenoiseLevel_video->value()},
        {"tta", waifu ? ui->checkBox_TTA_vulkan->isChecked() : ui->checkBox_TTA_srmd->isChecked()},
        {"gpu", gpu == "auto" ? QJsonValue() : QJsonValue(gpu)},
        {"tile", waifu ? ui->spinBox_TileSize->value() : ui->spinBox_TileSize_srmd->value()},
        {"devices", devices}, {"threads", ui->spinBox_ThreadNum_video_internal->value()},
        {"retry_count", double(qMax<qint64>(0,
            qint64(ui->spinBox_retry->value()) + qint64(ForceRetryCount) - 1))}, {"timeout_ms", timeout},
        {"bitrate_kbps", ui->groupBox_video_settings->isChecked() ? ui->spinBox_bitrate_vid->value() : 0},
        {"aspect", aspect}, {"conversion", conversion},
        {"output_options", QJsonArray::fromStringList(QProcess::splitCommand(video_ReadSettings_OutputVid(QString())))},
        {"audio_output_options", QJsonArray::fromStringList(audioOptions)},
        {"denoise_level", ui->checkBox_AudioDenoise->isChecked()
            ? QJsonValue(ui->doubleSpinBox_AudioDenoiseLevel->value()) : QJsonValue()},
        {"keep_cache", ui->checkBox_KeepVideoCache->isChecked()},
        {"segment_duration", ui->checkBox_ProcessVideoBySegment->isChecked()
            ? QJsonValue(ui->spinBox_SegmentDuration->value()) : QJsonValue()},
        {"delete_original", ui->checkBox_DelOriginal->isChecked()},
        {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
        {"trash_original", QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
        {"trash_replaced", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
        {"output_directory", ui->checkBox_OutPath_isEnabled->isChecked() ? QJsonValue(OutPutFolder_main) : QJsonValue()},
        {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
        {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()}, {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}};
    if (ui->groupBox_FrameInterpolation->isChecked()) {
        request.insert("interpolation", Video_InterpolationSettings());
        request.insert("queue_row", rowNum);
    }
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
        || accepted || output.isEmpty() || !QFileInfo(output).isFile()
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
#endif
