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

/*
判断与github的链接状态以告知用户是否可以禁用gitee
*/
void MainWindow::on_checkBox_BanGitee_clicked()
{
    if(ui->checkBox_BanGitee->isChecked() && isConnectivityTest_RawGithubusercontentCom_Running==false)
    {
        QtConcurrent::run(this, &MainWindow::ConnectivityTest_RawGithubusercontentCom);//后台运行网络测试,判断是否可以链接raw.githubusercontent.com
    }
}
/*
Github连通性测试
*/
void MainWindow::ConnectivityTest_RawGithubusercontentCom()
{
    // Serialize connectivity checks until their network request has completed.
    QMutex_ConnectivityTest_RawGithubusercontentCom.lock();
    isConnectivityTest_RawGithubusercontentCom_Running=true;
    emit Send_TextBrowser_NewMessage(tr("Testing if your PC can connect to raw.githubusercontent.com..."));
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("check_connectivity")},
        {QStringLiteral("id"), QStringLiteral("check-connectivity")}
    }, 40000);
    if(response.value(QStringLiteral("ok")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Detection complete, your PC can connect to raw.githubusercontent.com."));
    }
    else
    {
        qWarning() << "Connectivity check failed:"
                   << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
        emit Send_TextBrowser_NewMessage(tr("Detection complete, your PC cannot connect to raw.githubusercontent.com."));
        emit Send_Unable2Connect_RawGithubusercontentCom();
    }
    //===
    isConnectivityTest_RawGithubusercontentCom_Running=false;
    QMutex_ConnectivityTest_RawGithubusercontentCom.unlock();
}
/*
Github连通性测试--提示无法连接
*/
void MainWindow::Unable2Connect_RawGithubusercontentCom()
{
    QMessageBox *MSG_2 = new QMessageBox();
    MSG_2->setWindowTitle(tr("Notification"));
    MSG_2->setText(tr("Detected that you are currently unable to connect to raw.githubusercontent.com, so enabling [Ban Gitee] won't allow the software to automatically check for updates. It is recommended that you disable [Ban Gitee]."));
    MSG_2->setIcon(QMessageBox::Warning);
    MSG_2->setModal(true);
    MSG_2->show();
}
