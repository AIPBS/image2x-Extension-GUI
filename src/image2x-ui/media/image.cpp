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
#include <QElapsedTimer>
#include <QSaveFile>
#include <QTemporaryFile>

#ifndef PLATFORM_LINUX
static bool legacyPreprocessNames(BackendClient *backend, const QString &path, QJsonObject *data)
{
    if (!backend || !data) return false;
    const QJsonObject response = backend->runRequestBlocking({
        {"type", "file_operation"}, {"id", "preprocess-names"},
        {"operation", "preprocess_names"}, {"path", path}
    }, 5000);
    *data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("event").toString() != "file_operation"
        || !data->value("webp").isString() || !data->value("alpha_png").isString()
        || !data->value("png").isString()) {
        qWarning() << "Unable to plan preprocessing names:" << data->value("message").toString();
        return false;
    }
    return true;
}
#endif

void MainWindow::Image_ProcessingFailed(int rowNum, const QString &reason)
{
    emit Send_TextBrowser_NewMessage(reason + tr(" The original file was retained: ")
                                    + Table_model_image->item(rowNum,2)->text());
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
    emit Send_progressbar_Add();
    mutex_ThreadNumRunning.lock();
    ThreadNumRunning--;
    mutex_ThreadNumRunning.unlock();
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
    if(CustRes_isContained(SourceFile_fullPath))
    {
        QMap<QString, QString> Res_map = CustRes_getResMap(SourceFile_fullPath);//res_map["fullpath"],["height"],["width"]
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
修改图片的 格式 与 图像质量
返回修改完成后文件的路径
*/
#ifndef PLATFORM_LINUX
QString MainWindow::SaveImageAs_FormatAndQuality(QString OriginalSourceImage_fullPath,QString ScaledImage_fullPath,bool isDenoiseLevelEnabled,int DenoiseLevel)
{
    QString FinalFile_Ext = "";
    int ImageQualityLevel = ui->spinBox_ImageQualityLevel->value();
    //=========== 确定扩展名 ===================
    FinalFile_Ext = ui->comboBox_ImageSaveFormat->currentText();
    QImage QImage_OriginalSourceImage_fullPath(OriginalSourceImage_fullPath);
    if(QImage_OriginalSourceImage_fullPath.hasAlphaChannel()&&ui->checkBox_AutoDetectAlphaChannel->isChecked())
    {
        if(FinalFile_Ext=="jpg" || FinalFile_Ext=="tga")
        {
            FinalFile_Ext = "png";
        }
    }
    //================ 判断是否要继续 ==================
    //如果扩展名不变且画质拉满,则直接返回原图片路径
    QFileInfo ScaledImage_fullPath_fileinfo(ScaledImage_fullPath);
    if((FinalFile_Ext==ScaledImage_fullPath_fileinfo.suffix())&&(ImageQualityLevel==100))
    {
        return ScaledImage_fullPath;
    }
    //==========================
    QString dimensions;
    if(CustRes_isContained(OriginalSourceImage_fullPath))
    {
        QMap<QString, QString> Res_map = CustRes_getResMap(OriginalSourceImage_fullPath);//res_map["fullpath"],["height"],["width"]
        int CustRes_height=Res_map["height"].toInt();
        int CustRes_width=Res_map["width"].toInt();
        dimensions = QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height, 10);
    }
    else
    {
        dimensions = QString("%1").arg(ui->doubleSpinBox_ScaleRatio_image->value())+"x";
    }
    if (!backendClient) {
        emit Send_TextBrowser_NewMessage(tr("Unable to save the processed image."));
        return {};
    }
    const QJsonObject plan = backendClient->runRequestBlocking({
        {"type", "file_operation"}, {"id", "conversion-name"}, {"operation", "conversion_name"},
        {"original", OriginalSourceImage_fullPath}, {"scaled", ScaledImage_fullPath},
        {"format", FinalFile_Ext}, {"quality", ImageQualityLevel}, {"dimensions", dimensions},
        {"denoise", isDenoiseLevelEnabled ? QJsonValue(DenoiseLevel) : QJsonValue()}
    }, 5000);
    const QJsonObject data = plan.value("data").toObject();
    if (!plan.value("ok").toBool() || plan.value("event").toString() != "file_operation"
        || !data.value("convert").isBool() || !data.value("path").isString()
        || data.value("path").toString().isEmpty()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to save the processed image.") + " " + data.value("message").toString());
        return {};
    }
    if (!data.value("convert").toBool()) return ScaledImage_fullPath;
    const QString FinalFile_FullPath = data.value("path").toString();
    const QString FinalFile_Folder = file_getFolderPath(QFileInfo(OriginalSourceImage_fullPath));
    //==========================
#ifdef PLATFORM_LINUX
    QByteArray outputFormat = FinalFile_Ext.toLatin1();
    QImage scaledImage(ScaledImage_fullPath);
    QFile::remove(FinalFile_FullPath);
    if (scaledImage.isNull()
        || !scaledImage.save(FinalFile_FullPath, outputFormat.constData(), ImageQualityLevel))
    {
        QFile::remove(FinalFile_FullPath);
        emit Send_TextBrowser_NewMessage(tr("Error: Can\'t convert [")
                                         + ScaledImage_fullPath + tr("] to ") + FinalFile_Ext);
        return ScaledImage_fullPath;
    }
    QFile::remove(ScaledImage_fullPath);
    return FinalFile_FullPath;
#else
    QString program = Current_Path+"/convert_waifu2xEX.exe";
#ifdef PLATFORM_WINDOWS
    QTemporaryFile stage(FinalFile_Folder + QStringLiteral("/.image2x-convert-XXXXXX.") + FinalFile_Ext);
    stage.setAutoRemove(false);
    if (!stage.open()) {
        emit Send_TextBrowser_NewMessage(tr("Error: Can't convert [") + ScaledImage_fullPath
                                         + tr("] to ") + FinalFile_Ext);
        return {};
    }
    const QString stagePath = stage.fileName();
    stage.close();
    // The backend owns the unique stage until it confirms completion; on
    // disconnect it may still be writing, so failed stages are retained.
    const BackendProcessResult conversion = backendClient->runCommandBlocking(
        program, {ScaledImage_fullPath, QStringLiteral("-quality"),
                  QString::number(ImageQualityLevel), stagePath},
        Current_Path, stagePath, 120000);
    if (!conversion.succeeded())
    {
        emit Send_TextBrowser_NewMessage(tr("Error: Can't convert [") + ScaledImage_fullPath
                                         + tr("] to ") + FinalFile_Ext);
        emit Send_TextBrowser_NewMessage(tr("Conversion failed or cleanup could not be confirmed. Output retained at: %1").arg(stagePath));
        return {};
    }
    QFile stagedImage(stagePath);
    QSaveFile destination(FinalFile_FullPath);
    destination.setDirectWriteFallback(false);
    bool published = stagedImage.open(QIODevice::ReadOnly) && destination.open(QIODevice::WriteOnly);
    while (published && !stagedImage.atEnd()) {
        const QByteArray chunk = stagedImage.read(1024 * 1024);
        if (chunk.isEmpty() || destination.write(chunk) != chunk.size())
            published = false;
    }
    if (stagedImage.error() != QFileDevice::NoError) published = false;
    if (published) published = destination.commit();
    else destination.cancelWriting();
    if (!published) {
        const QString diagnostic = stagedImage.error() != QFileDevice::NoError
            ? stagedImage.errorString() : destination.errorString();
        emit Send_TextBrowser_NewMessage(tr("Unable to save the processed image.") + " "
                                         + diagnostic);
        emit Send_TextBrowser_NewMessage(tr("Conversion failed or cleanup could not be confirmed. Output retained at: %1").arg(stagePath));
        return {};
    }
    stagedImage.close();
    if (!QFile::remove(stagePath))
        qWarning() << "Unable to remove completed conversion stage:" << stagePath;
#else
    QFile::remove(FinalFile_FullPath);
    QProcess SaveImageAs_QProcess;
    SaveImageAs_QProcess.start(program, {ScaledImage_fullPath, QStringLiteral("-quality"),
                                      QString::number(ImageQualityLevel), FinalFile_FullPath});
    bool conversionFinished = SaveImageAs_QProcess.waitForStarted(30000);
    if (conversionFinished) {
        QElapsedTimer deadline;
        deadline.start();
        while (SaveImageAs_QProcess.state() != QProcess::NotRunning
               && !QProcess_stop && deadline.elapsed() < 120000)
            SaveImageAs_QProcess.waitForFinished(100);
        conversionFinished = SaveImageAs_QProcess.state() == QProcess::NotRunning;
    }
    if (!conversionFinished && SaveImageAs_QProcess.state() != QProcess::NotRunning) {
        SaveImageAs_QProcess.kill();
        SaveImageAs_QProcess.waitForFinished();
    }
    if (SaveImageAs_QProcess.state() != QProcess::NotRunning) {
        emit Send_TextBrowser_NewMessage(tr("Conversion failed or cleanup could not be confirmed. Output retained at: %1").arg(FinalFile_FullPath));
        return {};
    }
#endif
    //======
    const QFileInfo finalFile(FinalFile_FullPath);
    if (!finalFile.isFile() || finalFile.size() < 1
#ifndef PLATFORM_WINDOWS
        || !conversionFinished || QProcess_stop || SaveImageAs_QProcess.exitStatus() != QProcess::NormalExit
        || SaveImageAs_QProcess.exitCode() != 0
#endif
        )
    {
        QFile::remove(FinalFile_FullPath);
        emit Send_TextBrowser_NewMessage(tr("Error: Can\'t convert [")+ScaledImage_fullPath+tr("] to ")+FinalFile_Ext);
        return {};
    }
    QFile::remove(ScaledImage_fullPath);
    return FinalFile_FullPath;
#endif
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
/*
预处理图片
*/
#ifndef PLATFORM_LINUX
QString MainWindow::Imgae_PreProcess(QString ImagePath,bool ReProcess_AlphaChannel)
{
    if(QFile::exists(ImagePath)==false)
    {
        emit Send_TextBrowser_NewMessage(tr("Error: Can\'t pre-process [")+ImagePath+tr("]. File doesn't exists."));
        return ImagePath;
    }
    QFileInfo fileinfo_ImagePath(ImagePath);
    QString file_ext_ImagePath = fileinfo_ImagePath.suffix();
    QImage QImage_ImagePath(ImagePath);
    //预处理带有Alpha的图片
    if(ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()==true)
    {
        ReProcess_AlphaChannel = true;
    }
    if(ReProcess_AlphaChannel==true && QImage_ImagePath.hasAlphaChannel()==true)
    {
        //有alpha则开始转换
        QJsonObject names;
        if (!legacyPreprocessNames(backendClient, ImagePath, &names)) return {};
        QString OutPut_Path_WebpCache = names.value("webp").toString();
        QString OutPut_Path_FinalPNG = names.value("alpha_png").toString();
#ifdef PLATFORM_LINUX
        QFile::remove(OutPut_Path_FinalPNG);
        if (!QImage_ImagePath.save(OutPut_Path_FinalPNG, "PNG"))
        {
            emit Send_TextBrowser_NewMessage(tr("Error: Can't pre-process [") + ImagePath
                                             + tr("] as PNG. The pre-process will be skipped and try to process the original image directly."));
            return ImagePath;
        }
        return OutPut_Path_FinalPNG;
#else
        //======
        QString program = Current_Path+"/convert_waifu2xEX.exe";
        QFile::remove(OutPut_Path_FinalPNG);
#ifdef PLATFORM_WINDOWS
        const BackendProcessResult webp = backendClient->runCommandBlocking(
            program, {ImagePath, QStringLiteral("-quality"), QStringLiteral("99"), OutPut_Path_WebpCache},
            Current_Path, OutPut_Path_WebpCache, 120000);
        if (!webp.succeeded())
        {
            emit Send_TextBrowser_NewMessage(tr("Error: Can't convert [") + ImagePath + tr("] to Webp. The pre-process will be skipped and try to process the original image directly."));
            return ImagePath;
        }
        const BackendProcessResult png = backendClient->runCommandBlocking(
            program, {OutPut_Path_WebpCache, QStringLiteral("-quality"), QStringLiteral("100"), OutPut_Path_FinalPNG},
            Current_Path, OutPut_Path_FinalPNG, 120000);
        QFile::remove(OutPut_Path_WebpCache);
        if (!png.succeeded())
        {
            emit Send_TextBrowser_NewMessage(tr("Error: Can't convert [") + OutPut_Path_WebpCache + tr("] back to PNG. The pre-process will be skipped and try to process the original image directly."));
            return ImagePath;
        }
        return OutPut_Path_FinalPNG;
#else
        QProcess Convert2PNG;
        //先转换到质量99的webp
        StartProcessCommand(Convert2PNG, "\""+program+"\" \""+ImagePath+"\" -quality 99 \""+OutPut_Path_WebpCache+"\"");
        while(!Convert2PNG.waitForStarted(100)&&!QProcess_stop) {}
        while(!Convert2PNG.waitForFinished(100)&&!QProcess_stop) {}
        if(QFile::exists(OutPut_Path_WebpCache)==false)
        {
            emit Send_TextBrowser_NewMessage(tr("Error: Can\'t convert [")+ImagePath+tr("] to Webp. The pre-process will be skipped and try to process the original image directly."));
            return ImagePath;
        }
        //再转换回PNG
        StartProcessCommand(Convert2PNG, "\""+program+"\" \""+OutPut_Path_WebpCache+"\" -quality 100 \""+OutPut_Path_FinalPNG+"\"");
        while(!Convert2PNG.waitForStarted(100)&&!QProcess_stop) {}
        while(!Convert2PNG.waitForFinished(100)&&!QProcess_stop) {}
        QFile::remove(OutPut_Path_WebpCache);
        //======
        if(QFile::exists(OutPut_Path_FinalPNG)==false)
        {
            emit Send_TextBrowser_NewMessage(tr("Error: Can\'t convert [")+OutPut_Path_WebpCache+tr("] back to PNG. The pre-process will be skipped and try to process the original image directly."));
            return ImagePath;
        }
        //======
        return OutPut_Path_FinalPNG;
#endif
#endif
    }
    //判断是否已经是PNG
    if(ui->checkBox_PreProcessImage->isChecked()==false)return ImagePath;
    if(file_ext_ImagePath.trimmed().toLower()=="png")return ImagePath;
    //不是PNG则开始转换
    QJsonObject names;
    if (!legacyPreprocessNames(backendClient, ImagePath, &names)) return {};
    QString OutPut_Path = names.value("png").toString();
#ifdef PLATFORM_LINUX
    QFile::remove(OutPut_Path);
    if (!QImage_ImagePath.save(OutPut_Path, "PNG"))
    {
        emit Send_TextBrowser_NewMessage(tr("Error: Can't pre-process [") + ImagePath
                                         + tr("] as PNG. The pre-process will be skipped and try to process the original image directly."));
        return ImagePath;
    }
    return OutPut_Path;
#else
    //======
    QString program = Current_Path+"/convert_waifu2xEX.exe";
    QFile::remove(OutPut_Path);
#ifdef PLATFORM_WINDOWS
    const BackendProcessResult conversion = backendClient->runCommandBlocking(
        program, {ImagePath, OutPut_Path}, Current_Path, OutPut_Path, 120000);
    if (!conversion.succeeded())
    {
        emit Send_TextBrowser_NewMessage(tr("Error: Can't convert [") + ImagePath + tr("] to PNG. The pre-process will be skipped and try to process the original image directly."));
        return ImagePath;
    }
    return OutPut_Path;
#else
    QProcess Convert2PNG;
        StartProcessCommand(Convert2PNG, "\""+program+"\" \""+ImagePath+"\" \""+OutPut_Path+"\"");
    while(!Convert2PNG.waitForStarted(100)&&!QProcess_stop) {}
    while(!Convert2PNG.waitForFinished(100)&&!QProcess_stop) {}
    //======
    if(QFile::exists(OutPut_Path)==false)
    {
        emit Send_TextBrowser_NewMessage(tr("Error: Can\'t convert [")+ImagePath+tr("] to PNG. The pre-process will be skipped and try to process the original image directly."));
        return ImagePath;
    }
    //======
    return OutPut_Path;
#endif
#endif
}
#endif
