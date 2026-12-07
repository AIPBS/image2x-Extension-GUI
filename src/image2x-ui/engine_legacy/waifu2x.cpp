/*
    Copyright (C) 2021  Aaron Feng
    Copyright (C) 2026 AIPEAC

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

#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "engine_identity.h"
#include "gif_engine_settings.h"
#include "queue_startup.h"
#include <QPointer>
#include <QUuid>
#include <QHash>
#include <functional>
#include <memory>
#include <cmath>
#include <limits>

static QJsonObject queueDriverRequest(BackendClient *backend, QJsonObject request, int timeoutMs = 3000,
                                      const std::atomic_bool *abort = nullptr)
{
    request.insert(QStringLiteral("type"), QStringLiteral("queue_driver"));
    request.insert(QStringLiteral("id"), QStringLiteral("queue-driver"));
    return backend->runRequestBlocking(request, timeoutMs, nullptr, abort);
}

namespace {

// The queue reports these codes; the text stays here so translations keep working.
using RuntimeGuidance = std::function<QString(const QString &engine)>;

QStringList apngUnavailableNotice(const QJsonObject &event, const RuntimeGuidance &guidance)
{
    const QString engine = event.value(QStringLiteral("engine")).toString();
    QStringList messages{MainWindow::tr(
        "The selected APNG backend, runtime or model is unavailable: %1 / %2")
        .arg(engine, event.value(QStringLiteral("model")).toString())};
    if (event.value(QStringLiteral("runtime_unavailable")).toBool())
    {
        const QString text = guidance(engine);
        if (!text.isEmpty()) messages.append(text);
    }
    return messages;
}

QStringList apngInspectNotice(const QJsonObject &, const RuntimeGuidance &)
{
    return {MainWindow::tr("Unable to inspect APNG format.")};
}

QStringList customResolutionNotice(const QJsonObject &event, const RuntimeGuidance &)
{
    return {MainWindow::tr("Unable to inspect custom resolution: ")
        + event.value(QStringLiteral("detail")).toString()};
}

QStringList imageResolutionNotice(const QJsonObject &event, const RuntimeGuidance &)
{
    return {MainWindow::tr("ERROR! Unable to read the resolution of the image. [")
        + event.value(QStringLiteral("path")).toString() + QStringLiteral("]")};
}

QStringList videoResolutionNotice(const QJsonObject &event, const RuntimeGuidance &)
{
    return {QStringLiteral("Warning! Unable to read the resolution of [")
        + event.value(QStringLiteral("path")).toString()
        + QStringLiteral("]. This file will only be scaled to ")
        + QString::number(event.value(QStringLiteral("ratio")).toInt(), 10)
        + QStringLiteral("X.")};
}

QStringList sourceDimensionsNotice(const QJsonObject &event, const RuntimeGuidance &)
{
    return {MainWindow::tr("Unable to read source dimensions: ")
        + event.value(QStringLiteral("path")).toString()};
}

QStringList temporarySetNotice(const QJsonObject &event, const RuntimeGuidance &)
{
    return {MainWindow::tr("Unable to set temporary resolution: ")
        + event.value(QStringLiteral("detail")).toString()};
}

QStringList temporaryRemoveNotice(const QJsonObject &event, const RuntimeGuidance &)
{
    return {MainWindow::tr("Unable to remove temporary resolution: ")
        + event.value(QStringLiteral("detail")).toString()};
}

QStringList unknownImageEngineNotice(const QJsonObject &, const RuntimeGuidance &)
{
    return {MainWindow::tr("Unknown image engine.")};
}

QStringList videoEngineNotice(const QJsonObject &, const RuntimeGuidance &)
{
    return {MainWindow::tr("The selected Linux video engine is unavailable.")};
}

QStringList videoProbeNotice(const QJsonObject &event, const RuntimeGuidance &)
{
    return {event.value(QStringLiteral("detail")).toString()};
}

struct NoticeRenderer
{
    const char *code;
    QStringList (*render)(const QJsonObject &event, const RuntimeGuidance &guidance);
};
const QList<NoticeRenderer> &noticeRenderers()
{
    static const QList<NoticeRenderer> renderers{
        {"apng_unavailable", apngUnavailableNotice},
        {"apng_inspect", apngInspectNotice},
        {"custom_resolution_inspect", customResolutionNotice},
        {"image_resolution_unreadable", imageResolutionNotice},
        {"video_resolution_unreadable", videoResolutionNotice},
        {"source_dimensions_unreadable", sourceDimensionsNotice},
        {"temporary_resolution_set_failed", temporarySetNotice},
        {"temporary_resolution_remove_failed", temporaryRemoveNotice},
        {"unknown_image_engine", unknownImageEngineNotice},
        {"video_engine_unavailable", videoEngineNotice},
        {"video_probe_failed", videoProbeNotice},
    };
    return renderers;
}

// The dialog text of one refused start, then the line the text browser shows.
QStringList startIssueText(const QJsonObject &issue)
{
    const QString code = issue.value(QStringLiteral("code")).toString();
    if (code == QLatin1String("empty_output_path"))
        return {MainWindow::tr("Output path is empty."),
                MainWindow::tr("Output path is empty.")};
    if (code == QLatin1String("invalid_output_path"))
        return {
            MainWindow::tr(
                "Invalid output path.\n\nOr do not have sufficient permissions to write files to the output path, you might need to grant administrator permissions to this software."),
            MainWindow::tr("Invalid output path.")};
    if (code == QLatin1String("empty_file_list"))
        return {MainWindow::tr("Unable to start processing files: The file list is empty."),
                QString()};
    // A refusal this owner does not know still names itself instead of staying silent.
    return {MainWindow::tr("Unable to start file queue: ") + code, QString()};
}

}
/*
开始处理文件的按钮
*/
void MainWindow::on_pushButton_Start_clicked()
{
    const quint64 epoch = ++queueEpoch;
    const QList<QStandardItemModel *> queueModels{Table_model_image, Table_model_gif, Table_model_video};
    const QJsonObject snapshot = QueueStartup::capture(this, ui, queueModels);
    queueBackendLost.store(false);
    waifu2x_STOP = false;
    queueRunAbort = std::make_shared<std::atomic_bool>(false);
    const auto abort = queueRunAbort;
    queueActive.store(true);
    queueStarting = true;
    ui->groupBox_FileList->setEnabled(false);
    ui->groupBox_Engine->setEnabled(false);
    setAcceptDrops(false);
    pushButton_Start_setEnabled_self(0);
    pushButton_Stop_setEnabled_self(1);
    auto *watcher = new QFutureWatcher<QJsonObject>();
    const QPointer<MainWindow> owner(this);
    connect(watcher, &QFutureWatcher<QJsonObject>::finished, watcher,
        [owner, watcher, snapshot, epoch, abort] {
            const QJsonObject result = watcher->result();
            watcher->deleteLater();
            if (owner) owner->FinishQueueStartup(snapshot, result, epoch, abort);
        });
    queueStartupFuture = QueueStartup::begin(backendClient, snapshot, QString::number(epoch), abort);
    watcher->setFuture(queueStartupFuture);
}

void MainWindow::FinishQueueStartup(const QJsonObject &snapshot, const QJsonObject &result,
                                    quint64 epoch, std::shared_ptr<std::atomic_bool> abort)
{
    if (queueEpoch.load() != epoch || queueBackendLost.load() || isAlreadyClosed) return;
    queueStarting = false;
    ui->groupBox_FileList->setEnabled(true);
    ui->groupBox_Engine->setEnabled(true);
    const auto failStart = [this, abort] {
        abort->store(true);
        queueActive.store(false);
        setAcceptDrops(true);
        pushButton_Start_setEnabled_self(1);
        pushButton_Stop_setEnabled_self(0);
    };
    const auto discard = [this, epoch] {
        QtConcurrent::run([this, epoch] {
            backendClient->runRequestBlocking({
                {"type", "queue_driver"}, {"id", "queue-discard"},
                {"action", "discard"}, {"target_queue_id", QString::number(epoch)}}, 30000);
        });
    };
    if (result.value("cancelled").toBool() || abort->load()) {
        if (!result.value("cancelled").toBool()) discard();
        failStart();
        emit Send_TextBrowser_NewMessage(tr("Processing of files has stopped."));
        return;
    }
    if (result.contains("error")) {
        failStart();
        emit Send_TextBrowser_NewMessage(tr("Unable to start file queue: ") + result.value("error").toString());
        return;
    }
    const QList<QStandardItemModel *> queueModels{Table_model_image, Table_model_gif, Table_model_video};
    const QJsonArray statuses = snapshot.value("queue").toObject().value("statuses").toArray();
    const QJsonObject planResponse = result.value("queue_response").toObject();
    const QJsonObject plan = planResponse.value(QStringLiteral("data")).toObject();
    const QJsonArray phases = plan.value(QStringLiteral("phases")).toArray();
    if (!planResponse.value(QStringLiteral("ok")).toBool())
    {
        failStart();
        emit Send_TextBrowser_NewMessage(tr("Unable to start file queue: ")
            + plan.value(QStringLiteral("message")).toString());
        return;
    }
    // The core refuses a start with its reasons in display order; the first one is shown.
    const QJsonArray issues = plan.value(QStringLiteral("issues")).toArray();
    if (!issues.isEmpty())
    {
        failStart();
        const QStringList texts = startIssueText(issues.first().toObject());
        QMessageBox *message = new QMessageBox();
        message->setWindowTitle(tr("Error"));
        message->setText(texts.first());
        message->setIcon(QMessageBox::Warning);
        message->setModal(true);
        message->show();
        if (!texts.at(1).isEmpty()) emit Send_TextBrowser_NewMessage(texts.at(1));
        return;
    }
    if (!plan.value(QStringLiteral("initial_count")).isDouble()
        || plan.value(QStringLiteral("progress_max")).toInt(-1) != statuses.size()
        || phases.size() != 3 || result.value("invalid_work_list").toBool())
    {
        discard();
        failStart();
        emit Send_TextBrowser_NewMessage(tr("Unable to start file queue: ")
            + plan.value(QStringLiteral("message")).toString());
        return;
    }
    // The output directory is stored exactly as the core normalised it.
    if (plan.value(QStringLiteral("output_directory")).isString())
        OutPutFolder_main = plan.value(QStringLiteral("output_directory")).toString();
    for (int phase = 0; phase < 3; ++phase)
    {
        if (!phases.at(phase).isArray()
            || phases.at(phase).toArray().size() != queueModels.at(phase)->rowCount())
        {
            discard();
            failStart();
            emit Send_TextBrowser_NewMessage(tr("Unable to start file queue: invalid work list."));
            return;
        }
        queuePhases[phase] = phases.at(phase).toArray();
    }
    queueProgressMax = plan.value(QStringLiteral("progress_max")).toInt();
    const bool noEligibleFiles = plan.value(QStringLiteral("initial_count")).toInt() == 0;
    const QJsonObject preflight = result.value("preflight_response").toObject();
    const QJsonObject preflightData = preflight.value("data").toObject();
    if (result.value("scan_failed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect APNG format."));
    if (!preflight.value("ok").toBool()
        || preflight.value("event").toString() != QStringLiteral("runtime_preflight")
        || !preflightData.value("allowed").isBool()
        || !preflightData.value("allowed").toBool()) {
        discard();
        failStart();
        QString message = preflightData.value("message").toString();
        if (message.isEmpty()) message = tr("The runtime preflight could not be completed.");
        emit Send_TextBrowser_NewMessage(message);
        QMessageBox::warning(this, preflightData.value("title").toString(tr("Linux runtime missing")), message);
        return;
    }
    if(noEligibleFiles)
    {
        failStart();
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("Unable to start processing files: All files in Files list are Finished or Deleted.\n\nTip: You can enable [Re-process finished files] if you wanna re-process finished files."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
        return;
    }
    //正式开始处理列表内的文件
    const QJsonArray waiting = plan.value("statuses").toArray();
    bool validWaiting = waiting.size() == statuses.size();
    for (const QJsonValue &status : waiting) validWaiting = validWaiting && status.isString();
    if (!validWaiting) {
        discard();
        failStart();
        emit Send_TextBrowser_NewMessage(tr("Unable to reset file queue: invalid response."));
        return;
    }
    {
        QMutexLocker lock(&QMutex_Table_ChangeAllStatusToWaiting);
        ui_tableViews_setUpdatesEnabled(false);
        int index = 0;
        for (QStandardItemModel *model : queueModels) {
            for (int row = 0; row < model->rowCount(); ++row)
                model->setItem(row, 1, new QStandardItem(waiting.at(index++).toString()));
        }
        ui_tableViews_setUpdatesEnabled(true);
    }
    //============== 判断是否需要隐藏ETA和剩余时间 ================
    if(Table_model_gif->rowCount()!=0||Table_model_video->rowCount()!=0)
    {
        ui->label_TimeRemain->setVisible(0);
        ui->label_ETA->setVisible(0);
    }
    else
    {
        ui->label_TimeRemain->setVisible(1);
        ui->label_ETA->setVisible(1);
    }
    //============== 数值初始化 ==================
    {
        QMutexLocker lock(&queueRowsMutex);
        queueStartedRows.clear();
    }
    backendClient->setImageJobsStopped(false);
    Progressbar_MaxVal = 0;





    isForceRetryClicked=false;
    ForceRetryCount=1;
    isForceRetryEnabled = plan.value(QStringLiteral("force_retry")).toBool();
    isSuccessiveFailuresDetected_VFI=false;
    //============== 界面初始化 ======================
    ui->checkBox_EnableVFI_Home->setEnabled(0);
    ui->checkBox_FrameInterpolationOnly_Video->setEnabled(0);
    ui->groupBox_FrameInterpolation->setEnabled(0);
    ui->pushButton_BrowserFile->setEnabled(0);
    ui->comboBox_ImageSaveFormat->setEnabled(0);
    ui->spinBox_ImageQualityLevel->setEnabled(0);
    emit Send_Table_EnableSorting(0);//启用文件列表的排序功能
    RemoveFile_FilesList_QAction_FileList->setEnabled(0);
    Apply_CustRes_QAction_FileList->setEnabled(0);
    Cancel_CustRes_QAction_FileList->setEnabled(0);
    this->setAcceptDrops(0);//禁止drop file
    pushButton_Stop_setEnabled_self(1);//启用stop button
    pushButton_Start_setEnabled_self(0);//禁用start button
    OutputSettingsArea_setEnabled(false);
    ui->pushButton_ClearList->setEnabled(0);
    ui->pushButton_RemoveItem->setEnabled(0);
    // The GIF selector is a child of this group, so its routing identity stays fixed.
    ui->groupBox_Engine->setEnabled(0);
    ui->groupBox_ScaleRaton_DenoiseLevel->setEnabled(0);
    ui->checkBox_OptGIF->setEnabled(0);
    ui->checkBox_DelOriginal->setEnabled(0);
    ui->checkBox_ReProcFinFiles->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_ReadFileList->setEnabled(0);
    progressbar_clear();
    ui->label_TimeCost->setText(tr("Time taken:NULL"));
    ui->label_ETA->setText(tr("ETA:NULL"));
    ui->label_TimeRemain->setText(tr("Time remaining:NULL"));
    ui->groupBox_video_settings->setEnabled(0);
    QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setEnabled(0);
    ui->pushButton_ForceRetry->setVisible(1);
    ui->checkBox_AutoDetectAlphaChannel->setEnabled(0);
    ui->groupBox_AudioDenoise->setEnabled(0);
    ui->checkBox_ProcessVideoBySegment->setEnabled(0);
    ui->spinBox_SegmentDuration->setEnabled(0);
    ui->comboBox_ImageStyle->setEnabled(0);
    ui->checkBox_PreProcessImage->setEnabled(0);
    ui->checkBox_AlwaysPreProcessAlphaPNG->setEnabled(0);
    const QString capturedAnime = snapshot.value("animation").toObject()
        .value("device_choices").toObject().value("anime_device_text").toString();
    if (ui->lineEdit_GPUs_Anime4k->text() == capturedAnime && result.value("anime_device_text").isString())
        ui->lineEdit_GPUs_Anime4k->setText(result.value("anime_device_text").toString());
    on_lineEdit_MultiGPUInfo_Waifu2xCaffe_editingFinished();
    ui->checkBox_ReplaceOriginalFile->setEnabled(0);
    ui->groupBox_CustRes->setEnabled(0);
    ui->checkBox_DisableResize_gif->setEnabled(0);
    //==========
    TimeCost=0;
    TimeCostTimer->start(1000);
    emit Send_TextBrowser_NewMessage(tr("Start processing files."));
    //==========
    ui->comboBox_ImageStyle_Waifu2xCaffe->setEnabled(0);
    //==========
    Waifu2xMain = QtConcurrent::run(this, &MainWindow::Waifu2xMainThread, queueEpoch.load(), queueRunAbort);
}
/*
主调度线程
*/
int MainWindow::Waifu2xMainThread(quint64 epoch, std::shared_ptr<std::atomic_bool> abort)
{
    if (queueEpoch.load() != epoch) return 0;
    //在table中的状态修改完成前一直block,防止偶发的多线程错误
    QMutex_Table_ChangeAllStatusToWaiting.lock();
    QMutex_Table_ChangeAllStatusToWaiting.unlock();
    //=======================
    Progressbar_MaxVal = queueProgressMax;
    emit Send_PrograssBar_Range_min_max(0, Progressbar_MaxVal);
    auto resetQueue = [&]() {
        const QJsonObject reset = queueDriverRequest(backendClient,
            {{QStringLiteral("action"), QStringLiteral("reset")}}, 2147483647, abort.get());
        if (!reset.value(QStringLiteral("ok")).toBool())
            emit Send_TextBrowser_NewMessage(tr("Unable to reset file queue: ")
                + reset.value(QStringLiteral("data")).toObject()
                      .value(QStringLiteral("message")).toString());
    };
    auto abortQueue = [&]() {
        if (queueEpoch.load() != epoch) return;
        resetQueue();
        QMetaObject::invokeMethod(this, [this, epoch] {
            if (queueEpoch.load() == epoch) Waifu2x_Finished_manual();
        }, Qt::QueuedConnection);
    };
    auto applyStatus = [this, epoch](const QJsonObject &event) {
        QMetaObject::invokeMethod(this, [this, event, epoch] {
        if (queueEpoch.load() != epoch) return;
        const int phase = event.value(QStringLiteral("phase")).toInt();
        const int row = event.value(QStringLiteral("row")).toInt();
        const QString status = event.value(QStringLiteral("status")).toString();
        if (!status.isEmpty())
        {
            if (phase == 0) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(row, status);
            else if (phase == 1) emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(row, status);
            else emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, status);
        }
        const QString diagnostic = event.value(QStringLiteral("diagnostic")).toString();
        if (!diagnostic.isEmpty())
        {
            const QStandardItemModel *model = phase == 0 ? Table_model_image
                : phase == 1 ? Table_model_gif : Table_model_video;
            const QStandardItem *item = model->item(row, 2);
            emit Send_TextBrowser_NewMessage(tr("Unable to access the source folder: ")
                + (item ? item->text() : QString()) + QStringLiteral(" ") + diagnostic);
        }
        if (event.value(QStringLiteral("progress")).toBool()) emit Send_progressbar_Add();
        }, Qt::QueuedConnection);
    };
    auto applyNotice = [this](const QJsonObject &event) {
        const RuntimeGuidance guidance = [this](const QString &engine) {
            return EngineRuntimeGuidance(engine);
        };
        const QString code = event.value(QStringLiteral("code")).toString();
        for (const NoticeRenderer &renderer : noticeRenderers())
        {
            if (code != QLatin1String(renderer.code)) continue;
            for (const QString &message : renderer.render(event, guidance))
                emit Send_TextBrowser_NewMessage(message);
            return true;
        }
        return false;
    };
    CurrentFileProgressScope progressScope(this);
    QJsonObject activeJob;
    QString activeName;
    QString activeSource;
    QString shownStage;
    QString reportedStage;
    bool showProgress = false;
    bool showingProgress = false;
    bool uhdReported = false;
    bool progressWarning = false;
    int shownTotal = -1;
    qint64 shownVideoSeconds = -1;
    qint64 shownVideoDuration = -1;
    int queuePhase = 0;
    QHash<quint64, bool> progressChoices;
    while (true)
    {
        if (queueBackendLost.load() || queueEpoch.load() != epoch) return 0;
        QJsonObject animation;
        if (queuePhase < 2 && !waifu2x_STOP.load() && !QProcess_stop.load()) {
            QMetaObject::invokeMethod(this, [&] {
                if (queueEpoch.load() != epoch) return;
                animation = QueueAnimationSnapshot();
            }, Qt::BlockingQueuedConnection);
            if (queueEpoch.load() != epoch) return 0;
        }
        const QJsonObject response = queueDriverRequest(backendClient, {
            {QStringLiteral("action"), QStringLiteral("advance")},
            {QStringLiteral("stop"), waifu2x_STOP.load() || QProcess_stop.load()},
            {QStringLiteral("animation"), animation.isEmpty() ? QJsonValue() : QJsonValue(animation)}
        }, 3605000, abort.get());
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        if (queueEpoch.load() != epoch) return 0;
        if (!response.value(QStringLiteral("ok")).toBool()
            || !data.value(QStringLiteral("events")).isArray())
        {
            emit Send_TextBrowser_NewMessage(tr("File queue failed: ")
                + data.value(QStringLiteral("message")).toString());
            abortQueue();
            return 0;
        }
        for (const QJsonValue &entry : data.value(QStringLiteral("events")).toArray())
        {
            if (queueEpoch.load() != epoch) return 0;
            const QJsonObject event = entry.toObject();
            const QString kind = event.value(QStringLiteral("kind")).toString();
            if (kind == QStringLiteral("progress"))
            {
                QMetaObject::invokeMethod(this, [this, epoch] {
                    if (queueEpoch.load() == epoch) emit Send_progressbar_Add();
                }, Qt::QueuedConnection);
            }
            else if (kind == QStringLiteral("status"))
            {
                applyStatus(event);
            }
            else if (kind == QStringLiteral("phase"))
            {
                // The queue owns the force-retry window.
                queuePhase = event.value(QStringLiteral("phase")).toInt();
                const bool enabled = event.value(QStringLiteral("force_retry")).toBool();
                QMetaObject::invokeMethod(this, [this, epoch, enabled] {
                    if (queueEpoch.load() == epoch) isForceRetryEnabled = enabled;
                }, Qt::QueuedConnection);
            }
            else if (kind == QStringLiteral("notice"))
            {
                if (!applyNotice(event))
                {
                    emit Send_TextBrowser_NewMessage(tr("File queue returned an invalid response."));
                    abortQueue();
                    return 0;
                }
            }
            else if (kind == QStringLiteral("choices"))
            {
                const int phase = event.value(QStringLiteral("phase")).toInt();
                const int row = event.value(QStringLiteral("row")).toInt();
                const int engine = event.value(QStringLiteral("engine")).toInt(-1);
                const int animationIndex = event.value(QStringLiteral("animation_index")).toInt(-1);
                const QString worker = event.value(QStringLiteral("worker")).toString();
                QJsonObject job;
                QString error;
                bool progressChoice = false;
                const bool invoked = QMetaObject::invokeMethod(this, [&] {
                    if (queueEpoch.load() == epoch) {
                        job = QueueJobChoices(worker, phase, row, engine, animationIndex, &error);
                        progressChoice = ui->checkBox_ShowInterPro->isChecked();
                    }
                }, Qt::BlockingQueuedConnection);
                if (queueEpoch.load() != epoch) return 0;
                if (!invoked) error = tr("Unable to prepare the queued file.");
                if (job.isEmpty() && error.isEmpty()) error = tr("Unable to prepare the queued file.");
                if (!job.isEmpty() && !job.contains("id")) {
                    const QString prefix = phase == 2 ? QStringLiteral("video")
                        : phase == 1 ? QStringLiteral("gif") : QStringLiteral("image");
                    job.insert("id", prefix + "-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
                }
                const quint64 key = (quint64(phase) << 32) | quint32(row);
                if (!job.isEmpty()) {
                    QMutexLocker lock(&queueRowsMutex);
                    if (queueEpoch.load() == epoch) queueStartedRows.insert(key);
                }
                const QJsonObject submitted = queueDriverRequest(backendClient, job.isEmpty()
                    ? QJsonObject{{"action", "reject"}, {"phase", phase}, {"row", row},
                                  {"message", error}}
                    : QJsonObject{{"action", "submit"}, {"phase", phase}, {"row", row},
                                  {"job", job},
                                  {"stop", waifu2x_STOP.load() || QProcess_stop.load()}}, 3000, abort.get());
                if (queueEpoch.load() != epoch) return 0;
                if (!submitted.value("ok").toBool()) {
                    emit Send_TextBrowser_NewMessage(tr("File queue failed: ")
                        + submitted.value("data").toObject().value("message").toString());
                    abortQueue();
                    return 0;
                }
                if (!submitted.value("data").toObject().value("started").toBool()) {
                    QMutexLocker lock(&queueRowsMutex);
                    queueStartedRows.remove(key);
                }
                if (submitted.value("data").toObject().value("started").toBool())
                {
                    progressChoices.insert(key, progressChoice);
                }
            }
            else if (kind == QStringLiteral("job_started"))
            {
                const int phase = event.value("phase").toInt();
                const QString worker = event.value("worker").toString();
                if (phase != 0 || worker == QStringLiteral("apng-image")) {
                    activeJob = event;
                    const int row = event.value("row").toInt();
                    QMetaObject::invokeMethod(this, [&] {
                        const QStandardItemModel *model = phase == 0 ? Table_model_image
                            : phase == 1 ? Table_model_gif : Table_model_video;
                        const QStandardItem *item = model->item(row, 2);
                        activeSource = item ? item->text() : QString();
                        activeName = QFileInfo(activeSource).fileName();
                    }, Qt::BlockingQueuedConnection);
                    showProgress = progressChoices.value((quint64(phase) << 32) | quint32(row));
                    shownStage.clear();
                    reportedStage.clear();
                    shownTotal = -1;
                    shownVideoSeconds = -1;
                    shownVideoDuration = -1;
                    uhdReported = false;
                    progressWarning = false;
                }
            }
            else if (kind == QStringLiteral("job_result"))
            {
                QJsonObject displayEvent = event;
                displayEvent.insert("uhd_reported", uhdReported);
                progressChoices.remove((quint64(event.value("phase").toInt()) << 32)
                    | quint32(event.value("row").toInt()));
                if (event.value("response").toObject().value("id") == activeJob.value("job_id")) {
                    if (showingProgress) ReportCurrentFileStop();
                    showingProgress = false;
                    activeJob = {};
                }
                QMetaObject::invokeMethod(this, [this, displayEvent, epoch] {
                    if (queueEpoch.load() != epoch) return;
                    const quint64 key = (quint64(displayEvent.value("phase").toInt()) << 32)
                        | quint32(displayEvent.value("row").toInt());
                    {
                        QMutexLocker lock(&queueRowsMutex);
                        queueStartedRows.remove(key);
                    }
                    DisplayQueueJobResult(displayEvent);
                }, Qt::BlockingQueuedConnection);
            }
            else if (kind == QStringLiteral("stop"))
            {
                return 0;
            }
            else if (kind == QStringLiteral("abort"))
            {
                QMetaObject::invokeMethod(this, [this, epoch] {
                    if (queueEpoch.load() == epoch) Waifu2x_Finished_manual();
                }, Qt::QueuedConnection);
                return 0;
            }
            else if (kind == QStringLiteral("finish"))
            {
                // The queue settles the finish against a stop that raced the poll.
                const QJsonObject settled = queueDriverRequest(backendClient, {
                    {QStringLiteral("action"), QStringLiteral("settle")},
                    {QStringLiteral("stop"), waifu2x_STOP.load() || QProcess_stop.load()}
                }, 3000, abort.get());
                const QJsonObject settledData = settled.value(QStringLiteral("data")).toObject();
                if (!settled.value(QStringLiteral("ok")).toBool())
                {
                    emit Send_TextBrowser_NewMessage(tr("File queue failed: ")
                        + settledData.value(QStringLiteral("message")).toString());
                    abortQueue();
                    return 0;
                }
                const bool enabled = settledData.value(QStringLiteral("force_retry")).toBool();
                QMetaObject::invokeMethod(this, [this, epoch, enabled] {
                    if (queueEpoch.load() == epoch) isForceRetryEnabled = enabled;
                }, Qt::QueuedConnection);
                if (settledData.value(QStringLiteral("finished")).toBool())
                {
                    QMetaObject::invokeMethod(this, [this, epoch] {
                        if (queueEpoch.load() == epoch) Waifu2x_Finished();
                    }, Qt::QueuedConnection);
                }
                return 0;
            }
            else
            {
                emit Send_TextBrowser_NewMessage(tr("File queue returned an invalid response."));
                abortQueue();
                return 0;
            }
        }
        if (!activeJob.isEmpty() && !waifu2x_STOP.load() && !QProcess_stop.load()) {
            const QString worker = activeJob.value("worker").toString();
            const QString type = worker.startsWith("video-") ? QStringLiteral("video_job_progress")
                : worker.startsWith("apng-") ? QStringLiteral("apng_progress")
                                             : QStringLiteral("gif_progress");
            const QJsonObject progress = backendClient->runRequestBlocking({
                {"type", type}, {"id", "queue-progress"},
                {"target_id", activeJob.value("job_id")}}, 1000, nullptr, abort.get());
            const QJsonObject current = progress.value("data").toObject();
            if (queueEpoch.load() != epoch) return 0;
            const bool validProgress = progress.value("id").toString() == QStringLiteral("queue-progress")
                && progress.value("ok").toBool()
                && progress.value("event").toString() == type;
            if (type == QStringLiteral("video_job_progress")) {
                if (!validProgress && showProgress && !progressWarning) {
                    emit Send_TextBrowser_NewMessage(tr("Live video progress is temporarily unavailable."));
                    progressWarning = true;
                } else if (validProgress) {
                    progressWarning = false;
                }
            }
            if (validProgress && current.value("active").toBool()) {
                if (!uhdReported && current.value("automatic_uhd").toBool()) {
                    emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
                    uhdReported = true;
                }
                const double total = current.value("total").toDouble(-1);
                const double completed = current.value("completed").toDouble(-1);
                const QString units = current.value("units").toString();
                const QJsonValue videoDone = current.value("video_completed_seconds");
                const QJsonValue videoTotal = current.value("video_duration_seconds");
                if (showProgress && worker == QStringLiteral("video-real-ncnn")) {
                    const QString step = current.value("stage").toString();
                    QString context;
                    if (videoDone.isDouble() && videoTotal.isDouble()) {
                        const double done = videoDone.toDouble(), duration = videoTotal.toDouble();
                        if (std::isfinite(done) && std::isfinite(duration) && done >= 0
                            && duration > 0 && done <= duration && duration <= 4294967295.0
                            && done == double(qint64(done)) && duration == double(qint64(duration)))
                            context = QStringLiteral(" (%1/%2 s)").arg(qint64(done)).arg(qint64(duration));
                    }
                    const QString reported = step + context;
                    if (!step.isEmpty() && reported != reportedStage) {
                        reportedStage = reported;
                        emit Send_TextBrowser_NewMessage(tr("Video stage: ") + reported);
                    }
                }
                if (showProgress && worker.startsWith(QStringLiteral("video-waifu-srmd"))
                    && videoDone.isDouble() && videoTotal.isDouble()) {
                    const double done = videoDone.toDouble();
                    const double duration = videoTotal.toDouble();
                    if (std::isfinite(done) && std::isfinite(duration) && done >= 0
                        && duration > 0 && done <= duration && duration <= 4294967295.0
                        && done == double(qint64(done)) && duration == double(qint64(duration))
                        && (shownVideoSeconds != qint64(done) || shownVideoDuration != qint64(duration))) {
                        shownVideoSeconds = qint64(done);
                        shownVideoDuration = qint64(duration);
                        emit Send_TextBrowser_NewMessage(tr("Video progress: %1 / %2 seconds [%3]")
                            .arg(shownVideoSeconds).arg(shownVideoDuration).arg(activeSource));
                    }
                }
                const bool countable = type != QStringLiteral("video_job_progress")
                    || units == QStringLiteral("frames") || units == QStringLiteral("seconds");
                if (showProgress && countable && std::isfinite(total) && std::isfinite(completed)
                    && total >= 0 && completed >= 0 && (total == 0 || completed <= total)
                    && (type == QStringLiteral("video_job_progress") || total > 0)) {
                    const QString stage = current.value("stage").toString() + "/" + units + "/"
                        + QString::number(current.value("pass").toInt(-1)) + "/"
                        + QString::number(current.value("attempt").toInt(-1)) + "/"
                        + QString::number(current.value("segment_start_seconds").toInt(-1));
                    const int range = total > double(std::numeric_limits<int>::max()) ? 10000 : int(total);
                    const bool apng = type == QStringLiteral("apng_progress");
                    if (!showingProgress || (!apng && (stage != shownStage || range != shownTotal))) {
                        if (showingProgress) ReportCurrentFileStop();
                        QString label;
                        if (type == QStringLiteral("video_job_progress")) {
                            const QString step = current.value("stage").toString();
                            if (step == "interpolating") label = tr("Interpolating frames");
                            else if (step == "extracting") label = tr("Extracting frames");
                            else if (step == "scaling") label = tr("Scaling frames");
                            else if (step == "segment_assembly") label = tr("Assembling segment");
                            else if (step == "assembling") label = tr("Assembling video");
                            else if (step == "audio") label = tr("Preparing audio");
                            else if (step == "identifying_source") label = tr("Preparing source");
                            else if (step == "verifying_source") label = tr("Confirming source");
                            else label = tr("Preparing video");
                            const int pass = current.value("pass").toInt(-1);
                            const int passes = current.value("passes").toInt(-1);
                            const int attempt = current.value("attempt").toInt(-1);
                            const int segment = current.value("segment_start_seconds").toInt(-1);
                            if (pass >= 0 && passes > 0) label += tr(" (pass %1 of %2)").arg(pass + 1).arg(passes);
                            if (attempt > 1) label += tr(" (attempt %1)").arg(attempt);
                            if (segment >= 0) label += tr(" (from %1 s)").arg(segment);
                            if (total == 0) label += tr(" (total unknown)");
                            label.prepend(QStringLiteral(" - "));
                        }
                        ReportCurrentFileStart(activeName + label, range);
                        showingProgress = true;
                        shownStage = stage;
                        shownTotal = range;
                    }
                    ReportCurrentFileSet(total > double(std::numeric_limits<int>::max())
                        ? int(completed / total * 10000) : int(completed));
                } else if (showingProgress && (!countable || total < 0)) {
                    ReportCurrentFileStop();
                    showingProgress = false;
                }
                if (showProgress && type == QStringLiteral("video_job_progress") && !countable
                    && worker != QStringLiteral("video-real-ncnn")) {
                    const QString step = current.value("stage").toString();
                    const int pass = current.value("pass").toInt(-1);
                    const int passes = current.value("passes").toInt(-1);
                    const int attempt = current.value("attempt").toInt(-1);
                    const int segment = current.value("segment_start_seconds").toInt(-1);
                    const QString context = step + "/" + units + "/" + QString::number(pass)
                        + "/" + QString::number(attempt) + "/" + QString::number(segment);
                    if (!step.isEmpty() && context != shownStage) {
                        QString label;
                        if (step == "extracting") label = tr("Extracting frames");
                        else if (step == "scaling") label = tr("Scaling frames");
                        else if (step == "interpolating") label = tr("Interpolating frames");
                        else if (step == "assembling") label = tr("Assembling video");
                        else if (step == "segment_assembly") label = tr("Assembling segment");
                        else if (step == "audio") label = tr("Preparing audio");
                        else if (step == "identifying_source") label = tr("Preparing source");
                        else if (step == "verifying_source") label = tr("Confirming source");
                        else label = tr("Preparing video");
                        if ((worker == QStringLiteral("video-interpolation")
                             || step == "scaling" || step == "interpolating") && pass >= 0 && passes > 0)
                            label += tr(" (pass %1 of %2)").arg(pass + 1).arg(passes);
                        if (attempt > 1) label += tr(" (attempt %1)").arg(attempt);
                        if ((worker == QStringLiteral("video-interpolation") || step == "segment_assembly")
                            && segment >= 0)
                            label += tr(" (from %1 s)").arg(segment);
                        emit Send_TextBrowser_NewMessage(label + " [" + activeSource + "]");
                        shownStage = context;
                    }
                }
            }
        }
        if (data.value(QStringLiteral("wait")).toBool())
            Delay_msec_sleep(250);
    }
}
/*
正常(非手动停止)时执行的结束代码
*/
void MainWindow::Waifu2x_Finished()
{
    //=================== 提示音 =================================
    QtConcurrent::run(this, &MainWindow::Play_NFSound);
    //===================== 关机 ==============================
    if(!isAlreadyClosed && ui->comboBox_FinishAction->currentIndex()>0)
    {
        //关机前自动保存设置
        bool saveReady = true;
        if (ui->checkBox_AutoSaveSettings->isChecked()) {
            const auto allowed = Settings_AutoSaveAllowed();
            saveReady = allowed.has_value() && (!*allowed || Settings_Save() == 0);
        }
        if (!saveReady)
        {
            QMessageBox::warning(this, tr("Error"), tr("Unable to save settings. The finish action was cancelled."));
        }
        else if (!finishActionPending && !finishCountdownFuture.isRunning() && !finishActionFuture.isRunning())
        {
            AutoFinishAction_Message();
            const int finishAction = ui->comboBox_FinishAction->currentIndex();
            finishStopRequested = false;
            finishActionPending = true;
            finishActionRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            finishCountdownFuture = QtConcurrent::run(this, &MainWindow::SystemShutDown_Countdown, finishAction);
        }
        else
            emit Send_TextBrowser_NewMessage(tr("A finish action is already pending."));
    }
    //==================== 进度条 =================================
    progressbar_SetToMax(Progressbar_MaxVal);
    //=============================================================
    emit Send_TextBrowser_NewMessage(tr("Process finished."));
    emit Send_SystemTray_NewMessage(tr("Process finished."));
    //============================================================
    Waifu2x_Finished_manual();
}
/*
手动停止处理文件时执行的代码
*/
void MainWindow::Waifu2x_Finished_manual()
{
    queueActive.store(false);
    if (queueRunAbort) queueRunAbort->store(true);
    backendClient->invalidateProgressEstimates();
    currentFileGeneration = ++currentFileIssued;
    currentFileSelected = 0;
    TimeCostTimer->stop();
    //================== 界面恢复 ===============================
    ui->checkBox_EnableVFI_Home->setEnabled(1);
    if(ui->groupBox_FrameInterpolation->isChecked())ui->checkBox_FrameInterpolationOnly_Video->setEnabled(1);
    ui->groupBox_FrameInterpolation->setEnabled(1);
    ui->pushButton_BrowserFile->setEnabled(1);
    ui->comboBox_ImageSaveFormat->setEnabled(1);
    if (!queueBackendLost.load() || !widgetPolicyTable.isEmpty())
        on_comboBox_ImageSaveFormat_currentIndexChanged(1);
    emit Send_Table_EnableSorting(1);//启用文件列表的排序功能
    RemoveFile_FilesList_QAction_FileList->setEnabled(1);
    Apply_CustRes_QAction_FileList->setEnabled(1);
    Cancel_CustRes_QAction_FileList->setEnabled(1);
    this->setAcceptDrops(1);
    pushButton_Stop_setEnabled_self(0);
    pushButton_Start_setEnabled_self(1);
    if(ui->checkBox_ReplaceOriginalFile->isChecked()==false)
    {
        ui->groupBox_OutPut->setEnabled(1);
        OutputSettingsArea_setEnabled(true);
        ui->checkBox_DelOriginal->setEnabled(1);
    }
    ui->pushButton_ClearList->setEnabled(1);
    ui->pushButton_RemoveItem->setEnabled(1);
    ui->groupBox_Engine->setEnabled(1);
    ui->groupBox_ScaleRaton_DenoiseLevel->setEnabled(1);
    ui->checkBox_OptGIF->setEnabled(1);
    ui->checkBox_ReProcFinFiles->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_ReadFileList->setEnabled(1);
    ui->groupBox_video_settings->setEnabled(1);
    if(ui->checkBox_DelOriginal->isChecked())QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setEnabled(1);
    ui->pushButton_ForceRetry->setVisible(0);
    ui->groupBox_AudioDenoise->setEnabled(1);
    ui->checkBox_ProcessVideoBySegment->setEnabled(1);
    if(ui->checkBox_ProcessVideoBySegment->isChecked())
    {
        ui->spinBox_SegmentDuration->setEnabled(1);
    }
    if (!queueBackendLost.load() || !widgetPolicyTable.isEmpty()) {
        on_comboBox_model_vulkan_currentIndexChanged(0);
        isWaifu2xCaffeEnabled();
    }
    if (!queueBackendLost.load()) {
        CurrentFileProgress_ForceStop();
        backendClient->allowCurrentProgressRecovery();
    }
    ui->checkBox_PreProcessImage->setEnabled(1);
    ui->checkBox_AlwaysPreProcessAlphaPNG->setEnabled(1);
    checkBox_ReplaceOriginalFile_setEnabled_True_Self();
    ui->checkBox_AutoDetectAlphaChannel->setEnabled(1);
    ui->groupBox_CustRes->setEnabled(1);
    ui->checkBox_DisableResize_gif->setEnabled(1);
    //=================== 数值恢复 ================================
    Progressbar_MaxVal = 0;





    TimeCost=0;
    ForceRetryCount=1;
    isForceRetryEnabled=true;
    isSuccessiveFailuresDetected_VFI=false;
    //================= 生成处理报告 =================
    if (!queueBackendLost.load()) ShowFileProcessSummary();
    //================= 打开输出文件夹 ====================
    if(ui->checkBox_AutoOpenOutputPath->isChecked()==true && ui->checkBox_OutPath_isEnabled->isChecked()==true)OpenOutputFolder();
    //======================
}

/*
块大小调节 NCNN-Vulkan & Converter
*/
/*
块大小调整按钮 +
*/
int MainWindow::AddTileSize_NCNNVulkan_Converter(int OrginalTileSize)
{
    return StepTileSize(OrginalTileSize, 1);
}
/*
块大小调整按钮 -
*/
int MainWindow::MinusTileSize_NCNNVulkan_Converter(int OrginalTileSize)
{
    return StepTileSize(OrginalTileSize, -1);
}
/*
在核心给出的可用块大小里前后移动一格
*/
int MainWindow::StepTileSize(int current, int direction)
{
    const QJsonArray ladder = widgetPolicyTable.value(QStringLiteral("tile_sizes")).toArray();
    int below = current;
    int above = current;
    for (const QJsonValue &entry : ladder)
    {
        const int size = entry.toInt();
        if (size < current) below = size;
        else if (size > current)
        {
            above = size;
            break;
        }
    }
    if (direction > 0) return above;
    // Above the largest admissible size the value stays.
    return current > ladder.last().toInt() ? current : below;
}
/*
生成处理总结报告
*/
void MainWindow::ShowFileProcessSummary()
{
    QJsonArray statuses;
    QStringList paths;
    const QList<QStandardItemModel *> models{Table_model_image, Table_model_gif, Table_model_video};
    for (const QStandardItemModel *model : models)
        for (int row = 0; row < model->rowCount(); ++row)
        {
            statuses.append(model->index(row, 1).data().toString());
            paths.append(model->index(row, 2).data().toString());
        }
    const bool popup = ui->checkBox_SummaryPopup->isChecked();
    const bool includeSkipped = ui->checkBox_AutoSkip_CustomRes->isChecked();
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_summary")},
        {QStringLiteral("id"), QStringLiteral("queue-summary")},
        {QStringLiteral("statuses"), statuses},
        {QStringLiteral("include_skipped"), includeSkipped},
        {QStringLiteral("popup"), popup}
    }, 30000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || !data.value(QStringLiteral("failed")).isArray()
        || !data.value(QStringLiteral("finished")).isDouble()
        || !data.value(QStringLiteral("skipped")).isDouble()
        || data.value(QStringLiteral("total")).toInt(-1) != paths.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to summarize file queue: ")
            + data.value(QStringLiteral("message")).toString());
        return;
    }
    const QJsonArray failed = data.value(QStringLiteral("failed")).toArray();
    QString failedList = QStringLiteral("\n");
    for (const QJsonValue &entry : failed)
    {
        const int index = entry.toInt(-1);
        if (index < 0 || index >= paths.size())
        {
            emit Send_TextBrowser_NewMessage(tr("Invalid file queue summary."));
            return;
        }
        failedList.append(tr("Failed: [") + paths.at(index) + QStringLiteral("]\n"));
    }
    if (!failed.isEmpty()) emit Send_TextBrowser_NewMessage(failedList);
    if (!popup) return;
    QString summary = tr("Total: ") + QString::number(paths.size())
        + QStringLiteral("\n\n") + tr("Finished: ") + QString::number(data.value(QStringLiteral("finished")).toInt())
        + QStringLiteral("\n\n") + tr("Failed: ") + QString::number(failed.size());
    if (includeSkipped)
        summary += QStringLiteral("\n\n") + tr("Skipped: ") + QString::number(data.value(QStringLiteral("skipped")).toInt());
    if (!failed.isEmpty())
        summary += QStringLiteral("\n\n") + tr("Info of failed files will be listed in the text browser at the bottom of the GUI.");
    QMessageBox *message = new QMessageBox();
    message->setWindowTitle(tr("Summary"));
    message->setText(summary);
    message->setIcon(QMessageBox::Information);
    message->setModal(true);
    message->show();
}
