#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QJsonArray>
#include <QTimer>
#include <QUuid>
#include <chrono>
#include <future>

void MainWindow::startInputDiscovery(const QStringList &paths, bool recursive)
{
    if (inputDiscoveryActive) {
        emit Send_TextBrowser_NewMessage(tr("A file scan is already in progress."));
        return;
    }
    inputDiscoveryActive = true;
    AddNew_gif = false;
    AddNew_image = false;
    AddNew_video = false;
    ui_tableViews_setUpdatesEnabled(false);
    ui->groupBox_Setting->setEnabled(false);
    ui->groupBox_FileList->setEnabled(false);
    ui->groupBox_InputExt->setEnabled(false);
    pushButton_Start_setEnabled_self(false);
    ui->checkBox_ScanSubFolders->setEnabled(false);
    setAcceptDrops(false);
    ui->label_DropFile->setText(tr("Adding files, please wait."));
    emit Send_TextBrowser_NewMessage(tr("Adding files, please wait."));
    QJsonArray existing;
    for (const QStandardItemModel *model : {Table_model_image, Table_model_gif, Table_model_video})
        for (int row = 0; row < model->rowCount(); ++row)
            existing.append(model->index(row, 2).data().toString());
    const QJsonObject request {
        {QStringLiteral("type"), QStringLiteral("discover_files")},
        {QStringLiteral("id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {QStringLiteral("paths"), QJsonArray::fromStringList(paths)},
        {QStringLiteral("recursive"), recursive},
        {QStringLiteral("image_extensions"), ui->Ext_image->text()},
        {QStringLiteral("video_extensions"), ui->Ext_video->text()},
        {QStringLiteral("existing_paths"), existing}
    };
    inputDiscoveryStop.store(false);
    ui->progressBar->setRange(0, 0);
    ui->label_progressBar_filenum->setText(tr("Scanning..."));
    auto *watcher = new QFutureWatcher<QJsonObject>(this);
    connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher] {
        const QJsonObject response = watcher->result();
        watcher->deleteLater();
        if (inputDiscoveryStop.load()) return;
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        bool success = response.value(QStringLiteral("ok")).toBool()
            && response.value(QStringLiteral("event")).toString() == QStringLiteral("discover_files")
            && data.value(QStringLiteral("files")).isArray()
            && data.value(QStringLiteral("failures")).isArray()
            && data.value(QStringLiteral("complete")).isBool();
        if (!success) {
            inputDiscoveryActive = false;
            emit Send_TextBrowser_NewMessage(tr("Unable to scan files: ")
                + data.value(QStringLiteral("message")).toString());
            emit Send_Read_urls_finfished(false);
            return;
        }
        const int skipped = data.value(QStringLiteral("skipped_non_utf8")).toInt();
        if (skipped > 0)
            emit Send_TextBrowser_NewMessage(tr("Skipped %1 items with filenames that are not valid UTF-8.").arg(skipped));
        auto *timer = new QTimer(this);
        const QJsonArray files = data.value(QStringLiteral("files")).toArray();
        const QJsonArray failures = data.value(QStringLiteral("failures")).toArray();
        const bool complete = data.value(QStringLiteral("complete")).toBool();
        for (const QJsonValue &value : failures) {
            const QJsonObject failure = value.toObject();
            const QString failedPath = failure.value("path").toString();
            emit Send_TextBrowser_NewMessage(tr("Unable to scan [%1]: %2")
                .arg(failedPath.isEmpty() ? tr("non-local input") : failedPath,
                     failure.value("message").toString()));
        }
        ui->progressBar->setRange(0, qMax(1, files.size()));
        ui->progressBar->setValue(0);
        ui->label_progressBar_filenum->setText(QStringLiteral("0/%1").arg(files.size()));
        connect(timer, &QTimer::timeout, this, [this, timer, files, complete, index = 0]() mutable {
            if (inputDiscoveryStop.load()) {
                timer->stop();
                timer->deleteLater();
                return;
            }
            const int end = qMin(index + 128, files.size());
            while (index < end) {
                const QJsonValue value = files.at(index++);
                const QJsonObject file = value.toObject();
                if (!file.value("name").isString() || !file.value("path").isString()
                    || !file.value("kind").isString() || !file.value("insert").isBool()
                    || FileList_Add(file.value("name").toString(), file.value("path").toString(),
                                    file.value("kind").toString(), file.value("insert").toBool()) != 0) {
                    timer->stop();
                    timer->deleteLater();
                    inputDiscoveryActive = false;
                    emit Send_TextBrowser_NewMessage(tr("Unable to add discovered files."));
                    emit Send_Read_urls_finfished(false);
                    return;
                }
            }
            ui->progressBar->setValue(index);
            ui->label_progressBar_filenum->setText(QStringLiteral("%1/%2").arg(index).arg(files.size()));
            if (index == files.size()) {
                timer->stop();
                timer->deleteLater();
                inputDiscoveryActive = false;
                emit Send_Read_urls_finfished(complete);
            }
        });
        timer->start(0);
    });
    BackendClient *const backend = backendClient;
    std::atomic_bool *const stop = &inputDiscoveryStop;
    inputDiscoveryFuture = QtConcurrent::run([backend, request, stop] {
        // The outer worker owns both sockets and joins the request before the backend is destroyed.
        auto pending = std::async(std::launch::async, [backend, request, stop] {
            return backend->runRequestBlocking(request, 120000, stop);
        });
        bool cancellationSent = false;
        bool cancellationAccepted = false;
        const auto cancel = [&] {
            cancellationSent = true;
            const QJsonObject reply = backend->runRequestBlocking({
                {"type", "cancel_discovery"}, {"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                {"target_id", request.value("id")}
            }, 2000);
            cancellationAccepted = reply.value("ok").toBool()
                && reply.value("event").toString() == QStringLiteral("cancel_discovery");
            if (!cancellationAccepted)
                qWarning() << "Unable to request discovery cancellation:"
                           << reply.value("data").toObject().value("message").toString();
        };
        while (pending.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
            if (stop->load()) {
                cancel();
                break;
            }
        }
        QJsonObject response = pending.get();
        const QJsonObject data = response.value("data").toObject();
        const bool complete = response.value("ok").toBool()
            && response.value("event").toString() == QStringLiteral("discover_files")
            && data.value("files").isArray() && data.value("failures").isArray();
        if ((!complete || stop->load()) && !cancellationSent)
            cancel();
        if (!complete) {
            QJsonObject error = data;
            const QString message = error.value("message").toString();
            error.insert("message", message + (cancellationAccepted
                ? QStringLiteral(" Cancellation was requested; the scan may still be stopping.")
                : QStringLiteral(" Unable to request cancellation; the scan may still be running.")));
            response.insert("data", error);
        }
        return response;
    });
    watcher->setFuture(inputDiscoveryFuture);
}
/*
扫描文件夹下文件名列表(无过滤
*/
bool MainWindow::file_getFileNames_in_Folder_nofilter(QString path, QStringList *output)
{
    if (!output)
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to list directory: invalid output."));
        return false;
    }
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("file_operation")},
        {QStringLiteral("id"), QStringLiteral("list-directory")},
        {QStringLiteral("operation"), QStringLiteral("list_directory")},
        {QStringLiteral("path"), path}
    }, 120000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || !data.value(QStringLiteral("names")).isArray())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to list directory: ")
            + data.value(QStringLiteral("message")).toString());
        return false;
    }
    QStringList names;
    for (const QJsonValue &name : data.value(QStringLiteral("names")).toArray())
    {
        if (!name.isString())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to list directory: invalid file name."));
            return false;
        }
        names.append(name.toString());
    }
    *output = names;
    return true;
}

/*
向文件列表和table添加文件
*/
int MainWindow::FileList_Add(QString fileName, QString SourceFile_fullPath, QString kind, bool insert)
{
    if (kind != QStringLiteral("image") && kind != QStringLiteral("video")
        && kind != QStringLiteral("gif")) return 1;
    if (insert)
    {
        if (!Table_insert_with_timeout(kind, fileName, SourceFile_fullPath))
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to add file: the file list did not respond."));
            return 1;
        }
    }
    if (kind == QStringLiteral("image")) AddNew_image = true;
    else if (kind == QStringLiteral("video")) AddNew_video = true;
    else AddNew_gif = true;
    return 0;
}
