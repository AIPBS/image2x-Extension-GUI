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
#include <QJsonDocument>
#include <QPersistentModelIndex>
#include <QTimer>

void MainWindow::Init_ActionsMenu_checkBox_DelOriginal()
{
    QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setText(tr("Move to Recycle Bin."));
    QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setCheckable(1);
    //===
    ui->checkBox_DelOriginal->addAction(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal);
}

void MainWindow::Init_ActionsMenu_checkBox_ReplaceOriginalFile()
{
    QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->setText(tr("Move to Recycle Bin."));
    QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->setCheckable(1);
    //===
    ui->checkBox_ReplaceOriginalFile->addAction(QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile);
}

void MainWindow::Init_ActionsMenu_pushButton_RemoveItem()
{
    RemoveALL_image->setText(tr("Remove all Image files."));
    RemoveALL_gif->setText(tr("Remove all Animated Image files."));
    RemoveALL_video->setText(tr("Remove all Video files."));
    //==============
    //==============
    connect(RemoveALL_image, SIGNAL(triggered()), this, SLOT(RemoveALL_image_slot()),Qt::UniqueConnection);
    connect(RemoveALL_gif, SIGNAL(triggered()), this, SLOT(RemoveALL_gif_slot()),Qt::UniqueConnection);
    connect(RemoveALL_video, SIGNAL(triggered()), this, SLOT(RemoveALL_video_slot()),Qt::UniqueConnection);
    //==============
    ui->pushButton_RemoveItem->addAction(RemoveALL_image);
    ui->pushButton_RemoveItem->addAction(RemoveALL_gif);
    ui->pushButton_RemoveItem->addAction(RemoveALL_video);
}

void MainWindow::RemoveALL_image_slot() { RemoveAllCategory(0); }
void MainWindow::RemoveALL_gif_slot() { RemoveAllCategory(1); }
void MainWindow::RemoveALL_video_slot() { RemoveAllCategory(2); }

void MainWindow::RemoveAllCategory(int kind)
{
    if (queueRestorePending || property("queueRemovalPending").toBool()) return;
    if (!backendClient || backendClient->socketName().isEmpty()) {
        QMessageBox::warning(this, tr("Error"), tr("Rust backend is unavailable."));
        return;
    }
    const QList<QStandardItemModel *> models{Table_model_image, Table_model_gif, Table_model_video};
    QJsonArray counts;
    for (QStandardItemModel *model : models) counts.append(model->rowCount());
    QStringList paths;
    QJsonArray pathValues;
    for (int row = 0; row < models.at(kind)->rowCount(); ++row) {
        const QString path = models.at(kind)->index(row, 2).data().toString();
        paths.append(path);
        pathValues.append(path);
    }
    QJsonObject state;
    QString stateError;
    if (!CustRes_snapshot(&state, &stateError)) {
        QMessageBox::warning(this, tr("Error"), stateError);
        return;
    }
    const QJsonValue revision = state.value("revision");
    const QJsonArray resolutions = state.value("records").toArray();
    const QJsonObject request{{"type", "queue_remove_category"}, {"id", "queue-remove-category"},
        {"counts", counts}, {"kind", kind}, {"paths", pathValues}, {"resolutions", resolutions}};
    auto *socket = new QLocalSocket(this);
    auto *timer = new QTimer(socket);
    timer->setSingleShot(true);
    setProperty("queueRemovalPending", true);
    for (QStandardItemModel *model : models) {
        const auto changed = [socket] { socket->setProperty("queueRowsChanged", true); };
        connect(model, &QAbstractItemModel::rowsAboutToBeInserted, socket, changed);
        connect(model, &QAbstractItemModel::rowsAboutToBeRemoved, socket, changed);
        connect(model, &QAbstractItemModel::rowsAboutToBeMoved, socket, changed);
        connect(model, &QAbstractItemModel::modelAboutToBeReset, socket, changed);
        connect(model, &QAbstractItemModel::layoutAboutToBeChanged, socket, changed);
    }
    // The window owns the request socket, and its timer dies with the socket.
    const auto finish = [this, socket, timer](const QString &error) {
        timer->stop();
        socket->disconnect();
        socket->abort();
        socket->deleteLater();
        setProperty("queueRemovalPending", false);
        if (!error.isEmpty()) QMessageBox::warning(this, tr("Error"), error);
    };
    connect(timer, &QTimer::timeout, socket, [finish] { finish(tr("Rust backend request timed out.")); });
    connect(socket, &QLocalSocket::connected, socket, [socket, request] {
        socket->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(socket, &QLocalSocket::errorOccurred, socket, [socket, finish](QLocalSocket::LocalSocketError) {
        finish(socket->errorString());
    });
    connect(socket, &QLocalSocket::readyRead, socket,
            [this, socket, finish, models, counts, kind, paths, resolutions, revision] {
        if (!socket->canReadLine()) return;
        const QJsonDocument document = QJsonDocument::fromJson(socket->readLine());
        const QJsonObject response = document.object();
        const QJsonObject data = response.value("data").toObject();
        if (!document.isObject() || !response.value("ok").toBool()
            || response.value("id").toString() != "queue-remove-category"
            || response.value("event").toString() != "queue_remove_category"
            || !data.value("kept").isArray() || !data.value("clear_all").isBool()) {
            const QString error = data.value("message").toString();
            finish(error.isEmpty() ? tr("Invalid response from Rust backend.") : error);
            return;
        }
        bool unchanged = !socket->property("queueRowsChanged").toBool();
        for (int i = 0; unchanged && i < models.size(); ++i)
            unchanged = models.at(i)->rowCount() == counts.at(i).toInt();
        for (int i = 0; unchanged && i < paths.size(); ++i)
            unchanged = models.at(kind)->index(i, 2).data().toString() == paths.at(i);
        if (!unchanged || !ui->pushButton_RemoveItem->isEnabled()) {
            finish(tr("File list changed before removal could be applied."));
            return;
        }
        QJsonArray retained;
        int last = -1;
        for (const QJsonValue &value : data.value("kept").toArray()) {
            const int index = value.toInt(-1);
            if (!value.isDouble() || index <= last || index >= resolutions.size()) {
                finish(tr("Invalid response from Rust backend."));
                return;
            }
            retained.append(resolutions.at(index));
            last = index;
        }
        QString error;
        if (!CustRes_mutate({{"action", "restore"}, {"revision", revision},
                             {"records", retained}}, &error)) {
            finish(error);
            return;
        }
        QJsonArray removedRecords;
        for (const QString &path : paths) removedRecords.append(QJsonObject{{"fullpath", path}});
        CustRes_renderPaths(removedRecords, true);
        QJsonArray survivingRecords;
        for (int i = retained.size() - 1; i >= 0; --i)
            survivingRecords.append(retained.at(i));
        CustRes_renderPaths(survivingRecords, false);
        if (models.at(kind)->rowCount() > 0) {
            models.at(kind)->clear();
            Init_Table();
            if (kind == 0) { curRow_image = -1; ui->tableView_image->clearSelection(); ui->tableView_image->setVisible(false); }
            else if (kind == 1) { curRow_gif = -1; ui->tableView_gif->clearSelection(); ui->tableView_gif->setVisible(false); }
            else { curRow_video = -1; ui->tableView_video->clearSelection(); ui->tableView_video->setVisible(false); }
        }
        Table_FileCount_reload();
        if (data.value("clear_all").toBool()) {
            curRow_image = curRow_gif = curRow_video = -1;
            Table_Clear();
            ui->label_DropFile->setVisible(true);
            ui->tableView_gif->setVisible(false);
            ui->tableView_image->setVisible(false);
            ui->tableView_video->setVisible(false);
            Table_FileCount_reload();
            progressbar_clear();
        }
        finish(QString());
    });
    timer->start(3000);
    socket->connectToServer(backendClient->socketName());
}

void MainWindow::Init_ActionsMenu_lineEdit_outputPath()
{
    OpenFolder_lineEdit_outputPath->setText(tr("Open output path"));
    connect(OpenFolder_lineEdit_outputPath, SIGNAL(triggered()), this, SLOT(OpenOutputFolder()),Qt::UniqueConnection);
    ui->lineEdit_outputPath->addAction(OpenFolder_lineEdit_outputPath);
}

void MainWindow::OpenOutputFolder()
{
    QString OutPutPath=ui->lineEdit_outputPath->text();
    if(file_OpenFolder(OutPutPath)==false)
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("Output path doesn\'t exists!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(false);
        MSG->show();
    }
}

void MainWindow::Init_ActionsMenu_FilesList()
{
    OpenFile_QAction_FileList->setText(tr("Open file"));
    connect(OpenFile_QAction_FileList, SIGNAL(triggered()), this, SLOT(OpenSelectedFile_FilesList()),Qt::UniqueConnection);
    ui->tableView_image->addAction(OpenFile_QAction_FileList);
    ui->tableView_gif->addAction(OpenFile_QAction_FileList);
    ui->tableView_video->addAction(OpenFile_QAction_FileList);
    //===
    OpenFilesFolder_QAction_FileList->setText(tr("Open folder"));
    connect(OpenFilesFolder_QAction_FileList, SIGNAL(triggered()), this, SLOT(OpenSelectedFilesFolder_FilesList()),Qt::UniqueConnection);
    ui->tableView_image->addAction(OpenFilesFolder_QAction_FileList);
    ui->tableView_gif->addAction(OpenFilesFolder_QAction_FileList);
    ui->tableView_video->addAction(OpenFilesFolder_QAction_FileList);
    //===
    RemoveFile_FilesList_QAction_FileList->setText(tr("Remove from list [Delete]"));
    connect(RemoveFile_FilesList_QAction_FileList, SIGNAL(triggered()), this, SLOT(on_pushButton_RemoveItem_clicked()),Qt::UniqueConnection);
    ui->tableView_image->addAction(RemoveFile_FilesList_QAction_FileList);
    ui->tableView_gif->addAction(RemoveFile_FilesList_QAction_FileList);
    ui->tableView_video->addAction(RemoveFile_FilesList_QAction_FileList);
    //===
    Apply_CustRes_QAction_FileList->setText(tr("Apply custom resolution [Ctrl+A]"));
    connect(Apply_CustRes_QAction_FileList, SIGNAL(triggered()), this, SLOT(Apply_CustRes_QAction_FileList_slot()),Qt::UniqueConnection);
    ui->tableView_image->addAction(Apply_CustRes_QAction_FileList);
    ui->tableView_gif->addAction(Apply_CustRes_QAction_FileList);
    ui->tableView_video->addAction(Apply_CustRes_QAction_FileList);
    //===
    Cancel_CustRes_QAction_FileList->setText(tr("Cancel custom resolution [Ctrl+C]"));
    connect(Cancel_CustRes_QAction_FileList, SIGNAL(triggered()), this, SLOT(Cancel_CustRes_QAction_FileList_slot()),Qt::UniqueConnection);
    ui->tableView_image->addAction(Cancel_CustRes_QAction_FileList);
    ui->tableView_gif->addAction(Cancel_CustRes_QAction_FileList);
    ui->tableView_video->addAction(Cancel_CustRes_QAction_FileList);
}
void MainWindow::Apply_CustRes_QAction_FileList_slot()
{
    EnableApply2All_CustRes=false;
    on_pushButton_CustRes_apply_clicked();
    EnableApply2All_CustRes=true;
}
void MainWindow::Cancel_CustRes_QAction_FileList_slot()
{
    EnableApply2All_CustRes=false;
    on_pushButton_CustRes_cancel_clicked();
    EnableApply2All_CustRes=true;
}
void MainWindow::OpenSelectedFile_FilesList() { OpenSelectedPath(false); }
void MainWindow::OpenSelectedFilesFolder_FilesList() { OpenSelectedPath(true); }

void MainWindow::OpenSelectedPath(bool folder)
{
    const QList<QStandardItemModel *> models{Table_model_image, Table_model_gif, Table_model_video};
    const QJsonArray selected{curRow_image, curRow_gif, curRow_video};
    int selectedKind = -1;
    int selectedCount = 0;
    for (int i = 0; i < selected.size(); ++i) {
        if (selected.at(i).toInt() >= 0) {
            selectedKind = i;
            ++selectedCount;
        }
    }
    if (selectedCount == 0) {
        ui->tableView_image->clearSelection();
        ui->tableView_gif->clearSelection();
        ui->tableView_video->clearSelection();
        QMessageBox::warning(this, tr("Warning"), tr("No items are currently selected."));
        return;
    }
    if (selectedCount == 1) {
        const QModelIndex index = models.at(selectedKind)->index(selected.at(selectedKind).toInt(), 2);
        if (!index.isValid()) {
            QMessageBox::warning(this, tr("Error"), tr("File selection changed before it could be opened."));
            return;
        }
        const QString selectedPath = index.data().toString();
        if (selectedPath.isEmpty()) {
            OpenSelectedFile_FailedWarning_FilesList();
            return;
        }
        const QFileInfo info(selectedPath);
        const QString path = folder ? info.absolutePath() : info.absoluteFilePath();
        const QFileInfo target(path);
        if (!(folder ? target.isDir() : target.exists())
            || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            OpenSelectedFile_FailedWarning_FilesList();
        return;
    }
    if (!backendClient || backendClient->socketName().isEmpty()) {
        QMessageBox::warning(this, tr("Error"), tr("Rust backend is unavailable."));
        return;
    }
    QJsonArray counts;
    QList<QPersistentModelIndex> indexes;
    QStringList paths;
    for (int i = 0; i < models.size(); ++i) {
        counts.append(models.at(i)->rowCount());
        QPersistentModelIndex index(models.at(i)->index(selected.at(i).toInt(), 2));
        indexes.append(index);
        paths.append(index.data().toString());
    }
    const QJsonObject request{{"type", "queue_open_selection"}, {"id", "queue-open-selection"},
        {"selected", selected}, {"counts", counts}};
    auto *socket = new QLocalSocket(this);
    auto *timer = new QTimer(socket);
    timer->setSingleShot(true);
    // The window owns this request until its socket is closed or the window is destroyed.
    const auto finish = [this, socket, timer](const QString &error) {
        timer->stop(); socket->disconnect(); socket->abort(); socket->deleteLater();
        if (!error.isEmpty()) QMessageBox::warning(this, tr("Error"), error);
    };
    connect(timer, &QTimer::timeout, socket, [finish] { finish(tr("Rust backend request timed out.")); });
    connect(socket, &QLocalSocket::connected, socket, [socket, request] {
        socket->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(socket, &QLocalSocket::errorOccurred, socket, [socket, finish](QLocalSocket::LocalSocketError) {
        finish(socket->errorString());
    });
    connect(socket, &QLocalSocket::readyRead, socket,
            [this, socket, finish, selected, indexes, paths, folder] {
        if (!socket->canReadLine()) return;
        const QJsonDocument document = QJsonDocument::fromJson(socket->readLine());
        const QJsonObject response = document.object();
        const QJsonObject data = response.value("data").toObject();
        if (!document.isObject() || !response.value("ok").toBool()
            || response.value("id").toString() != "queue-open-selection"
            || response.value("event").toString() != "queue_open_selection"
            || !data.value("selected").isBool()) {
            const QString error = data.value("message").toString();
            finish(error.isEmpty() ? tr("Invalid response from Rust backend.") : error);
            return;
        }
        if (QJsonArray{curRow_image, curRow_gif, curRow_video} != selected) {
            finish(tr("File selection changed before it could be opened."));
            return;
        }
        if (!data.value("selected").toBool()) {
            ui->tableView_image->clearSelection(); ui->tableView_gif->clearSelection(); ui->tableView_video->clearSelection();
            finish(QString());
            QMessageBox::warning(this, tr("Warning"), tr("No items are currently selected."));
            return;
        }
        const int kind = data.value("kind").toInt(-1);
        const int row = data.value("row").toInt(-1);
        if (!data.value("kind").isDouble() || !data.value("row").isDouble()
            || kind < 0 || kind >= indexes.size() || row != selected.at(kind).toInt()
            || !indexes.at(kind).isValid() || indexes.at(kind).row() != row
            || indexes.at(kind).data().toString() != paths.at(kind)) {
            finish(tr("File selection changed before it could be opened."));
            return;
        }
        const QString path = paths.at(kind);
        finish(QString());
        if (!(folder ? file_OpenFilesFolder(path) : file_OpenFile(path)))
            OpenSelectedFile_FailedWarning_FilesList();
    });
    timer->start(3000);
    socket->connectToServer(backendClient->socketName());
}

void MainWindow::OpenSelectedFile_FailedWarning_FilesList()
{
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Error"));
    MSG->setText(tr("Target file(folder) doesn\'t exists!"));
    MSG->setIcon(QMessageBox::Warning);
    MSG->setModal(false);
    MSG->show();
}
