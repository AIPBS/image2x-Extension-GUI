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
#include <QUuid>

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

