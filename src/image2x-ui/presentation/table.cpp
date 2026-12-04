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
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QWaitCondition>
#include <QThread>
#include <QUuid>
#include <memory>
/*
初始化tableview
*/
void MainWindow::Init_Table()
{
    Table_model_image->setColumnCount(4);
    Table_model_image->setHeaderData(0, Qt::Horizontal, tr("Image File Name"));
    Table_model_image->setHeaderData(1, Qt::Horizontal, tr("Status"));
    Table_model_image->setHeaderData(2, Qt::Horizontal, tr("Full Path"));
    Table_model_image->setHeaderData(3, Qt::Horizontal, tr("Custom resolution(Width x Height)"));
    ui->tableView_image->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft);
    ui->tableView_image->setModel(Table_model_image);
    //=================================
    Table_model_gif->setColumnCount(4);
    Table_model_gif->setHeaderData(0, Qt::Horizontal, tr("Animated Image File Name"));
    Table_model_gif->setHeaderData(1, Qt::Horizontal, tr("Status"));
    Table_model_gif->setHeaderData(2, Qt::Horizontal, tr("Full Path"));
    Table_model_gif->setHeaderData(3, Qt::Horizontal, tr("Custom resolution(Width x Height)"));
    ui->tableView_gif->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft);
    ui->tableView_gif->setModel(Table_model_gif);
    //=================================
    Table_model_video->setColumnCount(4);
    Table_model_video->setHeaderData(0, Qt::Horizontal, tr("Video File Name"));
    Table_model_video->setHeaderData(1, Qt::Horizontal, tr("Status"));
    Table_model_video->setHeaderData(2, Qt::Horizontal, tr("Full Path"));
    Table_model_video->setHeaderData(3, Qt::Horizontal, tr("Custom resolution(Width x Height)"));
    ui->tableView_video->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft);
    ui->tableView_video->setModel(Table_model_video);
    //将横向表头设置为可见
    ui->tableView_video->horizontalHeader()->setVisible(1);
    ui->tableView_gif->horizontalHeader()->setVisible(1);
    ui->tableView_image->horizontalHeader()->setVisible(1);
    //=============================================
    emit Send_Table_EnableSorting(1);//启用文件列表的排序功能
}
/*
重载Tableview下的文件数量统计
*/
int MainWindow::Table_FileCount_reload()
{
    long int filecount_image=Table_model_image->rowCount();
    long int filecount_gif=Table_model_gif->rowCount();
    long int filecount_video=Table_model_video->rowCount();
    long int filecount_total=filecount_image+filecount_gif+filecount_video;
    //====================
    // 列表内有文件
    //====================
    if(filecount_total>0)
    {
        //===========
        //显示文件数量
        //===========
        ui->label_FileCount->setVisible(1);
        ui->label_FileCount->setText(QString(tr("File count: %1")).arg(filecount_total));
        ui->label_FileCount->setToolTip(QString(tr("Image: %1\nAnimated Image: %2\nVideo: %3")).arg(filecount_image).arg(filecount_gif).arg(filecount_video));
        //=================
        //启用控制按钮
        //=================
        ui->pushButton_ClearList->setEnabled(1);
        ui->pushButton_RemoveItem->setEnabled(1);
        //===============================================
        //根据每个列表内文件数量逐个判断是否显示这个列表
        //===============================================
        int TableView_VisibleCount = 0;
        ui->label_DropFile->setVisible(0);//隐藏文件投放label
        if(filecount_image>0)
        {
            ui->tableView_image->setVisible(1);
            TableView_VisibleCount++;
        }
        else
        {
            curRow_image = -1;
            ui->tableView_image->clearSelection();
            ui->tableView_image->setVisible(0);
        }
        //===
        if(filecount_gif>0)
        {
            ui->tableView_gif->setVisible(1);
            TableView_VisibleCount++;
        }
        else
        {
            curRow_gif = -1;
            ui->tableView_gif->clearSelection();
            ui->tableView_gif->setVisible(0);
        }
        //===
        if(filecount_video>0)
        {
            ui->tableView_video->setVisible(1);
            TableView_VisibleCount++;
        }
        else
        {
            curRow_video = -1;
            ui->tableView_video->clearSelection();
            ui->tableView_video->setVisible(0);
        }
        //========================
        ui->pushButton_ResizeFilesListSplitter->setEnabled(TableView_VisibleCount>1);//当可见的文件列表数量大于1时启用重置文件列表比例按钮
        //========================
        ui->pushButton_SaveFileList->setEnabled(1);//列表内有文件时自动启用保存文件列表的按钮
    }
    //====================
    // 列表内无文件
    //====================
    else
    {
        ui->label_FileCount->setVisible(0);//隐藏文件数量label
        //===================
        // 禁用文件列表控制按钮
        //===================
        ui->pushButton_ClearList->setEnabled(0);
        ui->pushButton_RemoveItem->setEnabled(0);
        ui->pushButton_ResizeFilesListSplitter->setEnabled(0);
        //====================
        //隐藏文件列表,取消选中
        //====================
        ui->label_DropFile->setVisible(1);
        curRow_image = -1;
        ui->tableView_image->clearSelection();
        ui->tableView_image->setVisible(0);
        curRow_gif = -1;
        ui->tableView_gif->clearSelection();
        ui->tableView_gif->setVisible(0);
        curRow_video = -1;
        ui->tableView_video->clearSelection();
        ui->tableView_video->setVisible(0);
        //========================
        ui->pushButton_SaveFileList->setEnabled(0);//列表内没有文件时自动禁用保存文件列表的按钮
    }
    return 0;
}
//============================
// 插入文件
//============================
void MainWindow::Table_image_insert_fileName_fullPath(QString fileName, QString SourceFile_fullPath)
{
    mutex_Table_insert.lock();
    //=========
    int rowNum = Table_model_image->rowCount();
    Table_model_image->setItem(rowNum, 0, new QStandardItem(fileName));
    Table_model_image->setItem(rowNum, 1, new QStandardItem(""));
    Table_model_image->setItem(rowNum, 2, new QStandardItem(SourceFile_fullPath));
    Table_model_image->setItem(rowNum, 3, new QStandardItem(""));
    //========
    mutex_Table_insert.unlock();
}

void MainWindow::Table_gif_insert_fileName_fullPath(QString fileName, QString SourceFile_fullPath)
{
    mutex_Table_insert.lock();
    //=========
    int rowNum = Table_model_gif->rowCount();
    Table_model_gif->setItem(rowNum, 0, new QStandardItem(fileName));
    Table_model_gif->setItem(rowNum, 1, new QStandardItem(""));
    Table_model_gif->setItem(rowNum, 2, new QStandardItem(SourceFile_fullPath));
    Table_model_gif->setItem(rowNum, 3, new QStandardItem(""));
    //========
    mutex_Table_insert.unlock();
}

void MainWindow::Table_video_insert_fileName_fullPath(QString fileName, QString SourceFile_fullPath)
{
    mutex_Table_insert.lock();
    //=========
    int rowNum = Table_model_video->rowCount();
    Table_model_video->setItem(rowNum, 0, new QStandardItem(fileName));
    Table_model_video->setItem(rowNum, 1, new QStandardItem(""));
    Table_model_video->setItem(rowNum, 2, new QStandardItem(SourceFile_fullPath));
    Table_model_video->setItem(rowNum, 3, new QStandardItem(""));
    //========
    mutex_Table_insert.unlock();
}

bool MainWindow::Table_insert_with_timeout(const QString &kind, const QString &name, const QString &path)
{
    QStandardItemModel *model = kind == QStringLiteral("image") ? Table_model_image
        : kind == QStringLiteral("gif") ? Table_model_gif
        : kind == QStringLiteral("video") ? Table_model_video : nullptr;
    if (!model) return false;
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const int tokenRole = Qt::UserRole + 91;
    auto insert = [model, name, path, token, tokenRole]() {
        auto *item = new QStandardItem(name);
        item->setData(token, tokenRole);
        model->appendRow({item, new QStandardItem(""), new QStandardItem(path), new QStandardItem("")});
    };
    if (QThread::currentThread() == thread())
    {
        insert();
        return true;
    }
    struct Request {
        QMutex mutex;
        QWaitCondition finished;
        QElapsedTimer timer;
        bool done = false;
        bool cancelled = false;
    };
    auto request = std::make_shared<Request>();
    request->timer.start();
    QMutexLocker locker(&request->mutex);
    if (!QMetaObject::invokeMethod(this, [request, insert, model, token, tokenRole]() {
        QMutexLocker lock(&request->mutex);
        if (request->cancelled) return;
        if (request->timer.elapsed() >= 30000)
        {
            request->cancelled = true;
            request->finished.wakeOne();
            return;
        }
        lock.unlock();
        insert();
        lock.relock();
        const bool cancelled = request->cancelled;
        request->done = !cancelled;
        request->finished.wakeOne();
        lock.unlock();
        if (cancelled)
        {
            // A late completion is removed before queued UI completion can run.
            for (int row = 0; row < model->rowCount(); ++row)
                if (model->index(row, 0).data(tokenRole).toString() == token)
                {
                    model->removeRow(row);
                    break;
                }
        }
    }, Qt::QueuedConnection))
        return false;
    while (!request->done && !request->cancelled)
    {
        const qint64 remaining = 30000 - request->timer.elapsed();
        if (remaining <= 0 || !request->finished.wait(&request->mutex, static_cast<unsigned long>(remaining)))
        {
            if (!request->done) request->cancelled = true;
        }
    }
    return request->done;
}

void MainWindow::Table_image_ChangeStatus_rowNumInt_statusQString(int rowNum, QString status)
{
    ui->tableView_image->setUpdatesEnabled(false);
    Table_model_image->setItem(rowNum, 1, new QStandardItem(status));
    if(ui->checkBox_FileListAutoSlide->isChecked())
    {
        QAbstractItemModel *modessl = Table_model_image;
        QModelIndex indextemp = modessl->index(rowNum, 1);
        ui->tableView_image->scrollTo(indextemp,QAbstractItemView::PositionAtCenter);
    }
    ui->tableView_image->setUpdatesEnabled(true);
}

void MainWindow::Table_gif_ChangeStatus_rowNumInt_statusQString(int rowNum, QString status)
{
    ui->tableView_gif->setUpdatesEnabled(false);
    Table_model_gif->setItem(rowNum, 1, new QStandardItem(status));
    if(ui->checkBox_FileListAutoSlide->isChecked())
    {
        QAbstractItemModel *modessl = Table_model_gif;
        QModelIndex indextemp = modessl->index(rowNum, 1);
        ui->tableView_gif->scrollTo(indextemp,QAbstractItemView::PositionAtCenter);
    }
    ui->tableView_gif->setUpdatesEnabled(true);
}

void MainWindow::Table_video_ChangeStatus_rowNumInt_statusQString(int rowNum, QString status)
{
    ui->tableView_video->setUpdatesEnabled(false);
    Table_model_video->setItem(rowNum, 1, new QStandardItem(status));
    if(ui->checkBox_FileListAutoSlide->isChecked())
    {
        QAbstractItemModel *modessl = Table_model_video;
        QModelIndex indextemp = modessl->index(rowNum, 1);
        ui->tableView_video->scrollTo(indextemp,QAbstractItemView::PositionAtCenter);
    }
    ui->tableView_video->setUpdatesEnabled(true);
}

void MainWindow::Table_image_CustRes_rowNumInt_HeightQString_WidthQString(int rowNum, QString height, QString width)
{
    QString ResStr = width+"x"+height;
    ui->tableView_image->setUpdatesEnabled(false);
    Table_model_image->setItem(rowNum, 3, new QStandardItem(ResStr));
    ui->tableView_image->setUpdatesEnabled(true);
}

void MainWindow::Table_gif_CustRes_rowNumInt_HeightQString_WidthQString(int rowNum, QString height, QString width)
{
    QString ResStr = width+"x"+height;
    ui->tableView_gif->setUpdatesEnabled(false);
    Table_model_gif->setItem(rowNum, 3, new QStandardItem(ResStr));
    ui->tableView_gif->setUpdatesEnabled(true);
}

void MainWindow::Table_video_CustRes_rowNumInt_HeightQString_WidthQString(int rowNum, QString height, QString width)
{
    QString ResStr = width+"x"+height;
    ui->tableView_video->setUpdatesEnabled(false);
    Table_model_video->setItem(rowNum, 3, new QStandardItem(ResStr));
    ui->tableView_video->setUpdatesEnabled(true);
}

void MainWindow::Table_image_CustRes_Cancel_rowNumInt(int rowNum)
{
    ui->tableView_image->setUpdatesEnabled(false);
    Table_model_image->setItem(rowNum, 3, new QStandardItem(""));
    ui->tableView_image->setUpdatesEnabled(true);
}

void MainWindow::Table_gif_CustRes_Cancel_rowNumInt(int rowNum)
{
    ui->tableView_gif->setUpdatesEnabled(false);
    Table_model_gif->setItem(rowNum, 3, new QStandardItem(""));
    ui->tableView_gif->setUpdatesEnabled(true);
}

void MainWindow::Table_video_CustRes_Cancel_rowNumInt(int rowNum)
{
    ui->tableView_video->setUpdatesEnabled(false);
    Table_model_video->setItem(rowNum, 3, new QStandardItem(""));
    ui->tableView_video->setUpdatesEnabled(true);
}


bool MainWindow::Table_ChangeAllStatusToWaiting()
{
    // Keep the queue stable until the backend decision is applied to every model.
    QMutexLocker locker(&QMutex_Table_ChangeAllStatusToWaiting);
    const QList<QStandardItemModel *> models{Table_model_image, Table_model_gif, Table_model_video};
    QJsonArray statuses;
    for (QStandardItemModel *model : models)
        for (int row = 0; row < model->rowCount(); ++row)
            statuses.append(model->index(row, 1).data().toString());
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_waiting")},
        {QStringLiteral("id"), QStringLiteral("queue-reset")},
        {QStringLiteral("statuses"), statuses},
        {QStringLiteral("reprocess_finished"), ui->checkBox_ReProcFinFiles->isChecked()}
    }, 30000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    const QJsonArray reset = data.value(QStringLiteral("statuses")).toArray();
    if (!response.value(QStringLiteral("ok")).toBool() || reset.size() != statuses.size())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to reset file queue: ")
            + data.value(QStringLiteral("message")).toString());
        return false;
    }
    for (const QJsonValue &status : reset)
        if (!status.isString())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to reset file queue: invalid response."));
            return false;
        }
    ui_tableViews_setUpdatesEnabled(false);
    int index = 0;
    for (QStandardItemModel *model : models)
        for (int row = 0; row < model->rowCount(); ++row)
            model->setItem(row, 1, new QStandardItem(reset.at(index++).toString()));
    ui_tableViews_setUpdatesEnabled(true);
    return true;
}

void MainWindow::Table_Clear()
{
    ui_tableViews_setUpdatesEnabled(false);
    //=====
    Table_model_image->clear();
    Table_model_gif->clear();
    Table_model_video->clear();
    Init_Table();
    curRow_image = -1;
    curRow_gif = -1;
    curRow_video = -1;
    //=====
    ui_tableViews_setUpdatesEnabled(true);
}

int MainWindow::Table_image_get_rowNum()
{
    int rowNum = Table_model_image->rowCount();
    return rowNum;
}

int MainWindow::Table_gif_get_rowNum()
{
    int rowNum = Table_model_gif->rowCount();
    return rowNum;
}

int MainWindow::Table_video_get_rowNum()
{
    int rowNum = Table_model_video->rowCount();
    return rowNum;
}
//保存当前文件列表
QJsonObject MainWindow::Table_QueueSnapshot(const QString &path)
{
    QJsonObject state;
    QString error;
    if (!CustRes_snapshot(&state, &error)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolutions: ") + error);
        return {};
    }
    if (!state.value("session").isString() || state.value("session").toString().isEmpty()
        || !state.value("revision").isDouble()) {
        emit Send_TextBrowser_NewMessage(tr("Invalid custom resolution response."));
        return {};
    }
    if (!state.value("first_by_path").isObject()) {
        emit Send_TextBrowser_NewMessage(tr("Invalid custom resolution response."));
        return {};
    }
    const QJsonObject firstResolution = state.value("first_by_path").toObject();
    for (auto it = firstResolution.begin(); it != firstResolution.end(); ++it) {
        const QJsonObject entry = it.value().toObject();
        if (!it.value().isObject() || entry.value("fullpath").toString() != it.key()
            || !entry.value("height").isString() || !entry.value("width").isString()) {
            emit Send_TextBrowser_NewMessage(tr("Invalid custom resolution response."));
            return {};
        }
    }
    for (const QJsonValue &value : state.value("records").toArray()) {
        const QJsonObject entry = value.toObject();
        if (!value.isObject() || !entry.value("fullpath").isString()
            || !entry.value("height").isString() || !entry.value("width").isString()) {
            emit Send_TextBrowser_NewMessage(tr("Invalid custom resolution response."));
            return {};
        }
    }
    const QList<QStandardItemModel *> models{Table_model_image, Table_model_gif, Table_model_video};
    QJsonArray tables;
    for (QStandardItemModel *model : models)
    {
        QJsonArray rows;
        for (int i = 0; i < model->rowCount(); ++i)
        {
            const QString path = model->index(i, 2).data().toString();
            const QJsonObject record = firstResolution.value(path).toObject();
            const QString resolution = record.isEmpty() ? QString()
                : record.value("width").toString() + "x" + record.value("height").toString();
            if (model->index(i, 3).data().toString() != resolution) {
                emit Send_TextBrowser_NewMessage(tr("Unable to save the file list: ")
                    + tr("Custom resolution display is out of date."));
                return {};
            }
            rows.append(QJsonObject{
                {QStringLiteral("name"), model->index(i, 0).data().toString()},
                {QStringLiteral("status"), model->index(i, 1).data().toString()},
                {QStringLiteral("path"), path},
                {QStringLiteral("resolution"), resolution},
                {QStringLiteral("height"), QString()},
                {QStringLiteral("width"), QString()}
            });
        }
        tables.append(rows);
    }
    return {
        {QStringLiteral("path"), path},
        {QStringLiteral("tables"), tables},
        {QStringLiteral("session"), state.value("session")},
        {QStringLiteral("revision"), state.value("revision")}
    };
}

QByteArray MainWindow::Table_QueueFingerprint(const QString &path)
{
    const QJsonObject snapshot = Table_QueueSnapshot(path);
    if (snapshot.isEmpty()) return {};
    return QCryptographicHash::hash(QJsonDocument(snapshot).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
}

int MainWindow::Table_Save_Current_Table_Filelist(QString Table_FileList_ini)
{
    QJsonObject request = Table_QueueSnapshot(Table_FileList_ini);
    if (request.isEmpty()) return 1;
    request.insert(QStringLiteral("type"), QStringLiteral("storage"));
    request.insert(QStringLiteral("id"), QStringLiteral("save-queue"));
    request.insert(QStringLiteral("operation"), QStringLiteral("save_queue"));
    const QJsonObject response = backendClient->runRequestBlocking(request, 30000);
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to save file list: ")
            + response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        return 1;
    }
    return 0;
}
void MainWindow::on_pushButton_SaveFileList_clicked()
{
    const QJsonArray counts{Table_model_image->rowCount(), Table_model_gif->rowCount(),
                            Table_model_video->rowCount()};
    const auto check = [this, counts](const QJsonValue &path) {
        return backendClient->runRequestBlocking({
            {"type", "queue_save_check"}, {"id", "queue-save-check"},
            {"counts", counts}, {"path", path}
        }, 30000);
    };
    const QJsonObject eligibility = check(QJsonValue(QJsonValue::Null));
    const QJsonObject eligibilityData = eligibility.value("data").toObject();
    if (!eligibility.value("ok").toBool() || !eligibilityData.value("empty").isBool()) {
        QMessageBox::warning(this, tr("Error"), tr("Unable to inspect the file list."));
        return;
    }
    if (eligibilityData.value("empty").toBool())
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("File list is empty!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(false);
        MSG->show();
        return;
    }
    //====================== 选择保存位置 ==========================
    //生成默认保存文件的文件夹
    file_mkDir(Current_Path+"/FilesList_W2xEX");
    //保存文件弹窗
    QString FilesListFullPath = QFileDialog::getSaveFileName(this, tr("Save files list @Waifu2x-Extension-GUI"),
                                Current_Path+"/FilesList_W2xEX/FilesList_W2xEX_"+QDateTime::currentDateTime().toString("yyyy-MM-dd_hh-mm-ss")+".ini",
                                "*.ini");
    if(FilesListFullPath.trimmed()=="")return;
    //判断文件夹是否存在以及是否可写入
    const QJsonObject destination = check(FilesListFullPath);
    if (!destination.value("ok").toBool())
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("Target folder doesn't exist or unable to write to the target folder."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(false);
        MSG->show();
        return;
    }
    //======================= 开始保存 ========================
    this->setAcceptDrops(0);//禁止drop file
    pushButton_Start_setEnabled_self(0);//禁用start button
    ui->pushButton_ClearList->setEnabled(0);
    ui->pushButton_RemoveItem->setEnabled(0);
    ui->pushButton_CustRes_cancel->setEnabled(0);
    ui->pushButton_CustRes_apply->setEnabled(0);
    ui->pushButton_ReadFileList->setEnabled(0);
    ui->pushButton_SaveFileList->setEnabled(0);
    ui->pushButton_BrowserFile->setEnabled(0);
    emit Send_TextBrowser_NewMessage(tr("Write to the file, please wait."));
    if (Table_Save_Current_Table_Filelist(FilesListFullPath) == 0)
        Table_Save_Current_Table_Filelist_Finished();
    else
    {
        if (!Waifu2xMain.isRunning())
        {
            this->setAcceptDrops(true);
            ui->pushButton_ClearList->setEnabled(true);
            ui->pushButton_RemoveItem->setEnabled(true);
            ui->pushButton_ReadFileList->setEnabled(true);
            ui->pushButton_BrowserFile->setEnabled(true);
        }
        ui->pushButton_CustRes_cancel->setEnabled(true);
        ui->pushButton_CustRes_apply->setEnabled(true);
        pushButton_Start_setEnabled_self(true);
        ui->pushButton_SaveFileList->setEnabled(true);
        QMessageBox::warning(this, tr("Error"), tr("Unable to save the file list."));
    }
}
int MainWindow::Table_Save_Current_Table_Filelist_Finished()
{
    if(Waifu2xMain.isRunning()==false)
    {
        this->setAcceptDrops(1);//启用drop file
        ui->pushButton_ClearList->setEnabled(1);
        ui->pushButton_RemoveItem->setEnabled(1);
        ui->pushButton_ReadFileList->setEnabled(1);
        ui->pushButton_BrowserFile->setEnabled(1);
    }
    ui->pushButton_CustRes_cancel->setEnabled(1);
    ui->pushButton_CustRes_apply->setEnabled(1);
    pushButton_Start_setEnabled_self(1);//启用start button
    ui->pushButton_SaveFileList->setEnabled(1);
    emit Send_TextBrowser_NewMessage(tr("File list saved successfully!"));
    //===
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Notification"));
    MSG->setText(tr("File list saved successfully!"));
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
    //===
    return 0;
}
int MainWindow::Table_Read_Saved_Table_Filelist(QString Table_FileList_ini, quint64 generation)
{
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("storage")},
        {QStringLiteral("id"), QStringLiteral("load-queue")},
        {QStringLiteral("operation"), QStringLiteral("load_queue")},
        {QStringLiteral("path"), Table_FileList_ini}
    }, 30000);
    const QJsonObject metadata = response.value(QStringLiteral("data")).toObject();
    const bool valid = response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("storage")
        && metadata.value(QStringLiteral("rows")).isArray()
        && metadata.value(QStringLiteral("resolutions")).isArray();
    const QJsonArray rows = metadata.value(QStringLiteral("rows")).toArray();
    const QJsonArray resolutions = metadata.value(QStringLiteral("resolutions")).toArray();
    const QString error = metadata.value(QStringLiteral("message")).toString();
    // The receiver owns the callback; a timed-out generation cannot commit later.
    const bool queued = QMetaObject::invokeMethod(this, [this, generation, valid, rows, resolutions, error, Table_FileList_ini] {
        if (!queueRestorePending || generation != queueRestoreGeneration) return;
        if (!valid) {
            emit Send_TextBrowser_NewMessage(tr("Unable to load file list: ")
                + (error.isEmpty() ? tr("Invalid backend response.") : error));
            Table_Read_Saved_Table_Filelist_Finished(QString());
            return;
        }
        Table_StageLoadedQueue(rows, resolutions, Table_FileList_ini);
    }, Qt::QueuedConnection);
    return valid && queued ? 0 : 1;
}
int MainWindow::Table_Read_Saved_Table_Filelist_Finished(QString Table_FileList_ini)
{
    if (!queueRestorePending) return 0;
    queueRestorePending = false;
    //====
    ui->tableView_image->setUpdatesEnabled(queueRestoreUpdates.value(0));
    ui->tableView_gif->setUpdatesEnabled(queueRestoreUpdates.value(1));
    ui->tableView_video->setUpdatesEnabled(queueRestoreUpdates.value(2));
    ui->groupBox_FileList->setEnabled(queueRestoreControls.value(0));
    this->setAcceptDrops(queueRestoreDrops);
    pushButton_Start_setEnabled_self(queueRestoreControls.value(1));
    ui->pushButton_CustRes_cancel->setEnabled(queueRestoreControls.value(2));
    ui->pushButton_CustRes_apply->setEnabled(queueRestoreControls.value(3));
    ui->pushButton_ReadFileList->setEnabled(queueRestoreControls.value(4));
    ui->pushButton_SaveFileList->setEnabled(queueRestoreControls.value(5));
    ui->pushButton_BrowserFile->setEnabled(queueRestoreControls.value(6));
    if(Table_FileList_ini.isEmpty())
    {
        return 0;
    }
    Progressbar_MaxVal = 0;
    progressbar_clear();
    //=================
    int rowCount_image = Table_model_image->rowCount();
    int rowCount_gif = Table_model_gif->rowCount();
    int rowCount_video = Table_model_video->rowCount();
    if(rowCount_image>0)
    {
        ui->label_DropFile->setVisible(0);//隐藏文件投放label
        ui->tableView_image->setVisible(1);
    }
    //========= gif ========
    if(rowCount_gif>0)
    {
        ui->label_DropFile->setVisible(0);//隐藏文件投放label
        ui->tableView_gif->setVisible(1);
    }
    //========= video ========
    if(rowCount_video>0)
    {
        ui->label_DropFile->setVisible(0);//隐藏文件投放label
        ui->tableView_video->setVisible(1);
    }
    //====================
    ui->tableView_gif->scrollToBottom();
    ui->tableView_image->scrollToBottom();
    ui->tableView_video->scrollToBottom();
    QScrollBar *image_ScrBar = ui->tableView_image->horizontalScrollBar();
    image_ScrBar->setValue(0);
    QScrollBar *gif_ScrBar = ui->tableView_gif->horizontalScrollBar();
    gif_ScrBar->setValue(0);
    QScrollBar *video_ScrBar = ui->tableView_video->horizontalScrollBar();
    video_ScrBar->setValue(0);
    //============
    Send_TextBrowser_NewMessage(tr("File list update is complete!"));
    //====
    progressbar_SetToMax(Progressbar_MaxVal);
    Progressbar_MaxVal = 0;

    //====
    if(rowCount_image<=0&&rowCount_video<=0&&rowCount_gif<=0)
    {
        Send_TextBrowser_NewMessage(tr("The file list saved last time is empty."));
        progressbar_clear();
    }
    //==
    Table_FileCount_reload();
    //===
    return 0;
}
void MainWindow::on_tableView_image_doubleClicked(const QModelIndex &)
{
    if(curRow_image==-1)return;
    QModelIndex a;
    on_tableView_image_pressed(a);
}
void MainWindow::on_tableView_gif_doubleClicked(const QModelIndex &)
{
    if(curRow_gif==-1)return;
    QModelIndex a;
    on_tableView_gif_pressed(a);
}
void MainWindow::on_tableView_video_doubleClicked(const QModelIndex &)
{
    if(curRow_video==-1)return;
    QModelIndex a;
    on_tableView_video_pressed(a);
}
void MainWindow::on_tableView_image_pressed(const QModelIndex &)
{
    curRow_image = ui->tableView_image->currentIndex().row();
    curRow_gif = -1;
    curRow_video = -1;
    ui->tableView_gif->clearSelection();
    ui->tableView_video->clearSelection();
}
void MainWindow::on_tableView_gif_pressed(const QModelIndex &)
{
    curRow_gif = ui->tableView_gif->currentIndex().row();
    curRow_image = -1;
    curRow_video = -1;
    ui->tableView_image->clearSelection();
    ui->tableView_video->clearSelection();
}
void MainWindow::on_tableView_video_pressed(const QModelIndex &)
{
    curRow_video = ui->tableView_video->currentIndex().row();
    curRow_image = -1;
    curRow_gif = -1;
    ui->tableView_image->clearSelection();
    ui->tableView_gif->clearSelection();
}
/*
启用 or 禁用 三个文件列表的排序功能
*/
void MainWindow::Table_EnableSorting(bool EnableSorting)
{
    ui->tableView_video->horizontalHeader()->setSortIndicatorShown(EnableSorting);
    ui->tableView_gif->horizontalHeader()->setSortIndicatorShown(EnableSorting);
    ui->tableView_image->horizontalHeader()->setSortIndicatorShown(EnableSorting);
    //=====
    ui->tableView_image->setSortingEnabled(EnableSorting);
    ui->tableView_gif->setSortingEnabled(EnableSorting);
    ui->tableView_video->setSortingEnabled(EnableSorting);
}
/*
启用/禁用 文件列表table的UI更新
*/
void MainWindow::ui_tableViews_setUpdatesEnabled(bool isEnabled)
{
    ui->tableView_video->setUpdatesEnabled(isEnabled);
    ui->tableView_gif->setUpdatesEnabled(isEnabled);
    ui->tableView_image->setUpdatesEnabled(isEnabled);
}
