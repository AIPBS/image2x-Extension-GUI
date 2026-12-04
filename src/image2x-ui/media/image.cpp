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

void MainWindow::Image_ProcessingFailed(int rowNum, const QString &reason)
{
    emit Send_TextBrowser_NewMessage(reason + tr(" The original file was retained: ")
                                    + Table_model_image->item(rowNum,2)->text());
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
    emit Send_progressbar_Add();
    QMutexLocker locker(&mutex_ThreadNumRunning);
    --ThreadNumRunning;
}
/*
多线程调整文件夹内图片大小
*/
#ifndef PLATFORM_LINUX
bool MainWindow::ImagesResize_Folder_MultiThread(int New_width,int New_height,QString ImagesFolderPath)
{
    if(file_isDirExist(ImagesFolderPath)==false)return false;
    //====
    QMutex_ResizeImage_MultiThread.lock();
    //=====
    TotalNumOfThreads_ImagesResize_Folder_MultiThread = QThread::idealThreadCount()/2;
    if(TotalNumOfThreads_ImagesResize_Folder_MultiThread>32)TotalNumOfThreads_ImagesResize_Folder_MultiThread=32;
    if(TotalNumOfThreads_ImagesResize_Folder_MultiThread<1)TotalNumOfThreads_ImagesResize_Folder_MultiThread=1;
    RunningNumOfThreads_ImagesResize_Folder_MultiThread=0;
    //=====
    QMutex_ResizeImage_MultiThread.unlock();
    //================
    QStringList Frames_QStringList;
    if (!file_getFileNames_in_Folder_nofilter(ImagesFolderPath, &Frames_QStringList)) return false;
    if(Frames_QStringList.isEmpty())return false;
    for(int i=0; i<Frames_QStringList.size(); i++)
    {
        QString OutPut_Path = ImagesFolderPath+"/"+Frames_QStringList.at(i);
        //====
        QMutex_ResizeImage_MultiThread.lock();
        RunningNumOfThreads_ImagesResize_Folder_MultiThread++;
        QMutex_ResizeImage_MultiThread.unlock();
        //====
        QtConcurrent::run(this,&MainWindow::ResizeImage_MultiThread,New_width,New_height,OutPut_Path);
        while(RunningNumOfThreads_ImagesResize_Folder_MultiThread>=TotalNumOfThreads_ImagesResize_Folder_MultiThread)
        {
            Delay_msec_sleep(300);
        }
    }
    while(RunningNumOfThreads_ImagesResize_Folder_MultiThread>0)
    {
        Delay_msec_sleep(300);
    }
    return !waifu2x_STOP && !QProcess_stop;
}
#endif

#ifndef PLATFORM_LINUX
void MainWindow::ResizeImage_MultiThread(int New_width,int New_height,QString ImagesPath)
{
    QImage qimage_adj(ImagesPath);
    QImage qimage_adj_scaled = qimage_adj.scaled(New_width,New_height,CustRes_AspectRatioMode,Qt::SmoothTransformation);
    QImageWriter qimageW_adj;
    qimageW_adj.setFormat("png");
    qimageW_adj.setFileName(ImagesPath);
    if(qimageW_adj.canWrite())
    {
        qimageW_adj.write(qimage_adj_scaled);
    }
    QMutex_ResizeImage_MultiThread.lock();
    RunningNumOfThreads_ImagesResize_Folder_MultiThread--;
    QMutex_ResizeImage_MultiThread.unlock();
    return;
}
#endif

/*
根据分辨率判断是否跳过
true = 跳过
*/
std::optional<bool> MainWindow::Image_Gif_AutoSkip_CustRes(int rowNum,bool isGif)
{
    if(ui->checkBox_AutoSkip_CustomRes->isChecked()==false)return false;
    QString SourceFile_fullPath = "";
    if(isGif)
    {
        SourceFile_fullPath = Table_model_gif->item(rowNum,2)->text();
    }
    else
    {
        SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    }
    const auto resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        return std::nullopt;
    }
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        QMap<QString, QString> Res_map = resolution.record;
        int CustRes_height=Res_map["height"].toInt();
        int CustRes_width=Res_map["width"].toInt();
        //=========================
        const auto res_map = Image_Gif_Read_Resolution(SourceFile_fullPath);
        if (!res_map) return std::nullopt;
        int original_height = res_map->value("height");
        int original_width = res_map->value("width");
        if(original_height<=0||original_width<=0)//判断是否读取失败
        {
            return std::nullopt;
        }
        //==========================
        if((CustRes_height*CustRes_width) <= (original_height*original_width))
        {
            return true;
        }
        else
        {
            return false;
        }
    }
    else
    {
        return false;
    }
}
/*
读取图片和GIF的分辨率
*/
#if !defined(PLATFORM_LINUX) && !defined(PLATFORM_WINDOWS)
std::optional<QMap<QString,int>> MainWindow::Image_Gif_Read_Resolution(QString SourceFileFullPath)
{
    QString program = Current_Path+"/identify_waifu2xEX.exe";
    QProcess QProcess_Read_Resolution;
    StartProcessCommand(QProcess_Read_Resolution, "\""+program+"\" -format \"%w:%h;success;\" \""+SourceFileFullPath+"\"");
    while(!QProcess_Read_Resolution.waitForStarted(100)&&!QProcess_stop) {}
    while(!QProcess_Read_Resolution.waitForFinished(100)&&!QProcess_stop) {}
    QString QProcess_Read_Resolution_OutputStr = QProcess_Read_Resolution.readAllStandardOutput().trimmed();
    if(QProcess_Read_Resolution_OutputStr.contains("success"))
    {
        QStringList Res_strList = QProcess_Read_Resolution_OutputStr.split(";").at(0).split(":");
        int width = Res_strList.at(0).toInt();
        int height = Res_strList.at(1).toInt();
        if(height>0 && width>0)
        {
            QMap<QString,int> res_map;
            res_map["height"] = height;
            res_map["width"] = width;
            return res_map;
        }
    }
    //==============================
    QImage qimage_GifFileFullPath;
    qimage_GifFileFullPath.load(SourceFileFullPath);
    int original_height = qimage_GifFileFullPath.height();
    int original_width = qimage_GifFileFullPath.width();
    if(original_height<=0||original_width<=0)
    {
        emit Send_TextBrowser_NewMessage(tr("ERROR! Unable to read the resolution of the GIF. [")+SourceFileFullPath+"]");
        return std::nullopt;
    }
    else
    {
        QMap<QString,int> res_map;
        res_map["height"] = original_height;
        res_map["width"] = original_width;
        return res_map;
    }
}
#endif
/*
根据保存的格式判断是否要启用 质量等级 调整
*/
void MainWindow::on_comboBox_ImageSaveFormat_currentIndexChanged(int)
{
    if(ui->comboBox_ImageSaveFormat->currentIndex()>2)
    {
        ui->spinBox_ImageQualityLevel->setEnabled(0);
        ui->spinBox_ImageQualityLevel->setValue(100);
    }
    else
    {
        ui->spinBox_ImageQualityLevel->setEnabled(1);
    }
}
/*
判断图片是否含有透明通道
*/
#ifndef PLATFORM_LINUX
bool MainWindow::Imgae_hasAlphaChannel(int rowNum)
{
    QString SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    if(QFile::exists(SourceFile_fullPath)==false)return false;
    QImage QImage_SourceFile_fullPath(SourceFile_fullPath);
    return QImage_SourceFile_fullPath.hasAlphaChannel();
}
#endif
