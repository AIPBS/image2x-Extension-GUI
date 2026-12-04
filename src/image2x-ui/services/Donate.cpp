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
/*
online update for QR Code at donate tab
*/
int MainWindow::Donate_DownloadOnlineQRCode()
{
    emit Send_TextBrowser_NewMessage(tr("Starting to update Top Supporters List."));
    emit Send_TextBrowser_NewMessage(tr("Starting to download QR Code image(for [Donate] tab) from Github."));
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("donation_assets")},
        {QStringLiteral("id"), QStringLiteral("donation-assets")},
        {QStringLiteral("directory"), Current_Path},
        {QStringLiteral("allow_gitee"), !ui->checkBox_BanGitee->isChecked()}
    }, 160000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    for (const QJsonValue &diagnostic : data.value(QStringLiteral("diagnostics")).toArray())
        qWarning().noquote() << diagnostic.toString();
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to update Top Supporters List."));
        emit Send_Donate_ReplaceQRCode("");
        return 0;
    }
    emit Send_TextBrowser_NewMessage(data.value(QStringLiteral("list_downloaded")).toBool()
        ? tr("Successfully updated Top Supporters List.") : tr("Unable to update Top Supporters List."));
    if (data.value(QStringLiteral("github_qr")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Successfully downloaded QR Code image from Github."));
        emit Send_Donate_ReplaceQRCode(Current_Path + "/Online_Donate_QRCode_Github.jpg");
        return 1;
    }
    emit Send_TextBrowser_NewMessage(tr("Unable to download QR Code image from Github."));
    if (data.value(QStringLiteral("gitee_attempted")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Starting to download QR Code image(for [Donate] tab) from Gitee."));
        if (data.value(QStringLiteral("gitee_qr")).toBool())
        {
            emit Send_TextBrowser_NewMessage(tr("Successfully downloaded QR Code image from Gitee."));
            emit Send_Donate_ReplaceQRCode(Current_Path + "/Online_Donate_QRCode_Gitee.jpg");
            return 1;
        }
        emit Send_TextBrowser_NewMessage(tr("Unable to download QR Code image from Gitee."));
    }
    emit Send_Donate_ReplaceQRCode("");
    return 0;
}

void MainWindow::Donate_ReplaceQRCode(QString QRCodePath)
{
    if(QRCodePath!="")ui->label_DonateQRCode->setStyleSheet("image: url(\""+QRCodePath+"\");");
    //=================================
    if(isFirstTimeStart)return;
    ui->tabWidget->setCurrentIndex(0);
    emit Send_SystemTray_NewMessage(tr("Please donate to support developers, so we can bring further update for this software, thank you!"));
    if(QRandomGenerator::global()->bounded(1000000)<250000)FinishedProcessing_DN();
}

void MainWindow::FinishedProcessing_DN()
{
    QMessageBox Msg(QMessageBox::Question, QString(tr("Notification")+" @Waifu2x-Extension-GUI"), QString(tr("Please donate to support the developers, so we can bring further updates for this software, thank you!\n\n"
                    "If you don't wanna see this notification anymore, you can get the Premium version by support me on Patreon.")));
    Msg.setIcon(QMessageBox::Information);
    QAbstractButton *pYesBtn = Msg.addButton(QString(" "+tr("Get Premium version")+" "), QMessageBox::YesRole);
    Msg.addButton(QString(" "+tr("Maybe later")+" "), QMessageBox::NoRole);
    Msg.exec();
    if (Msg.clickedButton() == pYesBtn)QDesktopServices::openUrl(QUrl("https://www.patreon.com/aaronfeng"));
}

void MainWindow::on_pushButton_Patreon_clicked()
{
    QDesktopServices::openUrl(QUrl("https://www.patreon.com/aaronfeng"));
}

void MainWindow::on_pushButton_SupportersList_clicked()
{
    TopSupportersList_widget = new TopSupportersList;
    TopSupportersList *widget = TopSupportersList_widget;
    const QString requestId = QStringLiteral("supporters-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    connect(backendClient, &BackendClient::eventReceived, widget,
            [widget, requestId](const QJsonObject &response) {
        if (response.value(QStringLiteral("id")).toString() != requestId)
            return;
        if (!response.value(QStringLiteral("ok")).toBool()) {
            qWarning().noquote() << "Unable to read supporters list:"
                                 << response.value(QStringLiteral("data")).toObject()
                                        .value(QStringLiteral("message")).toString();
            return;
        }
        const QJsonValue text = response.value(QStringLiteral("data")).toObject()
                                    .value(QStringLiteral("text"));
        if (text.isString())
            widget->setSupporters(text.toString());
    });
    if (backendClient->isConnected())
        backendClient->requestSupporters(requestId);
    else
        connect(backendClient, &BackendClient::ready, widget, [this, requestId] {
            backendClient->requestSupporters(requestId);
        });
    TopSupportersList_widget->show();
}
