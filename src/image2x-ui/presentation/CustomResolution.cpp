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
#ifdef PLATFORM_LINUX
#include <QJsonDocument>
#include <QPersistentModelIndex>
#include <QTimer>
#include <functional>

static void correctedVideoResolution(BackendClient *backend, QObject *context, int height, int width,
    const std::function<void(int, int, bool, const QString &)> &done)
{
    if (!backend)
    {
        done(0, 0, false, QStringLiteral("Rust backend is unavailable."));
        return;
    }
    const QString socketName = backend->socketName();
    if (socketName.isEmpty())
    {
        done(0, 0, false, QStringLiteral("Rust backend socket is unavailable."));
        return;
    }
    const QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("video_resolution")},
         {QStringLiteral("id"), QStringLiteral("video-resolution")},
         {QStringLiteral("height"), height}, {QStringLiteral("width"), width}};
    auto *socket = new QLocalSocket(context);
    auto *timer = new QTimer(socket);
    timer->setSingleShot(true);
    const auto finish = [socket, timer, done](int h, int w, bool corrected, const QString &error) {
        timer->stop();
        socket->disconnect();
        socket->abort();
        socket->deleteLater();
        done(h, w, corrected, error);
    };
    QObject::connect(timer, &QTimer::timeout, socket, [finish] {
        finish(0, 0, false, QStringLiteral("Rust backend request timed out."));
    });
    QObject::connect(socket, &QLocalSocket::connected, context, [socket, request] {
        socket->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    });
    QObject::connect(socket, &QLocalSocket::errorOccurred, context,
                     [socket, finish](QLocalSocket::LocalSocketError) {
        finish(0, 0, false, socket->errorString());
    });
    QObject::connect(socket, &QLocalSocket::readyRead, context, [socket, finish] {
        if (!socket->canReadLine()) return;
        const QJsonDocument document = QJsonDocument::fromJson(socket->readLine());
        const QJsonObject response = document.object();
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        if (!document.isObject() || !response.value(QStringLiteral("ok")).toBool()
            || response.value(QStringLiteral("id")).toString() != QStringLiteral("video-resolution")
            || response.value(QStringLiteral("event")).toString() != QStringLiteral("video_resolution")
            || !data.value(QStringLiteral("height")).isDouble()
            || !data.value(QStringLiteral("width")).isDouble()
            || !data.value(QStringLiteral("corrected")).isBool())
        {
            QString error = data.value(QStringLiteral("message")).toString();
            if (error.isEmpty()) error = QStringLiteral("Invalid response from Rust backend.");
            finish(0, 0, false, error);
            return;
        }
        const int h = data.value(QStringLiteral("height")).toInt(-1);
        const int w = data.value(QStringLiteral("width")).toInt(-1);
        if (h < 0 || w < 0)
        {
            finish(0, 0, false, QStringLiteral("Invalid video dimensions from Rust backend."));
            return;
        }
        finish(h, w, data.value(QStringLiteral("corrected")).toBool(), QString());
    });
    timer->start(3000);
    socket->connectToServer(socketName);
}
#endif
/*
Apply自定义分辨率
*/
int MainWindow::CustRes_SetCustRes()
{
#ifdef PLATFORM_LINUX
    if (property("image2xVideoResolutionPending").toBool())
        return 0;
#endif
    int CustRes_height_spinBoxIntValue = ui->spinBox_CustRes_height->value();
    int CustRes_width_spinBoxIntValue = ui->spinBox_CustRes_width->value();
    QString CustRes_height_qStr = QString::number(CustRes_height_spinBoxIntValue,10);
    QString CustRes_width_qStr = QString::number(CustRes_width_spinBoxIntValue,10);
#ifdef PLATFORM_LINUX
    const bool applyToAll = ui->checkBox_custres_isAll->isChecked() && EnableApply2All_CustRes;
    const bool needsVideo = applyToAll ? Table_video_get_rowNum() > 0
        : curRow_image < 0 && curRow_gif < 0 && curRow_video >= 0;
    const int selectedVideo = curRow_video;
    QStringList videoTargets;
    QList<QPersistentModelIndex> videoIndexes;
    bool validTargets = true;
    if (needsVideo)
    {
        const int first = applyToAll ? 0 : selectedVideo;
        const int end = applyToAll ? Table_video_get_rowNum() : selectedVideo + 1;
        for (int row = first; row < end; ++row)
        {
            const QStandardItem *item = Table_model_video->item(row, 2);
            if (!item || item->text().isEmpty())
            {
                validTargets = false;
                break;
            }
            videoTargets.append(item->text());
            videoIndexes.append(QPersistentModelIndex(Table_model_video->index(row, 2)));
        }
    }
    const auto apply = [this, CustRes_height_spinBoxIntValue, CustRes_width_spinBoxIntValue,
                        CustRes_height_qStr, CustRes_width_qStr]
                       (int linuxVideoHeight, int linuxVideoWidth, bool linuxVideoCorrected,
                        bool skipNonVideo, bool onlyNonVideo) -> int {
#endif
    //========
    if(ui->checkBox_custres_isAll->isChecked()&&EnableApply2All_CustRes)
    {
        int row_count_image = Table_image_get_rowNum();
        int row_count_gif = Table_gif_get_rowNum();
        int row_count_video = Table_video_get_rowNum();
        //====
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
#ifdef PLATFORM_LINUX
        if (!skipNonVideo)
        {
#endif
        for(int i=0; i<row_count_image; i++)
        {
            QMap<QString,QString> res_map;
            //读取文件信息
            QString SourceFile_fullPath = Table_model_image->item(i,2)->text();
            CustRes_remove(SourceFile_fullPath);//移除原来的设定,防止重复
            res_map["fullpath"] = SourceFile_fullPath;
            res_map["height"] = CustRes_height_qStr;
            res_map["width"] = CustRes_width_qStr;
            Custom_resolution_list.append(res_map);
            Table_image_CustRes_rowNumInt_HeightQString_WidthQString(i,res_map["height"],res_map["width"]);
        }
        //=====
        for(int i=0; i<row_count_gif; i++)
        {
            QMap<QString,QString> res_map;
            //读取文件信息
            QString SourceFile_fullPath = Table_model_gif->item(i,2)->text();
            CustRes_remove(SourceFile_fullPath);//移除原来的设定,防止重复
            res_map["fullpath"] = SourceFile_fullPath;
            res_map["height"] = CustRes_height_qStr;
            res_map["width"] = CustRes_width_qStr;
            Custom_resolution_list.append(res_map);
            Table_gif_CustRes_rowNumInt_HeightQString_WidthQString(i,res_map["height"],res_map["width"]);
        }
#ifdef PLATFORM_LINUX
        }
        if (onlyNonVideo) return 0;
#endif
        //========
        if(row_count_video==0)//如果列表里没视频,直接return
        {
            return 0;
        }
        //读取自定义分辨率设定
        int CustRes_width_video=CustRes_width_spinBoxIntValue;
        int CustRes_height_video=CustRes_height_spinBoxIntValue;
#ifdef PLATFORM_LINUX
        CustRes_width_video = linuxVideoWidth;
        CustRes_height_video = linuxVideoHeight;
        if(linuxVideoCorrected)
#else
        //判断自定义分辨率是否包含奇数
        if(CustRes_height_spinBoxIntValue%2!=0||CustRes_width_spinBoxIntValue%2!=0)
#endif
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Warning"));
            MSG->setText(tr("When setting a custom resolution for a video, neither the height value nor the width value can be odd.\n\nTherefore, the custom resolution for video has been automatically corrected by this software."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(false);
            MSG->show();
            //自动校正分辨率
#ifndef PLATFORM_LINUX
            if(CustRes_height_video%2!=0)CustRes_height_video++;
            if(CustRes_width_video%2!=0)CustRes_width_video++;
#endif
        }
        QString CustRes_height_video_qStr = QString::number(CustRes_height_video,10);
        QString CustRes_width_video_qStr = QString::number(CustRes_width_video,10);
        //开始apply自定义分辨率设定
        for(int i=0; i<row_count_video; i++)
        {
            QMap<QString,QString> res_map;
            //读取文件信息
            QString SourceFile_fullPath = Table_model_video->item(i,2)->text();
            CustRes_remove(SourceFile_fullPath);//移除原来的设定,防止重复
            res_map["fullpath"] = SourceFile_fullPath;
            res_map["height"] = CustRes_height_video_qStr;
            res_map["width"] = CustRes_width_video_qStr;
            Custom_resolution_list.append(res_map);
            Table_video_CustRes_rowNumInt_HeightQString_WidthQString(i,res_map["height"],res_map["width"]);
        }
        return 0;
    }
    //如果没有选中任何row,则直接return
    if(curRow_image==-1&&curRow_video==-1&&curRow_gif==-1)
    {
        QMessageBox *CustRes_NoItem = new QMessageBox();
        CustRes_NoItem->setWindowTitle(tr("Error"));
        CustRes_NoItem->setText(tr("No items are currently selected."));
        CustRes_NoItem->setIcon(QMessageBox::Warning);
        CustRes_NoItem->setModal(true);
        CustRes_NoItem->show();
        return 0;
    }
    if(curRow_image >= 0)//如果已选中图片
    {
        QMap<QString,QString> res_map;
        //读取文件信息
        QString SourceFile_fullPath = Table_model_image->item(curRow_image,2)->text();
        CustRes_remove(SourceFile_fullPath);//移除原来的设定,防止重复
        res_map["fullpath"] = SourceFile_fullPath;
        res_map["height"] = CustRes_height_qStr;
        res_map["width"] = CustRes_width_qStr;
        Custom_resolution_list.append(res_map);
        Table_image_CustRes_rowNumInt_HeightQString_WidthQString(curRow_image,res_map["height"],res_map["width"]);
        return 0;
    }
    if(curRow_gif >= 0)
    {
        QMap<QString,QString> res_map;
        //读取文件信息
        QString SourceFile_fullPath = Table_model_gif->item(curRow_gif,2)->text();
        CustRes_remove(SourceFile_fullPath);//移除原来的设定,防止重复
        res_map["fullpath"] = SourceFile_fullPath;
        res_map["height"] = CustRes_height_qStr;
        res_map["width"] = CustRes_width_qStr;
        Custom_resolution_list.append(res_map);
        Table_gif_CustRes_rowNumInt_HeightQString_WidthQString(curRow_gif,res_map["height"],res_map["width"]);
        return 0;
    }
    if(curRow_video >= 0)
    {
        //读取自定义分辨率设定
        int CustRes_width_video=CustRes_width_spinBoxIntValue;
        int CustRes_height_video=CustRes_height_spinBoxIntValue;
#ifdef PLATFORM_LINUX
        CustRes_width_video = linuxVideoWidth;
        CustRes_height_video = linuxVideoHeight;
        if(linuxVideoCorrected)
#else
        //判断自定义分辨率是否包含奇数
        if(CustRes_height_spinBoxIntValue%2!=0||CustRes_width_spinBoxIntValue%2!=0)
#endif
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Warning"));
            MSG->setText(tr("When setting a custom resolution for a video, neither the height value nor the width value can be odd.\n\nTherefore, the custom resolution for video has been automatically corrected by this software."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(false);
            MSG->show();
            //自动校正分辨率
#ifndef PLATFORM_LINUX
            if(CustRes_height_video%2!=0)CustRes_height_video++;
            if(CustRes_width_video%2!=0)CustRes_width_video++;
#endif
        }
        //====
        QMap<QString,QString> res_map;
        //读取文件信息
        QString SourceFile_fullPath = Table_model_video->item(curRow_video,2)->text();
        CustRes_remove(SourceFile_fullPath);//移除原来的设定,防止重复
        res_map["fullpath"] = SourceFile_fullPath;
        res_map["height"] = QString::number(CustRes_height_video,10);
        res_map["width"] = QString::number(CustRes_width_video,10);
        Custom_resolution_list.append(res_map);
        Table_video_CustRes_rowNumInt_HeightQString_WidthQString(curRow_video,res_map["height"],res_map["width"]);
        return 0;
    }
    return 0;
#ifdef PLATFORM_LINUX
    };
    if (!needsVideo)
        return apply(0, 0, false, false, false);
    const bool applyWasEnabled = ui->pushButton_CustRes_apply->isEnabled();
    setProperty("image2xVideoResolutionPending", true);
    setProperty("image2xVideoResolutionCancelled", false);
    ui->pushButton_CustRes_apply->setEnabled(false);
    if (applyToAll)
        apply(0, 0, false, false, true);
    if (!validTargets)
    {
        setProperty("image2xVideoResolutionPending", false);
        if (applyWasEnabled && ui->pushButton_CustRes_cancel->isEnabled())
            ui->pushButton_CustRes_apply->setEnabled(true);
        QMessageBox::warning(this, tr("Error"), tr("Unable to identify the selected video items."));
        return 0;
    }
    QList<QMap<QString, QString>> previousResolutions;
    for (const QString &target : videoTargets)
        previousResolutions.append(CustRes_getResMap(target));
    correctedVideoResolution(backendClient, this, CustRes_height_spinBoxIntValue,
                             CustRes_width_spinBoxIntValue,
                             [this, applyWasEnabled, videoTargets, videoIndexes, previousResolutions]
                             (int height, int width, bool corrected, const QString &error) {
        const bool cancelled = property("image2xVideoResolutionCancelled").toBool();
        const auto finish = [this, applyWasEnabled] {
            setProperty("image2xVideoResolutionPending", false);
            setProperty("image2xVideoResolutionCancelled", false);
            if (applyWasEnabled && ui->pushButton_CustRes_cancel->isEnabled())
                ui->pushButton_CustRes_apply->setEnabled(true);
        };
        if (cancelled) { finish(); return; }
        if (!error.isEmpty())
        {
            finish();
            QMessageBox::warning(this, tr("Error"), tr("Unable to calculate video resolution: %1").arg(error));
            return;
        }
        bool unchanged = ui->pushButton_CustRes_cancel->isEnabled();
        for (int i = 0; unchanged && i < videoTargets.size(); ++i)
        {
            const QPersistentModelIndex &index = videoIndexes.at(i);
            unchanged = index.isValid() && index.model() == Table_model_video
                && index.data().toString() == videoTargets.at(i)
                && CustRes_getResMap(videoTargets.at(i)) == previousResolutions.at(i);
        }
        if (!unchanged)
        {
            finish();
            QMessageBox::warning(this, tr("Error"), tr("Video items changed before the resolution could be applied."));
            return;
        }
        if (corrected)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Warning"));
            MSG->setText(tr("When setting a custom resolution for a video, neither the height value nor the width value can be odd.\n\nTherefore, the custom resolution for video has been automatically corrected by this software."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(false);
            MSG->show();
        }
        for (int i = 0; i < videoTargets.size(); ++i)
        {
            QMap<QString, QString> res_map;
            res_map["fullpath"] = videoTargets.at(i);
            res_map["height"] = QString::number(height, 10);
            res_map["width"] = QString::number(width, 10);
            CustRes_remove(res_map["fullpath"]);
            Custom_resolution_list.append(res_map);
            Table_video_CustRes_rowNumInt_HeightQString_WidthQString(
                videoIndexes.at(i).row(), res_map["height"], res_map["width"]);
        }
        finish();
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
