#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "cancellable_request.h"
#include "video_plan_request.h"
#include <QFileInfo>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>

QJsonObject MainWindow::Video_InterpolationSettings() const
{
    // The core owns the engine, model, device and attempt mapping.
    return VideoPlan::interpolation(backendClient, VideoPlan::interpolationValues(ui));
}

// Called on the UI thread after the queue reserves this row.
QJsonObject MainWindow::VideoInterpolationChoices(int row)
{
    return {
        {"kind", "video_interpolation"}, {"row", row},
        {"source", Table_model_video->item(row, 2)->text()}, {"timeout_ms", 3600000},
        {"completion", VideoPlan::completionValues(ui, OutPutFolder_main, ForceRetryCount,
            QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked(),
            QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked())},
        {"interpolation", VideoPlan::interpolationInput(ui, row)},
        {"choices", QJsonObject()}, {"devices", QJsonObject()}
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
    const VideoPlan::Outcome plan = VideoPlan::completion(backendClient,
        VideoPlan::completionValues(ui, OutPutFolder_main, ForceRetryCount,
            QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked(),
            QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()));
    if (!plan.ok()) {
        fail(tr("Invalid video output settings: "), false);
        return 0;
    }
    const QString id = QStringLiteral("video-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const int timeout = 3600000;
    QJsonObject request = plan.request;
    request.insert("type", "process_video_interpolation");
    request.insert("id", id);
    request.insert("source", source);
    request.insert("queue_row", row);
    request.insert("timeout_ms", timeout);
    request.insert("interpolation", Video_InterpolationSettings());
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
        || !data.value("status").isString() || !data.value("output_path").isString() || output.isEmpty()
        || (status != "Finished" && status != "Finished, original file deleted")) {
        fail(tr("The video outcome could not be confirmed; inspect the output before retrying."), false);
        return 0;
    }
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, status);
    emit Send_progressbar_Add();
    return 0;
}
