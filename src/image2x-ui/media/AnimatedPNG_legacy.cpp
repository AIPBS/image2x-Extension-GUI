#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QUuid>
#ifndef PLATFORM_LINUX
void MainWindow::APNG_Main(int rowNum,bool isFromImageList)
{
    //开始处理
    bool isNeedRemoveFromCustResList = false;
    QString sourceFileFullPath="";
    if(isFromImageList==false)
    {
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
        sourceFileFullPath = Table_model_gif->item(rowNum,2)->text();
    }
    else
    {
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
        sourceFileFullPath = Table_model_image->item(rowNum,2)->text();
        emit Send_TextBrowser_NewMessage("It is detected that this PNG is actually an APNG(Animated PNG), so it will be processed as an APNG. ["+sourceFileFullPath+"]");
    }
    //===============================
    //检查是否需要自动添加到自定义分辨率列表
    double double_ScaleRatio_gif = ui->doubleSpinBox_ScaleRatio_gif->value();
    const auto resolution = CustRes_lookup(sourceFileFullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        if (isFromImageList) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        else emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return;
    }
    //如果没自定义分辨率且放大倍率带小数
    if((resolution.status == ResolutionLookup::Status::Absent) && (double_ScaleRatio_gif != qRound(double_ScaleRatio_gif)))
    {
        //===================== 获取分辨率 =============================
        const auto Map_OrgRes = Image_Gif_Read_Resolution(sourceFileFullPath);
        if (!Map_OrgRes) {
            if (isFromImageList)
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            else
                emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return;
        }
        //========= 计算新的高度宽度 ==================
        double ScaleRatio_double = ui->doubleSpinBox_ScaleRatio_gif->value();
        int Height_new = qRound(ScaleRatio_double * Map_OrgRes->value("height"));
        int width_new = qRound(ScaleRatio_double * Map_OrgRes->value("width"));
        if(Height_new<1 || width_new<1)
        {
            emit Send_TextBrowser_NewMessage("Warning! Unable to read the resolution of ["+sourceFileFullPath+"]. This file will only be scaled to "+QString::number((int)ScaleRatio_double,10)+"X.");
        }
        //======== 存入自定义分辨率列表中 ============
        QMap<QString,QString> res_map;
        res_map["fullpath"] = sourceFileFullPath;
        res_map["height"] = QString::number(Height_new,10);
        res_map["width"] = QString::number(width_new,10);
        QString error;
        if (!CustRes_setTemporary(res_map, &error)) {
            emit Send_TextBrowser_NewMessage(tr("Unable to set temporary resolution: ") + error);
            if (isFromImageList) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            else emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return;
        }
        isNeedRemoveFromCustResList = true;
    }
    const auto removeTemporary = [this, sourceFileFullPath] {
        QString error;
        if (!CustRes_removeTemporary(sourceFileFullPath, &error)) {
            emit Send_TextBrowser_NewMessage(tr("Unable to remove temporary resolution: ") + error);
            return false;
        }
        return true;
    };
    //======================
    //读取源文件信息
    QFileInfo fileinfo_sourceFileFullPath(sourceFileFullPath);
    QString sourceFileFullPath_baseName = file_getBaseName(sourceFileFullPath);
    QString sourceFileFullPath_fileExt = fileinfo_sourceFileFullPath.suffix();
    QString sourceFileFullPath_folderPath = file_getFolderPath(fileinfo_sourceFileFullPath);
    //生成各种路径
    const QString workspace = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString splitFramesFolder = sourceFileFullPath_folderPath+"/"+sourceFileFullPath_baseName+"_"+sourceFileFullPath_fileExt+"_splitFramesFolder_W2xEX_"+workspace;
    QString scaledFramesFolder = sourceFileFullPath_folderPath+"/"+sourceFileFullPath_baseName+"_"+sourceFileFullPath_fileExt+"_scaledFramesFolder_W2xEX_"+workspace;
    QString resultFileFullPath="";
    if(resolution.status == ResolutionLookup::Status::Found && isNeedRemoveFromCustResList==false)
    {
        QMap<QString, QString> Res_map = resolution.record;
        resultFileFullPath = sourceFileFullPath_folderPath+"/"+sourceFileFullPath_baseName+"_"+QString::number(Res_map["width"].toInt(), 10)+"x"+QString::number(Res_map["height"].toInt(),10)+"_"+QString("%1").arg(ui->spinBox_DenoiseLevel_gif->value())+"n_W2xEX"+"."+sourceFileFullPath_fileExt;
    }
    else
    {
        resultFileFullPath = sourceFileFullPath_folderPath+"/"+sourceFileFullPath_baseName+"_"+QString("%1").arg(ui->doubleSpinBox_ScaleRatio_gif->value())+"x_"+QString("%1").arg(ui->spinBox_DenoiseLevel_gif->value())+"n_W2xEX"+"."+sourceFileFullPath_fileExt;
    }
    //=======================
    //开始拆分
    bool splitOwned = false;
    const bool splitSucceeded = APNG_Split2Frames(sourceFileFullPath,splitFramesFolder, &splitOwned);
    //是否暂停了
    if(!splitSucceeded || waifu2x_STOP || QProcess_stop)
    {
        const bool removed = !isNeedRemoveFromCustResList || removeTemporary();
        const QString splitStatus = removed && (waifu2x_STOP || QProcess_stop) ? "Interrupted" : "Failed";
        if(isFromImageList)
        {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, splitStatus);
        }
        else
        {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, splitStatus);
        }
        if (splitOwned && !file_DelDir(splitFramesFolder))
            emit Send_TextBrowser_NewMessage(tr("Unable to remove APNG workspace: ") + splitFramesFolder);
        if (!removed || (!waifu2x_STOP && !QProcess_stop)) emit Send_progressbar_Add();
        return;
    }
    //检测是否拆分成功
    //获取拆分后的文件列表
    QStringList framesFileName_qStrList;
    const bool framesListed = file_getFileNames_in_Folder_nofilter(splitFramesFolder, &framesFileName_qStrList);
    if(!framesListed || framesFileName_qStrList.isEmpty())//检查是否成功拆分gif
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Can't split GIF into frames.]"));
        if(isFromImageList)
        {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        }
        else
        {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        }
        if (!file_DelDir(splitFramesFolder))
            emit Send_TextBrowser_NewMessage(tr("Unable to remove APNG workspace: ") + splitFramesFolder);
        if(isNeedRemoveFromCustResList)removeTemporary();
        emit Send_progressbar_Add();
        return;
    }
    const QJsonObject scaledReservation = backendClient->runRequestBlocking({
        {"type", "file_operation"}, {"id", "apng-scaled-reserve"},
        {"operation", "reserve_directory"}, {"path", scaledFramesFolder}
    }, 30000);
    if (!scaledReservation.value("ok").toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to reserve APNG workspace: ")
            + scaledReservation.value("data").toObject().value("message").toString());
        if (!file_DelDir(splitFramesFolder))
            emit Send_TextBrowser_NewMessage(tr("Unable to remove APNG workspace: ") + splitFramesFolder);
        if (isNeedRemoveFromCustResList) removeTemporary();
        if (isFromImageList) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        else emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return;
    }
    //=======================
    //开始放大&组装
    bool isSuccessfullyScaled = false;
    switch(ui->comboBox_Engine_GIF->currentIndex())
    {
        case 0:
            {
                isSuccessfullyScaled = APNG_Waifu2xNCNNVulkan(splitFramesFolder, scaledFramesFolder, sourceFileFullPath, framesFileName_qStrList, resultFileFullPath);
                break;
            }
        case 1:
            {
                isSuccessfullyScaled = APNG_Waifu2xConverter(splitFramesFolder, scaledFramesFolder, sourceFileFullPath, framesFileName_qStrList, resultFileFullPath);
                break;
            }
        case 2:
            {
                isSuccessfullyScaled = APNG_SrmdNCNNVulkan(splitFramesFolder, scaledFramesFolder, sourceFileFullPath, framesFileName_qStrList, resultFileFullPath);
                break;
            }
        case 3:
            {
                isSuccessfullyScaled = APNG_Anime4k(splitFramesFolder, scaledFramesFolder, sourceFileFullPath, framesFileName_qStrList, resultFileFullPath);
                break;
            }
        case 4:
            {
                isSuccessfullyScaled = APNG_Waifu2xCaffe(splitFramesFolder, scaledFramesFolder, sourceFileFullPath, framesFileName_qStrList, resultFileFullPath);
                break;
            }
        case 5:
            {
                isSuccessfullyScaled = APNG_RealsrNCNNVulkan(splitFramesFolder, scaledFramesFolder, sourceFileFullPath, framesFileName_qStrList, resultFileFullPath);
                break;
            }
        case 6:
            {
                isSuccessfullyScaled = APNG_SrmdCUDA(splitFramesFolder, scaledFramesFolder, sourceFileFullPath, framesFileName_qStrList, resultFileFullPath);
                break;
            }
    }
    //============
    //删除缓存
    if (!file_DelDir(splitFramesFolder))
        emit Send_TextBrowser_NewMessage(tr("Unable to remove APNG workspace: ") + splitFramesFolder);
    if (!file_DelDir(scaledFramesFolder))
        emit Send_TextBrowser_NewMessage(tr("Unable to remove APNG workspace: ") + scaledFramesFolder);
    const bool temporaryRemoved = !isNeedRemoveFromCustResList || removeTemporary();
    if (!temporaryRemoved) isSuccessfullyScaled = false;
    //============
    //放大过程中失败 or 暂停
    if(temporaryRemoved && (waifu2x_STOP || QProcess_stop))
    {
        if(isFromImageList)
        {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
        }
        else
        {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
        }
        return;
    }
    if(isSuccessfullyScaled==false)
    {
        if(isFromImageList)
        {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        }
        else
        {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        }
        emit Send_progressbar_Add();
        return;
    }
    //检查是否成功生成结果文件
    if(QFile::exists(resultFileFullPath)==false)
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Unable to assemble APNG.]"));
        if(isFromImageList)
        {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        }
        else
        {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        }
        emit Send_progressbar_Add();
        return;
    }
    //===================
    //删除原文件 更新table
    if(ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked())
    {
        const auto replacement = ReplaceOriginalFile(sourceFileFullPath,resultFileFullPath);
        if (replacement == ReplacementResult::Failed) {
            if (isFromImageList) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            else emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return;
        }
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                file_MoveToTrash(sourceFileFullPath);
            }
            else
            {
                QFile::remove(sourceFileFullPath);
            }
        }
        if(isFromImageList)
        {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished, original file deleted");
        }
        else
        {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished, original file deleted");
        }
    }
    else
    {
        if(isFromImageList)
        {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
        }
        else
        {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
        }
    }
    //移动到输出路径
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(resultFileFullPath,sourceFileFullPath);
    }
    //更新进度条
    emit Send_progressbar_Add();
    //=====
    return;
}
#endif
