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

QJsonObject MainWindow::Video_InterpolationSettings() const
{
    const int index = ui->comboBox_Engine_VFI->currentIndex();
    const EngineIdentity::Record identity =
        EngineIdentity::resolve(backendClient, QStringLiteral("frame_interpolation"), index);
    const QString engine = identity.engine;
    // RIFE and IFRNet take the model chosen by the user; CAIN and DAIN fix it.
    const QString model = index == 3 ? ui->comboBox_Model_IFRNet->currentText().trimmed()
        : index == 0 ? ui->comboBox_Model_VFI->currentText().trimmed()
        : identity.model;
    QStringList ids;
    if (ui->checkBox_MultiGPU_VFI->isChecked()) {
        QString text = ui->lineEdit_MultiGPU_IDs_VFI->text().trimmed();
        text.replace("，", ",").remove(" ").remove("　");
        ids = text.split(",", Qt::SkipEmptyParts);
        ids.removeDuplicates();
    }
    const QString gpu = ui->comboBox_GPUID_VFI->currentText().trimmed();
    const bool autoAdjust = ui->checkBox_AutoAdjustNumOfThreads_VFI->isChecked();
    const bool multiThread = ui->checkBox_MultiThread_VFI->isChecked();
    return QJsonObject{
        {"engine", engine}, {"model", model},
        {"fps_multiple", ui->spinBox_MultipleOfFPS_VFI->value()},
        {"after_scale", ui->checkBox_VfiAfterScale_VFI->isChecked()},
        {"tta", ui->checkBox_TTA_VFI->isChecked()},
        {"uhd", ui->checkBox_UHD_VFI->isChecked()},
        {"gpu", ui->checkBox_MultiGPU_VFI->isChecked() || gpu.compare("auto", Qt::CaseInsensitive) == 0
            ? QJsonValue() : QJsonValue(gpu)},
        {"gpu_ids", QJsonArray::fromStringList(ids)},
        {"multi_gpu", ui->checkBox_MultiGPU_VFI->isChecked()},
        {"multi_thread", multiThread},
        {"threads", ui->spinBox_NumOfThreads_VFI->value()},
        {"auto_adjust_threads", autoAdjust},
        {"tile", ui->spinBox_TileSize_VFI->value()},
        // The core raises the attempt count for automatic multi-threaded passes.
        {"attempts", ui->spinBox_retry->value()}
    };
}

int MainWindow::Video_Interpolation(int row)
{
    CurrentFileProgressScope progressScope(this);
    const QString source = Table_model_video->item(row, 2)->text();
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, "Processing");
    const auto fail = [this, row](const QString &message, bool interrupted) {
        if (!message.isEmpty()) emit Send_TextBrowser_NewMessage(message);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, interrupted ? "Interrupted" : "Failed");
        if (!interrupted) emit Send_progressbar_Add();
    };
    if (!backendClient) { fail(tr("The video backend is unavailable."), false); return 0; }
    const bool videoSettings = ui->groupBox_video_settings->isChecked();
    const QJsonObject conversion{
        {"enabled", videoSettings}, {"ignore_frame_rate_mode", ui->checkBox_IgnoreFrameRateMode->isChecked()},
        {"video_copy", ui->checkBox_vcodec_copy_2mp4->isChecked()},
        {"audio_copy", ui->checkBox_acodec_copy_2mp4->isChecked()},
        {"video_bitrate_kbps", ui->spinBox_bitrate_vid_2mp4->value()},
        {"audio_bitrate_kbps", ui->spinBox_bitrate_audio_2mp4->value()},
        {"extra_options", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_ExCommand_2mp4->text().trimmed()))}
    };
    QString outputDiagnostic;
    const QJsonArray outputOptions = MediaPlanning::videoOutputOptions(backendClient, {
        {"enabled", videoSettings},
        {"video_encoder", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_encoder_vid->text().trimmed()))},
        {"audio_encoder", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_encoder_audio->text().trimmed()))},
        {"audio_present", false},
        {"audio_bitrate_kbps", ui->spinBox_bitrate_audio->value()},
        {"pixel_format", QJsonArray::fromStringList(QProcess::splitCommand(ui->lineEdit_pixformat->text().trimmed()))},
        {"extra_options", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_ExCommand_output->text().trimmed()))}}, &outputDiagnostic);
    if (outputOptions.isEmpty()) {
        fail(tr("Invalid video output settings: ") + outputDiagnostic, false);
        return 0;
    }
    const QString id = QStringLiteral("video-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    const QJsonObject request{
        {"type", "process_video_interpolation"}, {"id", id}, {"source", source}, {"queue_row", row},
        {"interpolation", Video_InterpolationSettings()}, {"timeout_ms", timeout},
        {"bitrate_kbps", videoSettings ? ui->spinBox_bitrate_vid->value() : 0},
        {"conversion", conversion},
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
        {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()},
        {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}
    };
    bool accepted = false, showing = false, progressWarning = false, uhdReported = false;
    QString shownStage;
    int shownTotal = -1;
    const bool showProgress = ui->checkBox_ShowInterPro->isChecked();
    const QJsonObject response = CancellableRequest::run(backendClient, request, timeout + 5000, id,
        [this] { return waifu2x_STOP || QProcess_stop; }, nullptr, &accepted,
        [this, id, source, showProgress, &showing, &shownStage, &shownTotal, &progressWarning, &uhdReported] {
            if ((!showProgress && uhdReported) || waifu2x_STOP || QProcess_stop) return;
            const QString pollId = QStringLiteral("video-progress-") + id;
            const QJsonObject reply = backendClient->runRequestBlocking({
                {"type", "video_job_progress"}, {"id", pollId}, {"target_id", id}}, 1000);
            if (waifu2x_STOP || QProcess_stop) return;
            if (reply.value("id").toString() != pollId || !reply.value("ok").toBool()
                || reply.value("event").toString() != "video_job_progress") {
                if (showProgress && !progressWarning) emit Send_TextBrowser_NewMessage(tr("Live video progress is temporarily unavailable."));
                progressWarning = true;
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
            if (phase.isEmpty() || !data.value("completed").isDouble() || !data.value("total").isDouble()) return;
            const double done = data.value("completed").toDouble(-1), total = data.value("total").toDouble(-1);
            if (!std::isfinite(done) || !std::isfinite(total) || done < 0 || total < 0 || (total > 0 && done > total)) return;
            const int pass = data.value("pass").toInt(-1), passes = data.value("passes").toInt(-1);
            const int attempt = data.value("attempt").toInt(-1), segment = data.value("segment_start_seconds").toInt(-1);
            const QString stage = QStringLiteral("%1/%2/%3/%4/%5").arg(phase, units).arg(pass).arg(attempt).arg(segment);
            const bool countable = units == "frames" || units == "seconds";
            const double maximum = double(std::numeric_limits<int>::max());
            const int range = total > maximum ? 10000 : int(total);
            if (stage != shownStage || (countable && (!showing || shownTotal != range)) || (!countable && showing)) {
                if (showing) ReportCurrentFileStop();
                showing = countable;
                QString label;
                if (phase == "interpolating") label = tr("Interpolating frames");
                else if (phase == "extracting") label = tr("Extracting frames");
                else if (phase == "segment_assembly") label = tr("Assembling segment");
                else if (phase == "assembling") label = tr("Assembling video");
                else if (phase == "audio") label = tr("Preparing audio");
                else label = tr("Preparing video");
                if (pass >= 0 && passes > 0) label += tr(" (pass %1 of %2)").arg(pass + 1).arg(passes);
                if (attempt > 1) label += tr(" (attempt %1)").arg(attempt);
                if (segment >= 0) label += tr(" (from %1 s)").arg(segment);
                if (countable && total == 0) label += tr(" (total unknown)");
                if (showing) ReportCurrentFileStart(QFileInfo(source).fileName() + " - " + label, range);
                else emit Send_TextBrowser_NewMessage(label + " [" + source + "]");
                shownStage = stage;
                shownTotal = range;
            }
            if (showing) ReportCurrentFileSet(total > maximum
                ? int(std::min(10000.0, done / total * 10000.0)) : int(std::min(done, maximum)));
        });
    if (showing) ReportCurrentFileStop();
    const QJsonObject data = response.value("data").toObject();
    if (!uhdReported && data.value("automatic_uhd").toBool())
        emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
    const QString status = data.value("status").toString(), output = data.value("output_path").toString();
    const QString warning = data.value("warning").toString(), cache = data.value("cache_path").toString();
    const QString recovery = data.value("recovery").toString();
    const QString audioWarning = data.value("audio_warning").toString();
    const QString recoveryWorkspace = data.value("recovery_workspace").toString();
    const QString recoveryNotice = data.value("recovery_notice").toString();
    if (!audioWarning.isEmpty()) emit Send_TextBrowser_NewMessage(audioWarning);
    if (!warning.isEmpty()) emit Send_TextBrowser_NewMessage(warning);
    if (!cache.isEmpty()) emit Send_TextBrowser_NewMessage(tr("Video cache retained at: ") + cache);
    if (!recoveryWorkspace.isEmpty() && recoveryWorkspace != cache)
        emit Send_TextBrowser_NewMessage(tr("Video recovery data retained at: ") + recoveryWorkspace);
    if (!recoveryNotice.isEmpty()) emit Send_TextBrowser_NewMessage(recoveryNotice);
    if (!recovery.isEmpty()) emit Send_TextBrowser_NewMessage(tr("Video recovery path reported: ") + recovery);
    for (const QJsonValue &value : data.value("previous_outputs").toArray())
        if (value.isString() && !value.toString().isEmpty())
            emit Send_TextBrowser_NewMessage(tr("Previous output path reported: ") + value.toString());
    QString diagnostic = data.value("message").toString();
    if (diagnostic.isEmpty()) diagnostic = data.value("diagnostic").toString();
    if (response.value("id").toString() != id) {
        if (diagnostic.isEmpty()) diagnostic = tr("The backend did not return a terminal result.");
        const bool stopped = waifu2x_STOP || QProcess_stop;
        fail((stopped ? tr("Video processing was interrupted: ")
                      : tr("Video outcome and cleanup could not be confirmed: ")) + diagnostic, stopped);
        return 0;
    }
    if (!response.value("ok").toBool()) {
        if (diagnostic.isEmpty()) diagnostic = tr("Video processing failed.");
        if (accepted) emit Send_TextBrowser_NewMessage(tr("Stop was accepted; see the diagnostic for cleanup and retained data."));
        fail(diagnostic, accepted);
        return 0;
    }
    if (response.value("event").toString() != "video_interpolation_result" || accepted
        || output.isEmpty() || !QFileInfo(output).isFile()
        || (status != "Finished" && status != "Finished, original file deleted")) {
        fail(tr("The video outcome could not be confirmed; inspect the output before retrying."), false);
        return 0;
    }
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, status);
    emit Send_progressbar_Add();
    return 0;
}
