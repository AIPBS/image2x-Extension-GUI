#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QJsonArray>

static QJsonObject discoverFiles(BackendClient *backend, const QString &path, bool recursive,
                                 const QString &images, const QString &videos,
                                 const QList<QStandardItemModel *> &models)
{
    if (!backend)
        return {};
    QJsonArray existing;
    for (const QStandardItemModel *model : models)
        for (int row = 0; row < model->rowCount(); ++row)
            existing.append(model->index(row, 2).data().toString());
    return backend->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("discover_files")},
        {QStringLiteral("id"), QStringLiteral("discover-files")},
        {QStringLiteral("path"), path},
        {QStringLiteral("recursive"), recursive},
        {QStringLiteral("image_extensions"), images},
        {QStringLiteral("video_extensions"), videos},
        {QStringLiteral("existing_paths"), existing}
    }, 120000);
}

/*
添加文件&文件夹
*/
void MainWindow::Add_File_Folder(QString Full_Path)
{
    const QJsonObject response = discoverFiles(backendClient, Full_Path, false,
                                                ui->Ext_image->text(), ui->Ext_video->text(),
                                                {Table_model_image, Table_model_gif, Table_model_video});
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to scan files: ")
                                        + response.value(QStringLiteral("data")).toObject()
                                              .value(QStringLiteral("message")).toString());
        return;
    }
    for (const QJsonValue &value : response.value(QStringLiteral("data")).toObject()
                                      .value(QStringLiteral("files")).toArray())
    {
        const QJsonObject file = value.toObject();
        FileList_Add(file.value(QStringLiteral("name")).toString(),
                     file.value(QStringLiteral("path")).toString(),
                     file.value(QStringLiteral("kind")).toString(),
                     file.value(QStringLiteral("duplicate")).toBool());
    }
}
/*
添加文件&文件夹
扫描子文件夹
*/
void MainWindow::Add_File_Folder_IncludeSubFolder(QString Full_Path)
{
    const QJsonObject response = discoverFiles(backendClient, Full_Path, true,
                                                ui->Ext_image->text(), ui->Ext_video->text(),
                                                {Table_model_image, Table_model_gif, Table_model_video});
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to scan files: ")
                                        + response.value(QStringLiteral("data")).toObject()
                                              .value(QStringLiteral("message")).toString());
        return;
    }
    for (const QJsonValue &value : response.value(QStringLiteral("data")).toObject()
                                      .value(QStringLiteral("files")).toArray())
    {
        const QJsonObject file = value.toObject();
        FileList_Add(file.value(QStringLiteral("name")).toString(),
                     file.value(QStringLiteral("path")).toString(),
                     file.value(QStringLiteral("kind")).toString(),
                     file.value(QStringLiteral("duplicate")).toBool());
    }
}
/*
扫描文件夹下文件名列表(无过滤
*/
QStringList MainWindow::file_getFileNames_in_Folder_nofilter(QString path)
{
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
        return {};
    }
    QStringList names;
    for (const QJsonValue &name : data.value(QStringLiteral("names")).toArray())
    {
        if (!name.isString())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to list directory: invalid file name."));
            return {};
        }
        names.append(name.toString());
    }
    return names;
}

/*
向文件列表和table添加文件
*/
int MainWindow::FileList_Add(QString fileName, QString SourceFile_fullPath, QString kind, bool duplicate)
{
    if (kind == QStringLiteral("image")) AddNew_image = true;
    else if (kind == QStringLiteral("video")) AddNew_video = true;
    else if (kind == QStringLiteral("gif")) AddNew_gif = true;
    else return 0;
    if (!duplicate)
    {
        mutex_Table_insert_finished.lock();
        Table_insert_finished = false;
        mutex_Table_insert_finished.unlock();
        if (kind == QStringLiteral("image"))
            emit Send_Table_image_insert_fileName_fullPath(fileName, SourceFile_fullPath);
        else if (kind == QStringLiteral("video"))
            emit Send_Table_video_insert_fileName_fullPath(fileName, SourceFile_fullPath);
        else
            emit Send_Table_gif_insert_fileName_fullPath(fileName, SourceFile_fullPath);
        while (!Table_insert_finished) Delay_msec_sleep(10);
    }
    return 0;
}
