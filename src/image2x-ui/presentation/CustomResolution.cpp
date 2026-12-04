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

int MainWindow::CustRes_SetCustRes()
{
    return CustRes_RequestSelection(false);
}

int MainWindow::CustRes_CancelCustRes()
{
    return CustRes_RequestSelection(true);
}

int MainWindow::CustRes_RequestSelection(bool cancel)
{
    // A later request invalidates an earlier reply, including a pending apply.
    const quint64 generation = property("resolutionGeneration").toULongLong() + 1;
    setProperty("resolutionGeneration", QVariant::fromValue(generation));
    if (!backendClient || backendClient->socketName().isEmpty()) {
        QMessageBox::warning(this, tr("Error"), tr("Rust backend is unavailable."));
        return 0;
    }
    QStandardItemModel *models[] = {Table_model_image, Table_model_gif, Table_model_video};
    QJsonArray counts;
    QList<QList<QPersistentModelIndex>> indexes;
    QList<QList<QString>> paths;
    QList<QList<QMap<QString, QString>>> previous;
    for (QStandardItemModel *model : models) {
        counts.append(model->rowCount());
        QList<QPersistentModelIndex> modelIndexes;
        QList<QString> modelPaths;
        QList<QMap<QString, QString>> modelPrevious;
        for (int row = 0; row < model->rowCount(); ++row) {
            const QPersistentModelIndex index(model->index(row, 2));
            const QString path = index.data().toString();
            modelIndexes.append(index);
            modelPaths.append(path);
            modelPrevious.append(CustRes_getResMap(path));
        }
        indexes.append(modelIndexes);
        paths.append(modelPaths);
        previous.append(modelPrevious);
    }
    const QJsonObject request{{"type", "resolution_selection"}, {"id", "resolution-selection"},
        {"apply_all", ui->checkBox_custres_isAll->isChecked() && EnableApply2All_CustRes},
        {"counts", counts}, {"selected", QJsonArray{curRow_image, curRow_gif, curRow_video}},
        {"cancel", cancel}, {"height", ui->spinBox_CustRes_height->value()},
        {"width", ui->spinBox_CustRes_width->value()}};
    auto *socket = new QLocalSocket(this);
    auto *timer = new QTimer(socket);
    timer->setSingleShot(true);
    // Socket and timer are children of the window and are destroyed with it.
    const auto finish = [this, socket, timer, generation](const QString &error) {
        timer->stop();
        socket->disconnect();
        socket->abort();
        socket->deleteLater();
        if (!error.isEmpty() && property("resolutionGeneration").toULongLong() == generation)
            QMessageBox::warning(this, tr("Error"), error);
    };
    connect(timer, &QTimer::timeout, socket, [finish] {
        finish(tr("Rust backend request timed out."));
    });
    connect(socket, &QLocalSocket::connected, socket, [socket, request] {
        socket->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(socket, &QLocalSocket::errorOccurred, socket, [socket, finish](QLocalSocket::LocalSocketError) {
        finish(socket->errorString());
    });
    connect(socket, &QLocalSocket::readyRead, socket,
            [this, socket, finish, generation, indexes, paths, previous, cancel] {
        if (!socket->canReadLine()) return;
        const QJsonDocument document = QJsonDocument::fromJson(socket->readLine());
        const QJsonObject response = document.object();
        const QJsonObject data = response.value("data").toObject();
        if (property("resolutionGeneration").toULongLong() != generation) {
            finish(QString());
            return;
        }
        if (!ui->pushButton_CustRes_cancel->isEnabled()) {
            finish(tr("Items changed before the resolution could be applied."));
            return;
        }
        if (!document.isObject() || !response.value("ok").toBool()
            || response.value("id").toString() != "resolution-selection"
            || response.value("event").toString() != "resolution_selection"
            || !data.value("actions").isArray() || !data.value("cancel").isBool()
            || data.value("cancel").toBool() != cancel || !data.value("corrected").isBool()) {
            QString error = data.value("message").toString();
            finish(error.isEmpty() ? tr("Invalid response from Rust backend.") : error);
            return;
        }
        const QJsonArray actions = data.value("actions").toArray();
        for (const QJsonValue &value : actions) {
            const QJsonObject action = value.toObject();
            const int kind = action.value("kind").toInt(-1);
            const int row = action.value("row").toInt(-1);
            if (!value.isObject() || kind < 0 || kind >= indexes.size() || row < 0
                || row >= indexes.at(kind).size() || !action.value("height").isDouble()
                || !action.value("width").isDouble() || action.value("height").toInt(-1) < 0
                || action.value("width").toInt(-1) < 0 || paths.at(kind).at(row).isEmpty()
                || !indexes.at(kind).at(row).isValid()
                || indexes.at(kind).at(row).data().toString() != paths.at(kind).at(row)
                || CustRes_getResMap(paths.at(kind).at(row)) != previous.at(kind).at(row)) {
                finish(tr("Items changed before the resolution could be applied."));
                return;
            }
        }
        if (data.value("corrected").toBool()) {
            auto *message = new QMessageBox(QMessageBox::Warning, tr("Warning"),
                tr("When setting a custom resolution for a video, neither the height value nor the width value can be odd.\n\nTherefore, the custom resolution for video has been automatically corrected by this software."),
                QMessageBox::Ok, this);
            message->setAttribute(Qt::WA_DeleteOnClose);
            message->show();
        }
        for (const QJsonValue &value : actions) {
            const QJsonObject action = value.toObject();
            const int kind = action.value("kind").toInt();
            const int originalRow = action.value("row").toInt();
            const int row = indexes.at(kind).at(originalRow).row();
            const QString path = paths.at(kind).at(originalRow);
            CustRes_remove(path);
            if (cancel) {
                if (kind == 0) Table_image_CustRes_Cancel_rowNumInt(row);
                else if (kind == 1) Table_gif_CustRes_Cancel_rowNumInt(row);
                else Table_video_CustRes_Cancel_rowNumInt(row);
            } else {
                const QString height = QString::number(action.value("height").toInt());
                const QString width = QString::number(action.value("width").toInt());
                Custom_resolution_list.append({{"fullpath", path}, {"height", height}, {"width", width}});
                if (kind == 0) Table_image_CustRes_rowNumInt_HeightQString_WidthQString(row, height, width);
                else if (kind == 1) Table_gif_CustRes_rowNumInt_HeightQString_WidthQString(row, height, width);
                else Table_video_CustRes_rowNumInt_HeightQString_WidthQString(row, height, width);
            }
        }
        finish(QString());
    });
    return 0;
#endif
}
/*
取消 自定义分辨率设定
*/
int MainWindow::CustRes_CancelCustRes()
{
#ifdef PLATFORM_LINUX
    if (property("image2xVideoResolutionPending").toBool())
        setProperty("image2xVideoResolutionCancelled", true);
#endif
    if(ui->checkBox_custres_isAll->isChecked()&&EnableApply2All_CustRes)
    {
        int row_count_image = Table_image_get_rowNum();
        int row_count_gif = Table_gif_get_rowNum();
        int row_count_video = Table_video_get_rowNum();
        if((row_count_image+row_count_gif+row_count_video)==0)
        {
            QMessageBox *CustRes_NoItem = new QMessageBox();
            CustRes_NoItem->setWindowTitle(tr("Error"));
            CustRes_NoItem->setText(tr("No items are in the list."));
            CustRes_NoItem->setIcon(QMessageBox::Warning);
            CustRes_NoItem->setModal(true);
            CustRes_NoItem->show();
            return 0;
        }
        //====
        for(int i=0; i<row_count_image; i++)
        {
            CustRes_remove(Table_model_image->item(i,2)->text());//从自定义分辨率列表移除
            Table_image_CustRes_Cancel_rowNumInt(i);//清空指定row的自定义分辨率
        }
        for(int i=0; i<row_count_gif; i++)
        {
            CustRes_remove(Table_model_gif->item(i,2)->text());//从自定义分辨率列表移除
            Table_gif_CustRes_Cancel_rowNumInt(i);//清空指定row的自定义分辨率
        }
        for(int i=0; i<row_count_video; i++)
        {
            CustRes_remove(Table_model_video->item(i,2)->text());//从自定义分辨率列表移除
            Table_video_CustRes_Cancel_rowNumInt(i);//清空指定row的自定义分辨率
        }
        return 0;
    }
    //如果没有任何选中的,则弹窗后return
    if(curRow_image==-1&&curRow_video==-1&&curRow_gif==-1)
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Error"));
        MSG->setText(tr("No items are currently selected."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
        return 0;
    }
    if(curRow_image >= 0)//如果已选中图片
    {
        QString SourceFile_fullPath = Table_model_image->item(curRow_image,2)->text();
        CustRes_remove(SourceFile_fullPath);//从自定义分辨率列表移除
        Table_image_CustRes_Cancel_rowNumInt(curRow_image);//清空指定row的自定义分辨率
        return 0;
    }
    if(curRow_gif >= 0)
    {
        QString SourceFile_fullPath = Table_model_gif->item(curRow_gif,2)->text();
        CustRes_remove(SourceFile_fullPath);//从自定义分辨率列表移除
        Table_gif_CustRes_Cancel_rowNumInt(curRow_gif);//清空指定row的自定义分辨率
        return 0;
    }
    if(curRow_video >= 0)
    {
        QString SourceFile_fullPath = Table_model_video->item(curRow_video,2)->text();
        CustRes_remove(SourceFile_fullPath);//从自定义分辨率列表移除
        Table_video_CustRes_Cancel_rowNumInt(curRow_video);//清空指定row的自定义分辨率
        return 0;
    }
    return 0;
}

void MainWindow::CustRes_remove(QString fullpath)
{
    for(int i=0; i<Custom_resolution_list.size(); i++)
    {
        QMap<QString, QString> map_res = Custom_resolution_list.at(i);
        if(map_res["fullpath"]==fullpath)
        {
            Custom_resolution_list.removeAll(map_res);
        }
    }
}

bool MainWindow::CustRes_isContained(QString fullpath)
{
    for(int i=0; i<Custom_resolution_list.size(); i++)
    {
        QMap<QString, QString> map_res = Custom_resolution_list.at(i);
        if(map_res["fullpath"]==fullpath)
        {
            return true;
        }
    }
    return false;
}

QMap<QString, QString> MainWindow::CustRes_getResMap(QString fullpath)
{
    for(int i=0; i<Custom_resolution_list.size(); i++)
    {
        QMap<QString, QString> map_res = Custom_resolution_list.at(i);
        if(map_res["fullpath"]==fullpath)
        {
            return map_res;
        }
    }
    QMap<QString, QString> empty;
    empty.clear();
    return empty;
}

int MainWindow::CustRes_CalNewScaleRatio(QString fullpath,int Height_new,int width_new)
{
    int original_height = 0;
    int original_width = 0;
    //===================== 判断文件类型,获取分辨率 =============================
    //判断是否为图片或gif
    QFileInfo fileinfo(fullpath);
    QString file_ext_lower = fileinfo.suffix();
    QString Ext_image_str = ui->Ext_image->text();
    QStringList nameFilters_image = Ext_image_str.split(":");
    if (nameFilters_image.contains(file_ext_lower) || file_ext_lower=="gif" || file_ext_lower=="apng")
    {
        //是图片或动态图
        const auto res_map = Image_Gif_Read_Resolution(fullpath);
        if (!res_map) return 0;
        original_height = res_map->value("height");
        original_width = res_map->value("width");
    }
    else//不是图片&动态图就是视频了
    {
        QMap<QString,int> res_map = video_get_Resolution(fullpath);
        original_height = res_map["height"];
        original_width = res_map["width"];
    }
    //获取失败
    if(original_height<=0||original_width<=0)
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+fullpath+tr("] [Unable to get resolution.]"));
        return 0;
    }
#ifdef PLATFORM_LINUX
    if (!backendClient) {
        emit Send_TextBrowser_NewMessage(tr("Rust backend is unavailable."));
        return 0;
    }
    const QJsonObject request{{"type", "scale_resolution"}, {"id", "scale-resolution"},
        {"original_height", original_height}, {"original_width", original_width},
        {"height", Height_new}, {"width", width_new}, {"video", false}};
    const QJsonObject response = backendClient->runRequestBlocking(request, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("event").toString() != "scale_resolution"
        || !data.value("ratio").isDouble() || data.value("ratio").toInt() < 1) {
        emit Send_TextBrowser_NewMessage(tr("Unable to calculate scale ratio: ") + data.value("message").toString());
        return 0;
    }
    return data.value("ratio").toInt();
#else
    //=====================分别计算高和宽的放大倍数=======================
    //==== 高 ======
    int ScaleRatio_height;
    double ScaleRatio_height_double = (double)Height_new/(double)original_height;
    if((ScaleRatio_height_double-(int)ScaleRatio_height_double)>0)
    {
        ScaleRatio_height = (int)(ScaleRatio_height_double)+1;
    }
    else
    {
        ScaleRatio_height = (int)(ScaleRatio_height_double);
    }
    //==== 宽 ======
    int ScaleRatio_width;
    double ScaleRatio_width_double = (double)width_new/(double)original_width;
    if((ScaleRatio_width_double-(int)ScaleRatio_width_double)>0)
    {
        ScaleRatio_width = (int)(ScaleRatio_width_double)+1;
    }
    else
    {
        ScaleRatio_width = (int)(ScaleRatio_width_double);
    }
    //========================比较决定取哪个放大倍数值返回=====================
    if((ScaleRatio_height<=1)&&(ScaleRatio_width<=1))
    {
        return 1;
    }
    if(ScaleRatio_height>=ScaleRatio_width)
    {
        return ScaleRatio_height;
    }
    else
    {
        return ScaleRatio_width;
    }
#endif
}

QMap<QString, QString> MainWindow::DoubleScaleRatio_Cal_NewScaleRatio_NewHW(QString fullpath,double ScaleRatio_double)
{
    QMap<QString, QString> Res_map;
    //===========
    int original_height = 0;
    int original_width = 0;
    //===================== 判断文件类型,获取分辨率 =============================
    bool isVideo=false;
    //判断是否为图片或gif
    QFileInfo fileinfo(fullpath);
    QString file_ext_lower = fileinfo.suffix();
    QString Ext_image_str = ui->Ext_image->text();
    QStringList nameFilters_image = Ext_image_str.split(":");
    if (nameFilters_image.contains(file_ext_lower) || file_ext_lower=="gif" || file_ext_lower=="apng")
    {
        //是图片或动态图
        const auto res_map = Image_Gif_Read_Resolution(fullpath);
        if (!res_map) return {};
        original_height = res_map->value("height");
        original_width = res_map->value("width");
    }
    else//不是图片&动态图就是视频了
    {
        isVideo=true;
        QMap<QString,int> res_map = video_get_Resolution(fullpath);
        original_height = res_map["height"];
        original_width = res_map["width"];
    }
    //获取失败
    if(original_height<=0||original_width<=0)
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+fullpath+tr("] [Unable to get resolution.]"));
        Res_map.clear();
        return Res_map;
    }
#ifdef PLATFORM_LINUX
    if (!backendClient) {
        emit Send_TextBrowser_NewMessage(tr("Rust backend is unavailable."));
        return {};
    }
    const QJsonObject request{{"type", "scale_resolution"}, {"id", "scale-resolution"},
        {"original_height", original_height}, {"original_width", original_width},
        {"scale", ScaleRatio_double}, {"video", isVideo}};
    const QJsonObject response = backendClient->runRequestBlocking(request, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("event").toString() != "scale_resolution"
        || !data.value("height").isDouble() || !data.value("width").isDouble()
        || !data.value("ratio").isDouble() || data.value("ratio").toInt() < 1) {
        emit Send_TextBrowser_NewMessage(tr("Unable to calculate scale ratio: ") + data.value("message").toString());
        return {};
    }
    Res_map["Height_new"] = QString::number(data.value("height").toInt());
    Res_map["width_new"] = QString::number(data.value("width").toInt());
    Res_map["ScaleRatio"] = QString::number(data.value("ratio").toInt());
    return Res_map;
#else
    //========= 计算新的高度宽度 ==================
    int Height_new = ScaleRatio_double * original_height;
    int width_new = ScaleRatio_double * original_width;
    if(isVideo == true)
    {
        if(Height_new%2!=0)Height_new++;
        if(width_new%2!=0)width_new++;
    }
    Res_map["Height_new"] = QString::number(Height_new,10);
    Res_map["width_new"] = QString::number(width_new,10);
    //=====================分别计算高和宽的放大倍数=======================
    //==== 高 ======
    int ScaleRatio_height;
    double ScaleRatio_height_double = (double)Height_new/(double)original_height;
    if((ScaleRatio_height_double-(int)ScaleRatio_height_double)>0)
    {
        ScaleRatio_height = (int)(ScaleRatio_height_double)+1;
    }
    else
    {
        ScaleRatio_height = (int)(ScaleRatio_height_double);
    }
    //==== 宽 ======
    int ScaleRatio_width;
    double ScaleRatio_width_double = (double)width_new/(double)original_width;
    if((ScaleRatio_width_double-(int)ScaleRatio_width_double)>0)
    {
        ScaleRatio_width = (int)(ScaleRatio_width_double)+1;
    }
    else
    {
        ScaleRatio_width = (int)(ScaleRatio_width_double);
    }
    //========================比较决定取哪个放大倍数值返回=====================
    if((ScaleRatio_height<=1)&&(ScaleRatio_width<=1))
    {
        Res_map["ScaleRatio"] = QString::number(1,10);
        return Res_map;
    }
    if(ScaleRatio_height>=ScaleRatio_width)
    {
        Res_map["ScaleRatio"] = QString::number(ScaleRatio_height,10);
        return Res_map;
    }
    else
    {
        Res_map["ScaleRatio"] = QString::number(ScaleRatio_width,10);
        return Res_map;
    }
#endif
}
