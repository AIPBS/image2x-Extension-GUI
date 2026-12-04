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
#include "animation_request.h"
/*
根据行数从自定义分辨率列表移除gif文件
*/
bool MainWindow::Gif_RemoveFromCustResList(int RowNumber)
{
    QString SourceFile_fullPath = Table_model_gif->item(RowNumber,2)->text();
    QString error;
    if (!CustRes_removeTemporary(SourceFile_fullPath, &error)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to remove temporary resolution: ") + error);
        return false;
    }
    return true;
}

/*
当gif没有自定义分辨率且此时放大倍率为double,则计算一个添加到自定义列表里
*/
std::optional<bool> MainWindow::Gif_DoubleScaleRatioPrep(int RowNumber)
{
    QString SourceFile_fullPath = Table_model_gif->item(RowNumber,2)->text();
    const auto resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        return std::nullopt;
    }
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        return false;
    }
    else
    {
        //===================== 获取分辨率 =============================
        const auto Map_OrgRes = Image_Gif_Read_Resolution(SourceFile_fullPath);
        if (!Map_OrgRes) return std::nullopt;
        //========= 计算新的高度宽度 ==================
        double ScaleRatio_double = ui->doubleSpinBox_ScaleRatio_gif->value();
        int Height_new = qRound(ScaleRatio_double * Map_OrgRes->value("height"));
        int width_new = qRound(ScaleRatio_double * Map_OrgRes->value("width"));
        if(Height_new<1 || width_new<1)
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to calculate GIF dimensions: ") + SourceFile_fullPath);
            return std::nullopt;
        }
        //======== 存入自定义分辨率列表中 ============
        QMap<QString,QString> res_map;
        res_map["fullpath"] = SourceFile_fullPath;
        res_map["height"] = QString::number(Height_new,10);
        res_map["width"] = QString::number(width_new,10);
        QString error;
        if (!CustRes_setTemporary(res_map, &error)) {
            emit Send_TextBrowser_NewMessage(tr("Unable to set temporary resolution: ") + error);
            return std::nullopt;
        }
        //=========
        return true;
    }
}
/*
获取gif帧间隔时间
*/
int MainWindow::Gif_getDuration(QString gifPath)
{
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "duration"}, {"input", gifPath}}, [this] { return waifu2x_STOP || QProcess_stop; });
    return response.value("data").toObject().value("duration").toInt();
}
/*
获取gif帧数量的位数
*/
int MainWindow::Gif_getFrameDigits(QString gifPath)
{
#ifdef PLATFORM_LINUX
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "frame_digits"}, {"input", gifPath}});
    return response.value("data").toObject().value("digits").toInt();
#else
    QMovie movie(gifPath);
    int FrameCount=1+(int)log10(movie.frameCount());//获取frame位数
    return FrameCount;
#endif
}
/*
拆分gif
*/
void MainWindow::Gif_splitGif(QString gifPath,QString SplitFramesFolderPath)
{
#ifdef PLATFORM_LINUX
    emit Send_TextBrowser_NewMessage(tr("Start splitting GIF:[")+gifPath+"]");
    AnimationRequest::run(backendClient, {{"operation", "split"}, {"input", gifPath}, {"folder", SplitFramesFolderPath}, {"format", "gif"}}, [this] { return waifu2x_STOP || QProcess_stop; });
#else
    emit Send_TextBrowser_NewMessage(tr("Start splitting GIF:[")+gifPath+"]");
    int FrameDigits = Gif_getFrameDigits(gifPath);
    //删除并新建帧文件夹
    file_DelDir(SplitFramesFolderPath);
    file_mkDir(SplitFramesFolderPath);
    //开始用convert处理
    QString program = Current_Path+"/convert_waifu2xEX.exe";
    QString cmd = "\"" + program + "\"" + " -coalesce " + "\"" + gifPath + "\"" + " " + "\"" + SplitFramesFolderPath + "/%0"+QString::number(FrameDigits,10)+"d.png\"";
    QProcess *SplitGIF=new QProcess();
    StartProcessCommand(SplitGIF, cmd);
    while(!SplitGIF->waitForStarted(100)&&!QProcess_stop) {}
    while(!SplitGIF->waitForFinished(100)&&!QProcess_stop) {}
    if(file_isDirEmpty(SplitFramesFolderPath))//如果拆分失败,尝试win7兼容指令
    {
        QString cmd = "\"" + program + "\"" + " -coalesce " + "\"" + gifPath + "\"" + " " + "\"" + SplitFramesFolderPath + "/%%0"+QString::number(FrameDigits,10)+"d.png\"";
        QProcess *SplitGIF=new QProcess();
        StartProcessCommand(SplitGIF, cmd);
        while(!SplitGIF->waitForStarted(100)&&!QProcess_stop) {}
        while(!SplitGIF->waitForFinished(100)&&!QProcess_stop) {}
    }
    emit Send_TextBrowser_NewMessage(tr("Finish splitting GIF:[")+gifPath+"]");
#endif
}
/*
组装gif
*/
bool MainWindow::Gif_assembleGif(QString ResGifPath,QString ScaledFramesPath,int Duration,bool CustRes_isEnabled,int CustRes_height,int CustRes_width,bool isOverScaled,QString SourceGifFullPath)
{
#ifdef PLATFORM_LINUX
    const QString aspect = CustRes_AspectRatioMode == Qt::IgnoreAspectRatio ? "ignore"
        : CustRes_AspectRatioMode == Qt::KeepAspectRatio ? "fit" : "expand";
    const QJsonObject policy = AnimationRequest::flow(backendClient, {{"action", "geometry"}, {"source", SourceGifFullPath},
        {"scale", int(ui->doubleSpinBox_ScaleRatio_gif->value())}, {"overscaled", isOverScaled}, {"gif", true}, {"aspect", aspect},
        {"custom_width", CustRes_isEnabled ? QJsonValue(CustRes_width) : QJsonValue()},
        {"custom_height", CustRes_isEnabled ? QJsonValue(CustRes_height) : QJsonValue()}});
    if (!policy.value("ok").toBool()) return false;
    const QString geometry = policy.value("data").toObject().value("geometry").toString();
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "assemble_gif"}, {"input", SourceGifFullPath}, {"folder", ScaledFramesPath}, {"output", ResGifPath}, {"delay", Duration}, {"geometry", geometry}}, [this] { return waifu2x_STOP || QProcess_stop; });
    return response.value("ok").toBool();
#else
    emit Send_TextBrowser_NewMessage(tr("Start to assemble GIF:[")+ResGifPath+"]");
    //===============================
    QString resize_cmd ="";
    QString program = Current_Path+"/convert_waifu2xEX.exe";
    if(ui->checkBox_DisableResize_gif->isChecked()==false)
    {
        if(CustRes_isEnabled || isOverScaled)
        {
            if(isOverScaled==true && CustRes_isEnabled==false)
            {
                const auto res_map = Image_Gif_Read_Resolution(SourceGifFullPath);
                if (!res_map) return false;
                int OriginalScaleRatio = ui->doubleSpinBox_ScaleRatio_gif->value();
                resize_cmd =" -resize "+QString::number(res_map->value("width")*OriginalScaleRatio,10)+"x"+QString::number(res_map->value("height")*OriginalScaleRatio,10)+"! ";
            }
            if(CustRes_AspectRatioMode==Qt::IgnoreAspectRatio && CustRes_isEnabled==true)
            {
                resize_cmd =" -resize "+QString::number(CustRes_width,10)+"x"+QString::number(CustRes_height,10)+"! ";
            }
            if(CustRes_AspectRatioMode==Qt::KeepAspectRatio && CustRes_isEnabled==true)
            {
                resize_cmd =" -resize "+QString::number(CustRes_width,10)+"x"+QString::number(CustRes_height,10)+" ";
            }
            if(CustRes_AspectRatioMode==Qt::KeepAspectRatioByExpanding && CustRes_isEnabled==true)
            {
                if(CustRes_width>CustRes_height)
                {
                    resize_cmd =" -resize "+QString::number(CustRes_width,10)+" ";
                }
                else
                {
                    resize_cmd =" -resize x"+QString::number(CustRes_height,10)+" ";
                }
            }
        }
        QString cmd = "\"" + program + "\" "+resize_cmd+" -delay " + QString::number(Duration, 10) + " -loop 0 \"" + ScaledFramesPath + "/*png\" \""+ResGifPath+"\"";
        QProcess *AssembleGIF=new QProcess();
        StartProcessCommand(AssembleGIF, cmd);
        while(!AssembleGIF->waitForStarted(100)&&!QProcess_stop) {}
        while(!AssembleGIF->waitForFinished(100)&&!QProcess_stop) {}
        //======= 纠正文件名称错误(当 结果gif文件路径内有 % 符号时) ======
        if(QFile::exists(ResGifPath)==false)
        {
            QFileInfo fileinfo(ResGifPath);
            QString file_name = file_getBaseName(ResGifPath);
            QString file_ext = fileinfo.suffix();
            QString file_path = file_getFolderPath(fileinfo);
            QString ActualResGifPath = file_path + "/" + file_name + "-0." + file_ext;
            if(QFile::exists(ActualResGifPath)==true)
            {
                QFile::rename(ActualResGifPath,ResGifPath);
            }
        }
        if(QFile::exists(ResGifPath))
        {
            emit Send_TextBrowser_NewMessage(tr("Finish assembling GIF:[")+ResGifPath+"]");
            return true;
        }
        AssembleGIF->kill();
    }
    //自行调整图片大小再组装
    if(CustRes_isEnabled || isOverScaled)
    {
        int New_width=0;
        int New_height=0;
        if(isOverScaled==true && CustRes_isEnabled==false)
        {
            const auto res_map = Image_Gif_Read_Resolution(SourceGifFullPath);
            if (!res_map) return false;
            int OriginalScaleRatio = ui->doubleSpinBox_ScaleRatio_gif->value();
            New_width = res_map->value("width")*OriginalScaleRatio;
            New_height = res_map->value("height")*OriginalScaleRatio;
        }
        if(CustRes_isEnabled==true)
        {
            New_width = CustRes_width;
            New_height = CustRes_height;
        }
        if (!ImagesResize_Folder_MultiThread(New_width,New_height,ScaledFramesPath)) return false;
    }
    QString cmd = "\"" + program + "\" \"" + ScaledFramesPath + "/*png\" -delay " + QString::number(Duration, 10) + " -loop 0 \""+ResGifPath+"\"";
    QProcess *AssembleGIF_1=new QProcess();
    StartProcessCommand(AssembleGIF_1, cmd);
    while(!AssembleGIF_1->waitForStarted(100)&&!QProcess_stop) {}
    while(!AssembleGIF_1->waitForFinished(100)&&!QProcess_stop) {}
    //======= 纠正文件名称错误(当 结果gif文件路径内有 % 符号时) ======
    if(QFile::exists(ResGifPath)==false)
    {
        QFileInfo fileinfo(ResGifPath);
        QString file_name = file_getBaseName(ResGifPath);
        QString file_ext = fileinfo.suffix();
        QString file_path = file_getFolderPath(fileinfo);
        QString ActualResGifPath = file_path + "/" + file_name + "-0." + file_ext;
        if(QFile::exists(ActualResGifPath)==true)
        {
            QFile::rename(ActualResGifPath,ResGifPath);
        }
    }
    //=====================
    if(QFile::exists(ResGifPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Finish assembling GIF:[")+ResGifPath+"]");
        if(ui->checkBox_DisableResize_gif->isChecked()==false)emit Send_Set_checkBox_DisableResize_gif_Checked();
    }
    return QFile::exists(ResGifPath);
#endif
}
/*
压缩gif
*/
QString MainWindow::Gif_compressGif(QString gifPath,QString gifPath_compressd)
{
#ifdef PLATFORM_LINUX
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "optimize"}, {"input", gifPath}, {"output", gifPath_compressd}}, [this] { return waifu2x_STOP || QProcess_stop; });
    return response.value("ok").toBool() ? response.value("data").toObject().value("output").toString() : gifPath;
#else
    emit Send_TextBrowser_NewMessage(tr("Starting to optimize GIF:[")+gifPath+"]");
    //=====
    QString program = Current_Path+"/gifsicle_waifu2xEX.exe";
    QString cmd = "\"" + program + "\"" + " -O3 -i \""+gifPath+"\" -o \""+gifPath_compressd+"\"";
    QProcess *CompressGIF=new QProcess();
    StartProcessCommand(CompressGIF, cmd);
    while(!CompressGIF->waitForStarted(100)&&!QProcess_stop) {}
    while(!CompressGIF->waitForFinished(100)&&!QProcess_stop) {}
    //======
    //判断是否生成压缩后的gif
    if(QFile::exists(gifPath_compressd) == false)
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+gifPath+tr("]. Error: [Can't optimize gif.]"));
        return gifPath;//返回源文件路径
    }
    //======
    //比较文件大小,判断压缩是否有效
    QFileInfo *gifPath_QFileInfo = new QFileInfo(gifPath);
    QFileInfo *gifPath_compressd_QFileInfo = new QFileInfo(gifPath_compressd);
    if(gifPath_compressd_QFileInfo->size() >= gifPath_QFileInfo->size())
    {
        emit Send_TextBrowser_NewMessage(tr("Failed to optimize gif [")+gifPath+tr("] to reduce storage usage, the optimized gif file will be deleted."));
        QFile::remove(gifPath_compressd);
        return gifPath;//返回源文件路径
    }
    //======
    QFile::remove(gifPath);
    emit Send_TextBrowser_NewMessage(tr("Finish optimizing GIF:[")+gifPath+"]");
    return gifPath_compressd;//返回处理完成的文件路径
#endif
}
