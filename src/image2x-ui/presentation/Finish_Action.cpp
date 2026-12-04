/*
    Copyright (C) 2021  Aaron Feng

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

//====== 自动关机===================================================================================
/*
60s倒计时
*/
bool MainWindow::CancelFinishAction(const QString &requestId)
{
    if (!backendClient || requestId.isEmpty()) return false;
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("finish_action")},
        {QStringLiteral("id"), QStringLiteral("finish-cancel")},
        {QStringLiteral("operation"), QStringLiteral("transaction_cancel")},
        {QStringLiteral("job_id"), requestId}
    }, 50000);
    if (!response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("finish_action")
        || !response.value(QStringLiteral("data")).toObject().value(QStringLiteral("cancelled")).isBool()
        || !response.value(QStringLiteral("data")).toObject().value(QStringLiteral("cancelled")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to cancel the finish action: ")
            + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        return false;
    }
    return true;
}

int MainWindow::SystemShutDown_Countdown(int action)
{
    const QString requestId = finishActionRequestId;
    const auto clearPending = [this, requestId] {
        QMetaObject::invokeMethod(this, [this, requestId] {
            if (finishActionRequestId == requestId) finishActionPending = false;
        }, Qt::QueuedConnection);
    };
    if (finishStopRequested) {
        if (CancelFinishAction(requestId)) clearPending();
        return 1;
    }
    // The backend retains the cancellation token across countdown and snapshot handoff.
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("finish_action")},
        {QStringLiteral("id"), requestId},
        {QStringLiteral("operation"), QStringLiteral("transaction_countdown")},
        {QStringLiteral("job_id"), requestId},
        {QStringLiteral("action"), action}
    }, 100000, &finishStopRequested);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (finishStopRequested || !response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("finish_action")
        || !data.value(QStringLiteral("snapshot_required")).isBool()
        || data.value(QStringLiteral("snapshot_required")).toBool() != (action == 1 || action == 4)
        || !data.value(QStringLiteral("commit_token")).isString()
        || data.value(QStringLiteral("commit_token")).toString().isEmpty())
    {
        if (!finishStopRequested)
            emit Send_TextBrowser_NewMessage(tr("Unable to schedule finish action: ")
                + data.value(QStringLiteral("message")).toString());
        if (CancelFinishAction(requestId)) clearPending();
        return 1;
    }
    const QString commitToken = data.value(QStringLiteral("commit_token")).toString();
    if (data.value(QStringLiteral("snapshot_required")).toBool()) {
        emit Send_SystemShutDown(action, commitToken);
    } else {
        if (finishStopRequested) {
            if (CancelFinishAction(requestId)) clearPending();
            return 1;
        }
        const QJsonObject completed = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("finish_action")},
            {QStringLiteral("id"), requestId},
            {QStringLiteral("operation"), QStringLiteral("transaction_complete")},
            {QStringLiteral("job_id"), requestId},
            {QStringLiteral("commit_token"), commitToken},
            {QStringLiteral("queue"), QJsonValue(QJsonValue::Null)}
        }, 60000, &finishStopRequested);
        if (!completed.value(QStringLiteral("ok")).toBool()
            || completed.value(QStringLiteral("event")).toString() != QStringLiteral("finish_action")) {
            if (!finishStopRequested)
                emit Send_TextBrowser_NewMessage(tr("Unable to perform finish action: ")
                    + completed.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
            if (CancelFinishAction(requestId)) clearPending();
            return 1;
        }
        clearPending();
    }
    return 0;
}

bool MainWindow::SystemShutDown(int action, QString commitToken)
{
    Q_UNUSED(action)
    const QString requestId = finishActionRequestId;
    if (finishStopRequested) {
        if (CancelFinishAction(requestId)) finishActionPending = false;
        return false;
    }
    if (inputDiscoveryActive || queueRestorePending || property("queueRemovalPending").toBool()) {
        emit Send_TextBrowser_NewMessage(tr("The file list is changing; the finish action was cancelled."));
        if (CancelFinishAction(requestId)) finishActionPending = false;
        return false;
    }
    const QJsonObject queue = Table_QueueSnapshot(Current_Path + "/FilesList_W2xEX/FilesList_W2xEX_AutoSave.ini");
    if (queue.isEmpty()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to capture the file list; the finish action was cancelled."));
        if (CancelFinishAction(requestId)) finishActionPending = false;
        return false;
    }
    const bool fileListEnabled = ui->groupBox_FileList->isEnabled();
    const bool dropsEnabled = acceptDrops();
    ui->groupBox_FileList->setEnabled(false);
    setAcceptDrops(false);
    // The future retains the window and backend until the transaction response is handled.
    finishActionFuture = QtConcurrent::run([this, queue, requestId, commitToken, fileListEnabled, dropsEnabled] {
        const auto restoreControls = [this, fileListEnabled, dropsEnabled] {
            QMetaObject::invokeMethod(this, [this, fileListEnabled, dropsEnabled] {
                if (isAlreadyClosed) return;
                ui->groupBox_FileList->setEnabled(fileListEnabled);
                setAcceptDrops(dropsEnabled);
            }, Qt::QueuedConnection);
        };
        if (finishStopRequested) {
            if (CancelFinishAction(requestId))
                QMetaObject::invokeMethod(this, [this, requestId] {
                    if (finishActionRequestId == requestId) finishActionPending = false;
                }, Qt::QueuedConnection);
            restoreControls();
            return;
        }
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("finish_action")},
            {QStringLiteral("id"), requestId},
            {QStringLiteral("operation"), QStringLiteral("transaction_complete")},
            {QStringLiteral("job_id"), requestId},
            {QStringLiteral("commit_token"), commitToken},
            {QStringLiteral("queue"), queue}
        }, 60000, &finishStopRequested);
        const bool ok = response.value(QStringLiteral("ok")).toBool()
            && response.value(QStringLiteral("event")).toString() == QStringLiteral("finish_action");
        const bool closed = ok || CancelFinishAction(requestId);
        if (!ok && !finishStopRequested)
            emit Send_TextBrowser_NewMessage(tr("Unable to perform finish action: ")
                + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        if (closed)
            QMetaObject::invokeMethod(this, [this, requestId] {
                if (finishActionRequestId == requestId) finishActionPending = false;
            }, Qt::QueuedConnection);
        restoreControls();
    });
    return true;
}
/*
判断上次软件启动后是否执行了自动关机
*/
int MainWindow::SystemShutDown_isAutoShutDown()
{
    QString AutoShutDown = Current_Path+"/AutoShutDown_W2xEX";
    QString Table_FileList_ini = Current_Path+"/FilesList_W2xEX/FilesList_W2xEX_AutoSave.ini";
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("finish_action")},
        {QStringLiteral("id"), QStringLiteral("finish-recover")},
        {QStringLiteral("operation"), QStringLiteral("recover")},
        {QStringLiteral("marker"), AutoShutDown},
        {QStringLiteral("queue"), Table_FileList_ini}
    }, 30000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("finish_action")
        || !data.value(QStringLiteral("notify")).isBool()
        || !data.value(QStringLiteral("uncertain")).isBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to check automatic shutdown recovery: ")
            + data.value(QStringLiteral("message")).toString());
        return 1;
    }
    if(data.value(QStringLiteral("notify")).toBool() || data.value(QStringLiteral("uncertain")).toBool())
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Notification"));
        if (data.value(QStringLiteral("uncertain")).toBool()) {
            QString message = tr("The previous shutdown outcome cannot be confirmed. Its marker has been retained, and another finish action is blocked.");
            if (data.value(QStringLiteral("systemd_evidence")).toString() == QStringLiteral("record_present"))
                message += tr("\n\nSystemd has a scheduled shutdown record. It is not known whether that record belongs to this application.");
            if (data.value(QStringLiteral("queue_available")).toBool())
                message += tr("\n\nThe saved File List is available for manual inspection.");
            else
                message += tr("\n\nThe saved File List is unavailable; the marker was retained.");
            MSG->setText(message);
        }
        else
            MSG->setText(tr("It was detected that the program executed an automatic shutdown of the computer when it was last run. The last File List was automatically saved before the shutdown. You can manually load the File List to view the file processing status."));
        MSG->setIcon(QMessageBox::Information);
        MSG->setModal(true);
        MSG->show();
    }
    return 0;
}

void MainWindow::AutoFinishAction_Message()
{
    QString ActionName = ui->comboBox_FinishAction->currentText();
    //===
    QMessageBox *AutoShutDown = new QMessageBox();
    AutoShutDown->setWindowTitle(tr("Warning!"));
    AutoShutDown->setText(tr("The computer will automatically ")+ActionName+tr(" in 60 seconds!"));
    AutoShutDown->setIcon(QMessageBox::Warning);
    AutoShutDown->setModal(false);
    AutoShutDown->show();
    //===
    emit Send_TextBrowser_NewMessage(tr("The computer will automatically ")+ActionName+tr(" in 60 seconds!"));
    emit Send_SystemTray_NewMessage(tr("The computer will automatically ")+ActionName+tr(" in 60 seconds!"));
}
