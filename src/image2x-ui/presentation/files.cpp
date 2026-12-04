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

static bool fileOperation(BackendClient *backend, const QString &operation, const QString &path,
                          const QString &message = QString())
{
    if (!backend)
        return false;
    QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("file_operation")},
        {QStringLiteral("id"), QStringLiteral("file-operation")},
        {QStringLiteral("operation"), operation},
        {QStringLiteral("path"), path},
        {QStringLiteral("message"), message}
    };
    const QJsonObject response = operation == QStringLiteral("trash")
        ? backend->runDestructiveBlocking(request, 120000)
        : backend->runRequestBlocking(request, 120000);
    const bool success = response.value(QStringLiteral("ok")).toBool()
        && (operation == QStringLiteral("trash") || response.value(QStringLiteral("id")).toString() == QStringLiteral("file-operation"))
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("file_operation");
    if (!success)
        qWarning() << "Filesystem operation failed:" << operation << path
                   << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
    return success;
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    //如果为文件，则支持拖放
    if (event->mimeData()->hasFormat("text/uri-list"))
        event->acceptProposedAction();
}
/*
拖放文件event
*/
void MainWindow::dropEvent(QDropEvent *event)
{
    if (inputDiscoveryActive) {
        emit Send_TextBrowser_NewMessage(tr("A file scan is already in progress."));
        return;
    }
    QList<QUrl> urls = event->mimeData()->urls();
    if(urls.isEmpty())
        return;
    QStringList paths;
    for (const QUrl &url : urls)
        paths.append(url.toLocalFile());
    startInputDiscovery(paths, ui->checkBox_ScanSubFolders->isChecked());
}
/*
读取urls
善后
*/
void MainWindow::Read_urls_finfished(bool success)
{
    //================== 解除界面管制 ========================
    ui_tableViews_setUpdatesEnabled(true);
    //===
    ui->groupBox_Setting->setEnabled(1);
    ui->groupBox_FileList->setEnabled(1);
    pushButton_Start_setEnabled_self(1);
    ui->groupBox_InputExt->setEnabled(1);
    ui->checkBox_ScanSubFolders->setEnabled(1);
    this->setAcceptDrops(1);
    ui->label_DropFile->setText(tr("Drag and drop files or folders here\n(Image, GIF and Video)"));
    if (success) emit Send_TextBrowser_NewMessage(tr("Add file complete."));
    //===================================================
    Progressbar_MaxVal = 0;

    progressbar_clear();
    //======================
    //如果没有增加任何文件
    if(AddNew_gif==false&&AddNew_image==false&&AddNew_video==false)
    {
        if (!success)
        {
            Table_FileCount_reload();
            return;
        }
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("The file format is not supported, please enter supported file format, or add more file extensions yourself."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
        return;
    }
    if(AddNew_image)
    {
        ui->label_DropFile->setVisible(0);//隐藏文件投放label
        ui->tableView_image->setVisible(1);
    }
    if(AddNew_gif)
    {
        ui->label_DropFile->setVisible(0);//隐藏文件投放label
        ui->tableView_gif->setVisible(1);
    }
    if(AddNew_video)
    {
        ui->label_DropFile->setVisible(0);//隐藏文件投放label
        ui->tableView_video->setVisible(1);
    }
    //===================
    ui->tableView_gif->scrollToBottom();
    ui->tableView_image->scrollToBottom();
    ui->tableView_video->scrollToBottom();
    QScrollBar *image_ScrBar = ui->tableView_image->horizontalScrollBar();
    image_ScrBar->setValue(0);
    QScrollBar *gif_ScrBar = ui->tableView_gif->horizontalScrollBar();
    gif_ScrBar->setValue(0);
    QScrollBar *video_ScrBar = ui->tableView_video->horizontalScrollBar();
    video_ScrBar->setValue(0);
    //==========
    AddNew_image=false;
    AddNew_gif=false;
    AddNew_video=false;
    //============
    Table_FileCount_reload();
}


/*
文件夹是否存在
*/
bool MainWindow::file_isDirExist(QString SourceFile_fullPath)
{
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("file_operation")},
        {QStringLiteral("id"), QStringLiteral("directory-exists")},
        {QStringLiteral("operation"), QStringLiteral("directory_exists")},
        {QStringLiteral("path"), SourceFile_fullPath}
    }, 30000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || !data.value(QStringLiteral("exists")).isBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect directory: ")
            + data.value(QStringLiteral("message")).toString());
        return false;
    }
    return data.value(QStringLiteral("exists")).toBool();
}
/*
创建文件夹
*/
void MainWindow::file_mkDir(QString SourceFile_fullPath)
{
    fileOperation(backendClient, QStringLiteral("make_directory"), SourceFile_fullPath);
}
/*
文件夹是为空
*/
bool MainWindow::file_isDirEmpty(QString FolderPath)
{
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("file_operation")},
        {QStringLiteral("id"), QStringLiteral("directory-empty")},
        {QStringLiteral("operation"), QStringLiteral("directory_empty")},
        {QStringLiteral("path"), FolderPath}
    }, 30000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || !data.value(QStringLiteral("empty")).isBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect directory: ")
            + data.value(QStringLiteral("message")).toString());
        return false;
    }
    return data.value(QStringLiteral("empty")).toBool();
}

/*
删除文件夹
*/
bool MainWindow::file_DelDir(const QString &path)
{
    return fileOperation(backendClient, QStringLiteral("remove_directory"), path);
}
/*
重写的获取basename函数
*/
QString MainWindow::file_getBaseName(QString path)
{
    QFileInfo fileinfo(path);
    QString file_fullname = fileinfo.fileName();
    QStringList parts = file_fullname.split(".");
    QString file_basename="";
    for(int i=0; i<(parts.size()-1); i++)
    {
        file_basename+=parts.at(i);
        file_basename+=".";
    }
    if(file_basename.right(1)==".")
    {
        file_basename = file_basename.left(file_basename.length() - 1);
    }
    return file_basename;
}
/*
移动文件到回收站
*/
bool MainWindow::file_MoveToTrash( QString file )
{
    if (!backendClient) return false;
    const QJsonObject response = backendClient->runDestructiveBlocking({
        {"type", "file_operation"}, {"operation", "trash"}, {"path", file}
    }, 120000);
    const bool success = response.value("ok").toBool()
        && response.value("event").toString() == "file_operation";
    if (!success)
        emit Send_TextBrowser_NewMessage(tr("Unable to move the original file to the recycle bin: ") + file
            + " " + response.value("data").toObject().value("message").toString());
    return success;
}

bool MainWindow::file_RemoveOriginal(const QString &file, const QString &output)
{
    if (!backendClient) return false;
    const QJsonObject response = backendClient->runDestructiveBlocking({
        {"type", "file_operation"}, {"id", "remove-original"}, {"operation", "remove_file"},
        {"path", file}, {"output", output}
    }, 120000);
    const bool success = response.value("ok").toBool()
        && response.value("event").toString() == "file_operation";
    if (!success)
        emit Send_TextBrowser_NewMessage(tr("Unable to delete the original file: ") + file
            + " " + response.value("data").toObject().value("message").toString());
    return success;
}

bool MainWindow::file_TrashOriginal(const QString &file, const QString &output)
{
    if (!backendClient) return false;
    const QJsonObject response = backendClient->runDestructiveBlocking({
        {"type", "file_operation"}, {"operation", "trash_original"},
        {"path", file}, {"output", output}
    }, 120000);
    const bool success = response.value("ok").toBool()
        && response.value("event").toString() == "file_operation";
    if (!success)
        emit Send_TextBrowser_NewMessage(tr("Unable to recycle the original file: ") + file
            + " " + response.value("data").toObject().value("message").toString());
    return success;
}

/*
获取文件夹路径(去除末尾的"/")
*/
QString MainWindow::file_getFolderPath(QFileInfo fileInfo)
{
    QString folder_path = fileInfo.path();
    if(folder_path.right(1)=="/")
    {
        folder_path = folder_path.left(folder_path.length() - 1);
    }
    return folder_path;
}
/*
检测文件夹是否可写入
*/
bool MainWindow::file_isDirWritable(QString DirPath)
{
    return fileOperation(backendClient, QStringLiteral("directory_writable"), DirPath);
}
/*
判断当前处理的文件所在的文件夹是否可以写入
*/
#ifndef PLATFORM_LINUX
bool MainWindow::file_isFilesFolderWritable_row_image(int rowNum)
{
    QString SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    if(fileOperation(backendClient, QStringLiteral("source_directory_writable"), SourceFile_fullPath))
    {
        return true;
    }
    else
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Insufficient permissions, administrator permissions is needed.]"));
        QString status = "Failed";
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, status);
        return false;
    }
}

bool MainWindow::file_isFilesFolderWritable_row_gif(int rowNum)
{
    QString SourceFile_fullPath = Table_model_gif->item(rowNum,2)->text();
    if(fileOperation(backendClient, QStringLiteral("source_directory_writable"), SourceFile_fullPath))
    {
        return true;
    }
    else
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Insufficient permissions, administrator permissions is needed.]"));
        QString status = "Failed";
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, status);
        return false;
    }
}

bool MainWindow::file_isFilesFolderWritable_row_video(int rowNum)
{
    QString SourceFile_fullPath = Table_model_video->item(rowNum,2)->text();
    if(fileOperation(backendClient, QStringLiteral("source_directory_writable"), SourceFile_fullPath))
    {
        return true;
    }
    else
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Insufficient permissions, administrator permissions is needed.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        return false;
    }
}
#endif

bool MainWindow::file_OpenFolder(QString FolderPath)
{
    if (!file_isDirExist(FolderPath))
        return false;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(FolderPath.trimmed()).absoluteFilePath()));
}

bool MainWindow::file_OpenFilesFolder(QString FilePath)
{
    QFileInfo finfo = QFileInfo(FilePath);
    return file_OpenFolder(file_getFolderPath(finfo));
}

bool MainWindow::file_OpenFile(QString FilePath)
{
    if (!QFile::exists(FilePath))
        return false;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(FilePath).absoluteFilePath()));
}

bool MainWindow::file_generateMarkFile(QString FileFullPath,QString Msg)
{
    return fileOperation(backendClient, QStringLiteral("write_marker"), FileFullPath, Msg);
}
