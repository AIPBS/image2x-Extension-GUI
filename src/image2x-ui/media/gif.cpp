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
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "frame_digits"}, {"input", gifPath}});
    return response.value("data").toObject().value("digits").toInt();
}
/*
拆分gif
*/
void MainWindow::Gif_splitGif(QString gifPath,QString SplitFramesFolderPath)
{
    emit Send_TextBrowser_NewMessage(tr("Start splitting GIF:[")+gifPath+"]");
    AnimationRequest::run(backendClient, {{"operation", "split"}, {"input", gifPath}, {"folder", SplitFramesFolderPath}, {"format", "gif"}}, [this] { return waifu2x_STOP || QProcess_stop; });
}
/*
组装gif
*/
bool MainWindow::Gif_assembleGif(QString ResGifPath,QString ScaledFramesPath,int Duration,bool CustRes_isEnabled,int CustRes_height,int CustRes_width,bool isOverScaled,QString SourceGifFullPath)
{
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
}
/*
压缩gif
*/
QString MainWindow::Gif_compressGif(QString gifPath,QString gifPath_compressd)
{
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "optimize"}, {"input", gifPath}, {"output", gifPath_compressd}}, [this] { return waifu2x_STOP || QProcess_stop; });
    return response.value("ok").toBool() ? response.value("data").toObject().value("output").toString() : gifPath;
}
