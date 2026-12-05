#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "cancellable_request.h"
#include "caffe_settings.h"
#include "engine_identity.h"
#include "gif_engine_settings.h"
#include "media_planning_request.h"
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
    if (engineIndex != 0 && engineIndex != 1 && engineIndex != 2 && engineIndex != 3 && engineIndex != 4 && engineIndex != 6) {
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
    const bool cuda = engineIndex == 6;
    const bool caffe = engineIndex == 4;
    const QStringList models2d{"anime_style_art", "anime_style_art_rgb", "cunet", "photo",
        "upconv_7_anime_style_art_rgb", "upconv_7_photo", "upresnet10"};
    const QStringList models3d{"upconv_7_photo", "photo"};
    const bool is2d = ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex() == 0;
    const QStringList &models = is2d ? models2d : models3d;
    const int modelIndex = is2d ? ui->comboBox_Model_2D_Waifu2xCaffe->currentIndex()
                                : ui->comboBox_Model_3D_Waifu2xCaffe->currentIndex();
    const QStringList modes{"cpu", "gpu", "cudnn"};
    const int modeIndex = ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex();
    const QJsonObject caffeSettings = caffe ? CaffeSettings::read(ui) : QJsonObject();
    if (caffe && (caffeSettings.isEmpty() || modelIndex < 0
        || modelIndex >= models.size() || modeIndex < 0 || modeIndex >= modes.size())) {
        fail(tr("Invalid or unsupported Caffe video settings."), false);
        return 0;
    }
    const bool converter = engineIndex == 1;
    const bool anime = engineIndex == 2;
    const QJsonObject animeSettings = anime
        ? GifEngineSettings::read(ui, 3,
              EngineIdentity::resolve(backendClient, QStringLiteral("gif"), 3))
        : QJsonObject();
    if (anime && animeSettings.isEmpty()) {
        fail(tr("Invalid Anime4K device settings."), false);
        return 0;
    }
    const EngineIdentity::Record identity =
        EngineIdentity::resolve(backendClient, QStringLiteral("video"), engineIndex);
    if (!identity.isValid()) {
        fail(tr("The selected video engine is unavailable."), false);
        return 0;
    }
    const QString engine = identity.engine;
    const QString model = waifu
        ? (ui->comboBox_model_vulkan->currentIndex() == 1 ? QStringLiteral("waifu2x-cunet")
           : ui->comboBox_ImageStyle->currentIndex() == 0 ? QStringLiteral("waifu2x-upconv-anime")
                                                          : QStringLiteral("waifu2x-upconv-photo"))
        : caffe ? models.value(modelIndex) : identity.model;
    const bool multi = waifu
        ? ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked()
            && ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex() == 0
        : converter ? ui->checkBox_MultiGPU_Waifu2xConverter->isChecked()
        : anime ? !animeSettings.value("devices").toArray().isEmpty()
        : !cuda && !caffe && ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked();
    QJsonArray devices;
    if (multi && anime) {
        QString text = ui->lineEdit_GPUs_Anime4k->text().trimmed();
        text.remove(" ").remove(QStringLiteral("　"));
        QStringList entries = text.split(':', Qt::SkipEmptyParts);
        entries.removeDuplicates();
        for (const QString &entry : entries) {
            const QStringList pair = entry.split(',');
            bool platformOk = false, deviceOk = false;
            if (pair.size() != 2) {
                fail(tr("Invalid Anime4K device settings."), false);
                return 0;
            }
            const uint platform = pair.at(0).toUInt(&platformOk);
            const uint device = pair.at(1).toUInt(&deviceOk);
            if (!platformOk || !deviceOk) {
                fail(tr("Invalid Anime4K device settings."), false);
                return 0;
            }
            devices.append(QJsonObject{{"id", QString::number(platform)}, {"tile", double(device)}});
        }
        if (devices.isEmpty()) {
            fail(tr("No Anime4K device is configured."), false);
            return 0;
        }
    } else if (multi) {
        QMutex *mutex = waifu ? &MultiGPU_QMutex_Waifu2xNCNNVulkan
            : converter ? &MultiGPU_QMutex_Waifu2xConverter : &MultiGPU_QMutex_SrmdNcnnVulkan;
        QMutexLocker lock(mutex);
        const auto &entries = waifu ? GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan
            : converter ? GPUIDs_List_MultiGPU_Waifu2xConverter : GPUIDs_List_MultiGPU_SrmdNcnnVulkan;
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
    const QString gpu = cuda || caffe ? QString() : waifu ? ui->comboBox_GPUID->currentText()
        : converter ? ui->comboBox_TargetProcessor_converter->currentText()
        : anime ? QStringLiteral("auto") : ui->comboBox_GPUID_srmd->currentText();
    bool validProcessor = false;
    const uint processor = gpu.toUInt(&validProcessor);
    if (converter && gpu != QStringLiteral("auto") && !validProcessor) {
        fail(tr("Invalid Converter processor."), false);
        return 0;
    }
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
    QString outputDiagnostic;
    const QJsonArray outputOptions = MediaPlanning::videoOutputOptions(backendClient, {
        {"enabled", ui->groupBox_video_settings->isChecked()},
        {"video_encoder", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_encoder_vid->text().trimmed()))},
        {"audio_encoder", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_encoder_audio->text().trimmed()))},
        {"audio_present", false},
        {"audio_bitrate_kbps", ui->spinBox_bitrate_audio->value()},
        {"pixel_format", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_pixformat->text().trimmed()))},
        {"extra_options", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_ExCommand_output->text().trimmed()))}}, &outputDiagnostic);
    QString retryDiagnostic;
    const QJsonObject retry = MediaPlanning::retryCount(backendClient, ui->spinBox_retry->value(),
        ForceRetryCount, &retryDiagnostic);
    if (outputOptions.isEmpty() || retry.isEmpty()) {
        fail(tr("Invalid video output settings: ")
            + (outputDiagnostic.isEmpty() ? retryDiagnostic : outputDiagnostic), false);
        return 0;
    }
    const QString id = QStringLiteral("video-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    QJsonObject request{
        {"type", "video_upscale"}, {"id", id}, {"source", source}, {"engine", engine}, {"model", model},
        {"scale", ui->doubleSpinBox_ScaleRatio_video->value()},
        {"custom_width", custom ? QJsonValue(resolution.record.value("width").toInt()) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(resolution.record.value("height").toInt()) : QJsonValue()},
        {"denoise", ui->spinBox_DenoiseLevel_video->value()},
        {"tta", cuda ? false : caffe ? ui->checkBox_TTA_Waifu2xCaffe->isChecked()
            : waifu ? ui->checkBox_TTA_vulkan->isChecked() : converter ? ui->checkBox_TTA_converter->isChecked() : ui->checkBox_TTA_srmd->isChecked()},
        {"gpu", gpu.isEmpty() || gpu == "auto" ? QJsonValue() : QJsonValue(gpu)},
        {"tile", cuda || caffe ? 0 : waifu ? ui->spinBox_TileSize->value()
            : converter ? ui->spinBox_BlockSize_converter->value() : ui->spinBox_TileSize_srmd->value()},
        {"devices", devices}, {"threads", ui->spinBox_ThreadNum_video_internal->value()},
        {"retry_count", retry.value("retry_count")}, {"timeout_ms", timeout},
        {"bitrate_kbps", ui->groupBox_video_settings->isChecked() ? ui->spinBox_bitrate_vid->value() : 0},
        {"aspect", aspect}, {"conversion", conversion},
        {"output_options", outputOptions},
        {"audio_output_options", QJsonArray()},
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
    if (caffe) request.insert("caffe", caffeSettings);
    if (converter) {
        request.insert("converter", QJsonObject{
            {"processor", gpu == QStringLiteral("auto") ? QJsonValue() : QJsonValue(double(processor))},
            {"block_size", ui->spinBox_BlockSize_converter->value()},
            {"disable_gpu", ui->checkBox_DisableGPU_converter->isChecked()},
            {"force_opencl", ui->checkBox_ForceOpenCL_converter->isChecked()},
            {"tta", ui->checkBox_TTA_converter->isChecked()}});
    }
    if (anime) request.insert("anime", animeSettings.value("anime"));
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
