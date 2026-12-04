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
#include <QUuid>

//====== 自动关机===================================================================================
/*
60s倒计时
*/
int MainWindow::SystemShutDown_Countdown(int action)
{
    const QJsonObject countdown = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("finish_action")},
        {QStringLiteral("id"), QStringLiteral("finish-countdown")},
        {QStringLiteral("operation"), QStringLiteral("countdown")},
        {QStringLiteral("action"), action}
    }, 70000, &finishStopRequested);
    if (finishStopRequested) return 1;
    const QJsonObject data = countdown.value(QStringLiteral("data")).toObject();
    if (!countdown.value(QStringLiteral("ok")).toBool()
        || data.value(QStringLiteral("action")).toInt(-1) != action
        || !data.value(QStringLiteral("save_queue")).isBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to schedule finish action: ")
            + data.value(QStringLiteral("message")).toString());
        return 1;
    }
    if (data.value(QStringLiteral("save_queue")).toBool())
    {
        emit Send_SystemShutDown(action);
        return 0;
    }
    const QString target = QStringLiteral("finish-execute");
    const QJsonObject reservation = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("finish_action")},
        {QStringLiteral("id"), QStringLiteral("finish-reserve")},
        {QStringLiteral("operation"), QStringLiteral("reserve")},
        {QStringLiteral("target_id"), target}
    }, 30000, &finishStopRequested);
    if (!reservation.value(QStringLiteral("ok")).toBool())
    {
        if (!finishStopRequested)
            emit Send_TextBrowser_NewMessage(tr("Unable to prepare finish action: ")
                + reservation.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        return 1;
    }
    const auto release = [this, target] {
        backendClient->cancelFramesBlocking(target);
        backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("finish_action")},
            {QStringLiteral("id"), QStringLiteral("finish-release")},
            {QStringLiteral("operation"), QStringLiteral("release")},
            {QStringLiteral("target_id"), target}
        }, 30000);
    };
    if (finishStopRequested)
    {
        release();
        return 1;
    }
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("finish_action")},
        {QStringLiteral("id"), target},
        {QStringLiteral("operation"), QStringLiteral("execute")},
        {QStringLiteral("action"), action},
        {QStringLiteral("reserved"), true}
    }, 60000, &finishStopRequested);
    if (!response.value(QStringLiteral("ok")).toBool()) release();
    if (finishStopRequested) return 1;
    if (!response.value(QStringLiteral("ok")).toBool())
        emit Send_TextBrowser_NewMessage(tr("Unable to perform finish action: ")
            + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
    return 0;
}
/*
关机
保存列表,生成关机标志,关机
*/
bool MainWindow::SystemShutDown(int action)
{
    if (finishStopRequested) return false;
    QString AutoShutDown = Current_Path+"/AutoShutDown_W2xEX";
    const QJsonObject queue = Table_QueueSnapshot(Current_Path+"/FilesList_W2xEX/FilesList_W2xEX_AutoSave.ini");
    finishActionRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString requestId = finishActionRequestId;
    // The core owns the helper until it exits; Qt remains responsive.
    finishActionFuture = QtConcurrent::run([this, action, AutoShutDown, queue, requestId] {
        if (finishStopRequested) return;
        const QJsonObject reservation = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("finish_action")},
            {QStringLiteral("id"), QStringLiteral("finish-reserve")},
            {QStringLiteral("operation"), QStringLiteral("reserve")},
            {QStringLiteral("target_id"), requestId}
        }, 30000, &finishStopRequested);
        if (!reservation.value(QStringLiteral("ok")).toBool())
        {
            if (!finishStopRequested)
                emit Send_TextBrowser_NewMessage(tr("Unable to prepare finish action: ")
                    + reservation.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
            return;
        }
        if (finishStopRequested)
        {
            backendClient->cancelFramesBlocking(requestId);
            backendClient->runRequestBlocking({
                {QStringLiteral("type"), QStringLiteral("finish_action")},
                {QStringLiteral("id"), QStringLiteral("finish-release")},
                {QStringLiteral("operation"), QStringLiteral("release")},
                {QStringLiteral("target_id"), requestId}
            }, 30000);
            return;
        }
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("finish_action")},
            {QStringLiteral("id"), requestId},
            {QStringLiteral("operation"), QStringLiteral("execute")},
            {QStringLiteral("action"), action},
            {QStringLiteral("marker"), AutoShutDown},
            {QStringLiteral("queue"), queue}
        }, 60000, &finishStopRequested);
        if (!response.value(QStringLiteral("ok")).toBool())
        {
            backendClient->cancelFramesBlocking(requestId);
            backendClient->runRequestBlocking({
                {QStringLiteral("type"), QStringLiteral("finish_action")},
                {QStringLiteral("id"), QStringLiteral("finish-release")},
                {QStringLiteral("operation"), QStringLiteral("release")},
                {QStringLiteral("target_id"), requestId}
            }, 30000);
            if (!finishStopRequested)
                emit Send_TextBrowser_NewMessage(tr("Unable to perform finish action: ")
                    + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        }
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
    if (!response.value(QStringLiteral("ok")).toBool() || !data.value(QStringLiteral("notify")).isBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to check automatic shutdown recovery: ")
            + data.value(QStringLiteral("message")).toString());
        return 1;
    }
    if(data.value(QStringLiteral("notify")).toBool() || data.value(QStringLiteral("uncertain")).toBool())
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Notification"));
        if (data.value(QStringLiteral("uncertain")).toBool())
            MSG->setText(tr("An automatic shutdown was scheduled during a previous run, but its completion cannot be verified. You can manually load the saved File List to view the file processing status."));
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
