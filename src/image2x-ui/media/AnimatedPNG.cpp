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
#include "animation_request.h"
#endif
/*
处理apng的主函数
*/

/*
拆分apng
*/
bool MainWindow::APNG_Split2Frames(QString sourceFileFullPath,QString splitFramesFolder, bool *workspaceOwned)
{
    if (workspaceOwned) *workspaceOwned = false;
#ifdef PLATFORM_LINUX
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "split"}, {"input", sourceFileFullPath}, {"folder", splitFramesFolder}, {"format", "apng"}}, [this] { return waifu2x_STOP || QProcess_stop; });
    if (!response.value("ok").toBool()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to split APNG: ") + response.value("data").toObject().value("message").toString());
        return false;
    }
    return !waifu2x_STOP && !QProcess_stop;
#else
    emit Send_TextBrowser_NewMessage(tr("Start splitting APNG:[")+sourceFileFullPath+"]");
    //========================
    const QJsonObject reserved = backendClient->runRequestBlocking({
        {"type", "file_operation"}, {"id", "apng-reserve"},
        {"operation", "reserve_directory"}, {"path", splitFramesFolder}
    }, 30000);
    if (!reserved.value("ok").toBool()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to reserve APNG frame folder: ")
            + reserved.value("data").toObject().value("message").toString());
        return false;
    }
    if (workspaceOwned) *workspaceOwned = true;
    //========================
    QString sourceFileFullPath_baseName = file_getBaseName(sourceFileFullPath);
    QString splitCopy = splitFramesFolder+"/W2xEX_"+sourceFileFullPath_baseName+".apng";
    if (!QFile::copy(sourceFileFullPath,splitCopy)) return false;
    //========================
    QString program = Current_Path+"/apngdis_waifu2xEX.exe";
    QString cmd = "\""+program+"\" \""+splitCopy+"\" \"0\"";
    QProcess SplitAPNG;
    StartProcessCommand(SplitAPNG, cmd);
    while(!SplitAPNG.waitForStarted(100) && !QProcess_stop && !waifu2x_STOP)
    {
        if (SplitAPNG.state() == QProcess::NotRunning) return false;
    }
    while(!SplitAPNG.waitForFinished(100) && !QProcess_stop && !waifu2x_STOP) {}
    if (waifu2x_STOP || QProcess_stop) {
        SplitAPNG.close();
        return false;
    }
    if (SplitAPNG.exitStatus() != QProcess::NormalExit || SplitAPNG.exitCode() != 0) return false;
    //========================
    QStringList framesFileName_qStrList;
    if (!file_getFileNames_in_Folder_nofilter(splitFramesFolder, &framesFileName_qStrList)) return false;
    QFile::remove(splitCopy);
    foreach (QString fname, framesFileName_qStrList)
    {
        if(fname.toLower().contains(".txt"))QFile::remove(splitFramesFolder+"/"+fname);
    }
    //========================
    emit Send_TextBrowser_NewMessage(tr("Finish splitting APNG:[")+sourceFileFullPath+"]");
    return true;
#endif
}
/*
组装apng
*/
bool MainWindow::APNG_Frames2APNG(QString sourceFileFullPath,QString scaledFramesFolder,QString resultFileFullPath,bool isOverScaled)
{
#ifdef PLATFORM_LINUX
    const bool custom = CustRes_isContained(sourceFileFullPath);
    const QMap<QString, QString> size = custom ? CustRes_getResMap(sourceFileFullPath) : QMap<QString, QString>();
    const QJsonObject policy = AnimationRequest::flow(backendClient, {{"action", "geometry"}, {"source", sourceFileFullPath},
        {"scale", int(ui->doubleSpinBox_ScaleRatio_gif->value())}, {"overscaled", isOverScaled}, {"gif", false}, {"aspect", "ignore"},
        {"custom_width", custom ? QJsonValue(size.value("width").toInt()) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(size.value("height").toInt()) : QJsonValue()}});
    if (!policy.value("ok").toBool()) return false;
    const QString geometry = policy.value("data").toObject().value("geometry").toString();
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "assemble_apng"}, {"input", sourceFileFullPath}, {"folder", scaledFramesFolder}, {"output", resultFileFullPath}, {"geometry", geometry}}, [this] { return waifu2x_STOP || QProcess_stop; });
    return response.value("ok").toBool();
#else
    emit Send_TextBrowser_NewMessage(tr("Start assembling APNG:[")+sourceFileFullPath+"]");
    //自行调整图片大小
    bool CustRes_isEnabled = CustRes_isContained(sourceFileFullPath);
    if(CustRes_isEnabled || isOverScaled)
    {
        int New_width=0;
        int New_height=0;
        if(isOverScaled==true && CustRes_isEnabled==false)
        {
            const auto res_map = Image_Gif_Read_Resolution(sourceFileFullPath);
            if (!res_map) return false;
            int OriginalScaleRatio = ui->doubleSpinBox_ScaleRatio_gif->value();
            New_width = res_map->value("width")*OriginalScaleRatio;
            New_height = res_map->value("height")*OriginalScaleRatio;
        }
        if(CustRes_isEnabled==true)
        {
            QMap<QString, QString> Res_map = CustRes_getResMap(sourceFileFullPath);//res_map["fullpath"],["height"],["width"]
            New_width = Res_map["width"].toInt();
            New_height = Res_map["height"].toInt();
        }
        if (!ImagesResize_Folder_MultiThread(New_width,New_height,scaledFramesFolder)) return false;
    }
    //========================= 调用ffprobe读取APNG信息 ======================
    QProcess *Get_APNGAvgFPS_process = new QProcess();
    QString cmd_Get_APNGAvgFPS_process = "\""+Current_Path+"/ffprobe_waifu2xEX.exe\" -i \""+sourceFileFullPath+"\" -select_streams v -show_streams -v quiet -print_format ini -show_format";
    StartProcessCommand(Get_APNGAvgFPS_process, cmd_Get_APNGAvgFPS_process);
    while(!Get_APNGAvgFPS_process->waitForStarted(100)&&!QProcess_stop) {}
    while(!Get_APNGAvgFPS_process->waitForFinished(100)&&!QProcess_stop) {}
    //============= 保存ffprobe输出的ini格式文本 =============
    QString ffprobe_output_str = Get_APNGAvgFPS_process->readAllStandardOutput();
    //================ 将ini写入文件保存 ================
    QFileInfo videoFileInfo(sourceFileFullPath);
    QString Path_APNG_info_ini = "";
    QString video_dir = file_getFolderPath(sourceFileFullPath);
    int FileNo = 0;
    do
    {
        FileNo++;
        Path_APNG_info_ini = video_dir+"/"+file_getBaseName(sourceFileFullPath)+"_Info_"+QString::number(FileNo,10)+"_W2xEX.ini";
    }
    while(QFile::exists(Path_APNG_info_ini));
    //=========
    QFile APNG_info_ini(Path_APNG_info_ini);
    APNG_info_ini.remove();
    if (APNG_info_ini.open(QIODevice::ReadWrite | QIODevice::Text)) //QIODevice::ReadWrite支持读写
    {
        QTextStream stream(&APNG_info_ini);
        stream << ffprobe_output_str;
    }
    APNG_info_ini.close();
    //================== 读取ini获得参数 =====================
    QString FPS_Division = "";
    QSettings *configIniRead_videoInfo = new QSettings(Path_APNG_info_ini, QSettings::IniFormat);
    if(configIniRead_videoInfo->value("/streams.stream.0/avg_frame_rate") != QVariant())
    {
        FPS_Division = configIniRead_videoInfo->value("/streams.stream.0/avg_frame_rate").toString().trimmed();
    }
    APNG_info_ini.remove();
    //=======================
    int fps = 0;
    if(FPS_Division!="")
    {
        QStringList FPS_Nums = FPS_Division.split("/");
        if(FPS_Nums.size()==2)
        {
            double FPS_Num_0 = FPS_Nums.at(0).toDouble();
            double FPS_Num_1 = FPS_Nums.at(1).toDouble();
            if(FPS_Num_0>0&&FPS_Num_1>0)
            {
                double fps_double = FPS_Num_0/FPS_Num_1;
                fps = qRound(fps_double);
            }
        }
    }
    //==========
    if(fps<=0)
    {
        emit Send_TextBrowser_NewMessage(tr("ERROR! Unable to read the FPS of this APNG. Failed to assemble APNG:[")+sourceFileFullPath+"]");
        return false;
    }
    //========================
    //删除已经存在的result文件
    QFile::remove(resultFileFullPath);
    //========================
    QString program = Current_Path+"/apngasm_waifu2xEX.exe";
    QString cmd ="\""+program+"\" \""+resultFileFullPath+"\" \""+scaledFramesFolder.replace("%","%%")+"/*.png\" -kp -kc -z1 1 "+QString::number(fps,10)+" -l0";
    QProcess *AssembleAPNG=new QProcess();
    StartProcessCommand(AssembleAPNG, cmd);
    while(!AssembleAPNG->waitForStarted(100)&&!QProcess_stop) {}
    while(!AssembleAPNG->waitForFinished(100)&&!QProcess_stop)
    {
        if(waifu2x_STOP)
        {
            AssembleAPNG->close();
            QFile::remove(resultFileFullPath);
            return false;
        }
    }
    //========================
    emit Send_TextBrowser_NewMessage(tr("Finish assembling APNG:[")+sourceFileFullPath+"]");
    return QFile::exists(resultFileFullPath);
#endif
}
/*
识别是否是apng
*/
bool MainWindow::APNG_isAnimatedPNG(int rowNum)
{
    QString sourceFileFullPath = Table_model_image->item(rowNum,2)->text();
#ifdef PLATFORM_LINUX
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "detect"}, {"input", sourceFileFullPath}}, [this] { return waifu2x_STOP || QProcess_stop; });
    return response.value("ok").toBool() && response.value("data").toObject().value("animated").toBool();
#else
    //========================= 调用ffprobe读取APNG信息 ======================
    QProcess *Get_APNGAvgFPS_process = new QProcess();
    QString cmd_Get_APNGAvgFPS_process = "\""+Current_Path+"/ffprobe_waifu2xEX.exe\" -i \""+sourceFileFullPath+"\" -select_streams v -show_streams -v quiet -print_format ini -show_format";
    StartProcessCommand(Get_APNGAvgFPS_process, cmd_Get_APNGAvgFPS_process);
    while(!Get_APNGAvgFPS_process->waitForStarted(100)&&!QProcess_stop) {}
    while(!Get_APNGAvgFPS_process->waitForFinished(100)&&!QProcess_stop) {}
    //============= 保存ffprobe输出的ini格式文本 =============
    QString ffprobe_output_str = Get_APNGAvgFPS_process->readAllStandardOutput();
    //================ 将ini写入文件保存 ================
    QFileInfo videoFileInfo(sourceFileFullPath);
    QString Path_APNG_info_ini = "";
    QString video_dir = file_getFolderPath(sourceFileFullPath);
    int FileNo = 0;
    do
    {
        FileNo++;
        Path_APNG_info_ini = video_dir+"/"+file_getBaseName(sourceFileFullPath)+"_Info_"+QString::number(FileNo,10)+"_W2xEX.ini";
    }
    while(QFile::exists(Path_APNG_info_ini));
    //=========
    QFile APNG_info_ini(Path_APNG_info_ini);
    APNG_info_ini.remove();
    if (APNG_info_ini.open(QIODevice::ReadWrite | QIODevice::Text)) //QIODevice::ReadWrite支持读写
    {
        QTextStream stream(&APNG_info_ini);
        stream << ffprobe_output_str;
    }
    APNG_info_ini.close();
    //================== 读取ini获得参数 =====================
    bool isAPNG = false;
    QSettings *configIniRead_videoInfo = new QSettings(Path_APNG_info_ini, QSettings::IniFormat);
    if(configIniRead_videoInfo->value("/streams.stream.0/codec_name") != QVariant())
    {
        isAPNG = (configIniRead_videoInfo->value("/streams.stream.0/codec_name").toString().trimmed().toLower() == "apng");
    }
    APNG_info_ini.remove();
    return isAPNG;
#endif
}
