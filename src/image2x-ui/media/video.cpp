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
#include "../ipc/video_request.h"
#include <QUuid>

/*
根据行数从自定义分辨率列表移除视频文件
*/
bool MainWindow::video_RemoveFromCustResList(int RowNumber)
{
    QString SourceFile_fullPath = Table_model_video->item(RowNumber,2)->text();
    QString error;
    if (!CustRes_removeTemporary(SourceFile_fullPath, &error)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to remove temporary resolution: ") + error);
        return false;
    }
    return true;
}

/*
当视频没有自定义分辨率且此时放大倍率为double,则计算一个添加到自定义列表里
*/
std::optional<bool> MainWindow::video_DoubleScaleRatioPrep(int RowNumber)
{
    QString SourceFile_fullPath = Table_model_video->item(RowNumber,2)->text();
    if (ui->checkBox_FrameInterpolationOnly_Video->isChecked()) return false;
    const auto resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        return std::nullopt;
    }
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        //如果已经被定义自定义分辨率,或者仅进行插帧
        return false;
    }
    //===================== 获取分辨率 =============================
    QMap<QString,int> Map_OrgRes = video_get_Resolution(SourceFile_fullPath);
    //========= 计算新的高度宽度 ==================
    double ScaleRatio_double = ui->doubleSpinBox_ScaleRatio_video->value();
    int Height_new = qRound(ScaleRatio_double * Map_OrgRes["height"]);
    int width_new = qRound(ScaleRatio_double * Map_OrgRes["width"]);
    if(Height_new<1 || width_new<1)
    {
        emit Send_TextBrowser_NewMessage("Warning! Unable to read the resolution of ["+SourceFile_fullPath+"]. This file will only be scaled to "+QString::number((int)ScaleRatio_double,10)+"X.");
        return std::nullopt;
    }
    if(Height_new%2!=0)Height_new++;
    if(width_new%2!=0)width_new++;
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

/*
直接获取视频的分辨率
*/
QMap<QString,int> MainWindow::video_get_Resolution(QString VideoFileFullPath)
{
    const QJsonObject response = VideoRequest::probe(backendClient, VideoFileFullPath);
    const QJsonObject data = response.value("data").toObject();
    if (!VideoRequest::succeeded(response))
        emit Send_TextBrowser_NewMessage(data.value("message").toString());
    return {{"width", data.value("width").toInt()}, {"height", data.value("height").toInt()}};
}

/*
保存进度
*/
void MainWindow::video_write_Progress_ProcessBySegment(QString VideoConfiguration_fullPath,int StartTime,bool isSplitComplete,bool isScaleComplete,int OLDSegmentDuration,int LastVideoClipNo)
{
    const QJsonObject response = backendClient->runRequestBlocking(QJsonObject{
        {"type", "video_progress"}, {"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"path", VideoConfiguration_fullPath}, {"start_time", StartTime},
        {"split_complete", isSplitComplete}, {"scale_complete", isScaleComplete},
        {"old_segment_duration", OLDSegmentDuration}, {"last_video_clip", LastVideoClipNo}
    }, 60000);
    if (!response.value("ok").toBool())
        emit Send_TextBrowser_NewMessage(tr("Failed to save video progress: ")
            + response.value("data").toObject().value("message").toString());
}
/*
保存视频配置
*/
void MainWindow::video_write_VideoConfiguration(QString VideoConfiguration_fullPath,int ScaleRatio,int DenoiseLevel,bool CustRes_isEnabled,int CustRes_height,int CustRes_width,QString EngineName,bool isProcessBySegment,QString VideoClipsFolderPath,QString VideoClipsFolderName,bool isVideoFrameInterpolationEnabled,int MultipleOfFPS)
{
    const QJsonObject response = backendClient->runRequestBlocking(QJsonObject{
        {"type", "video_initialize"}, {"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"path", VideoConfiguration_fullPath}, {"scale_ratio", ScaleRatio},
        {"denoise_level", DenoiseLevel}, {"custom_enabled", CustRes_isEnabled},
        {"custom_height", CustRes_height}, {"custom_width", CustRes_width},
        {"engine", EngineName}, {"segmented", isProcessBySegment},
        {"clips_path", VideoClipsFolderPath}, {"clips_name", VideoClipsFolderName},
        {"interpolation", isVideoFrameInterpolationEnabled}, {"fps_multiple", MultipleOfFPS}
    }, 60000);
    if (!response.value("ok").toBool())
        emit Send_TextBrowser_NewMessage(tr("Failed to save video configuration: ")
            + response.value("data").toObject().value("message").toString());
}

QString MainWindow::video_ReadSettings_OutputVid(QString AudioPath)
{
    QString OutputVideoSettings= " ";
    //====
    if(ui->groupBox_video_settings->isChecked())
    {
        if(ui->lineEdit_encoder_vid->text().trimmed()!="")
        {
            OutputVideoSettings.append("-c:v "+ui->lineEdit_encoder_vid->text().trimmed()+" ");//图像编码器
        }
        //========
        if(QFile::exists(AudioPath))
        {
            if(ui->lineEdit_encoder_audio->text().trimmed()!="")
            {
                OutputVideoSettings.append("-c:a "+ui->lineEdit_encoder_audio->text().trimmed()+" ");//音频编码器
            }
            //=========
            if(ui->spinBox_bitrate_audio->value()>0)
            {
                OutputVideoSettings.append("-b:a "+QString::number(ui->spinBox_bitrate_audio->value(),10)+"k ");//音频比特率
            }
        }
        //=========
        if(ui->lineEdit_pixformat->text().trimmed()!="")
        {
            OutputVideoSettings.append("-pix_fmt "+ui->lineEdit_pixformat->text().trimmed()+" ");//pixel format
        }
        else
        {
            OutputVideoSettings.append("-pix_fmt yuv420p ");//pixel format
        }
        //===========
        if(ui->lineEdit_ExCommand_output->text().trimmed()!="")
        {
            OutputVideoSettings.append(ui->lineEdit_ExCommand_output->text().trimmed()+" ");//附加指令
        }
    }
    //=========
    else
    {
        OutputVideoSettings.append("-pix_fmt yuv420p ");//pixel format
    }
    //=======
    return OutputVideoSettings;
}
