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
#ifdef PLATFORM_LINUX
#include "image_request.h"
#include <QTemporaryDir>
#include <limits>
#endif
#include "ui_mainwindow.h"
#include "processing_names.h"
/*
处理图片
*/
int MainWindow::Anime4k_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
#ifdef PLATFORM_LINUX
    const QString original = Table_model_image->item(rowNum, 2)->text();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    if (!QFile::exists(original)) {
        Image_ProcessingFailed(rowNum, tr("File does not exist."));
        return 0;
    }
    QTemporaryDir staging(QFileInfo(original).absolutePath() + QStringLiteral("/.image2x-XXXXXX"));
    if (!staging.isValid()) {
        Image_ProcessingFailed(rowNum, tr("Unable to create image staging directory."));
        return 0;
    }
    const auto stop = [this] { return waifu2x_STOP || QProcess_stop; };
    const auto failed = [this, rowNum, &staging, &stop](const QString &message) {
        staging.setAutoRemove(false);
        if (stop()) {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning--;
            mutex_ThreadNumRunning.unlock();
        } else {
            Image_ProcessingFailed(rowNum, message);
        }
    };
    const QJsonObject inspection = ImageRequest::inspect(backendClient, original);
    const QJsonValue alpha = inspection.value("data").toObject().value("alpha");
    if (!inspection.value("ok").toBool() || !alpha.isBool()) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect image transparency."));
        return 0;
    }
    const QJsonObject preprocessed = ImageRequest::run(backendClient, {
        {"action", "preprocess"}, {"input_path", original}, {"directory", staging.path()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"enabled", ui->checkBox_PreProcessImage->isChecked()}}, stop);
    const QString input = preprocessed.value("data").toObject().value("output_path").toString();
    if (!preprocessed.value("ok").toBool() || input.isEmpty()) {
        failed(tr("Unable to pre-process the image."));
        return 0;
    }
    const auto resolution = CustRes_lookup(original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + resolution.error);
        return 0;
    }
    bool custom = resolution.status == ResolutionLookup::Status::Found;
    int width = 0, height = 0, scale = 0;
    const double requestedScale = ui->doubleSpinBox_ScaleRatio_image->value();
    if (custom) {
        width = resolution.record["width"].toInt();
        height = resolution.record["height"].toInt();
        scale = CustRes_CalNewScaleRatio(input, height, width);
    } else if (requestedScale == int(requestedScale)) {
        scale = qRound(requestedScale);
    } else {
        custom = true;
        const auto dimensions = DoubleScaleRatio_Cal_NewScaleRatio_NewHW(input, requestedScale);
        scale = dimensions.value("ScaleRatio").toInt();
        width = dimensions.value("width_new").toInt();
        height = dimensions.value("Height_new").toInt();
    }
    if (scale <= 0 || (custom && (width <= 0 || height <= 0))) {
        Image_ProcessingFailed(rowNum, tr("Unable to read image dimensions."));
        return 0;
    }
    const int denoise = ui->spinBox_DenoiseLevel_image->value();
    QJsonObject names;
    if (!processingImageNames(backendClient, input, original, scale, denoise, custom, width, height, &names)) {
        Image_ProcessingFailed(rowNum, tr("Unable to plan image output names."));
        return 0;
    }
    auto filterMask = [](bool a, bool b, bool c, bool d, bool e, bool f, bool g) {
        return int(a) | (int(b) << 1) | (int(c) << 2) | (int(d) << 3)
            | (int(e) << 4) | (int(f) << 5) | (int(g) << 6);
    };
    const int pre = filterMask(ui->checkBox_MedianBlur_Pre_Anime4k->isChecked(),
        ui->checkBox_MeanBlur_Pre_Anime4k->isChecked(), ui->checkBox_CASSharping_Pre_Anime4k->isChecked(),
        ui->checkBox_GaussianBlurWeak_Pre_Anime4k->isChecked(), ui->checkBox_GaussianBlur_Pre_Anime4k->isChecked(),
        ui->checkBox_BilateralFilter_Pre_Anime4k->isChecked(), ui->checkBox_BilateralFilterFaster_Pre_Anime4k->isChecked());
    const int post = filterMask(ui->checkBox_MedianBlur_Post_Anime4k->isChecked(),
        ui->checkBox_MeanBlur_Post_Anime4k->isChecked(), ui->checkBox_CASSharping_Post_Anime4k->isChecked(),
        ui->checkBox_GaussianBlurWeak_Post_Anime4k->isChecked(), ui->checkBox_GaussianBlur_Post_Anime4k->isChecked(),
        ui->checkBox_BilateralFilter_Post_Anime4k->isChecked(), ui->checkBox_BilateralFilterFaster_Post_Anime4k->isChecked());
    const bool gpuMode = ui->checkBox_GPUMode_Anime4K->isChecked();
    QJsonValue gpu(QJsonValue::Null);
    if (gpuMode && ui->checkBox_SpecifyGPU_Anime4k->isChecked()) {
        const QStringList selected = QProcess::splitCommand(Anime4k_GetGPUInfo());
        if (selected.size() != 4) {
            Image_ProcessingFailed(rowNum, tr("Unable to select an Anime4K GPU."));
            return 0;
        }
        gpu = QJsonObject{{"platform_id", selected.at(1).toInt()}, {"device_id", selected.at(3).toInt()}};
    }
    const QJsonObject settings{
        {"fast_mode", ui->checkBox_FastMode_Anime4K->isChecked()}, {"gpu_mode", gpuMode},
        {"gpgpu_model", ui->comboBox_GPGPUModel_A4k->currentText().toLower().trimmed()},
        {"opencl_parallel_io", ui->checkBox_OpenCLParallelIO_A4k->isChecked()},
        {"opencl_command_queues", ui->spinBox_OpenCLCommandQueues_A4k->value()},
        {"acnet", ui->checkBox_ACNet_Anime4K->isChecked()}, {"hdn_mode", ui->checkBox_HDNMode_Anime4k->isChecked()},
        {"preserve_alpha", alpha.toBool()}, {"passes", ui->spinBox_Passes_Anime4K->value()},
        {"push_color_count", ui->spinBox_PushColorCount_Anime4K->value()},
        {"push_color_strength", ui->doubleSpinBox_PushColorStrength_Anime4K->value()},
        {"push_gradient_strength", ui->doubleSpinBox_PushGradientStrength_Anime4K->value()},
        {"pre_processing_filters", ui->checkBox_EnablePreProcessing_Anime4k->isChecked() ? QJsonValue(pre) : QJsonValue(QJsonValue::Null)},
        {"post_processing_filters", ui->checkBox_EnablePostProcessing_Anime4k->isChecked() ? QJsonValue(post) : QJsonValue(QJsonValue::Null)},
        {"gpu", gpu}};
    const QString scaled = staging.filePath(QStringLiteral("scaled.png"));
    const int retries = int(qBound<qint64>(0, qint64(ui->spinBox_retry->value()) + ForceRetryCount - 1,
                                          std::numeric_limits<int>::max()));
    const int timeout = 120000;
    const int wait = int(qMin<qint64>(std::numeric_limits<int>::max(),
        qint64(timeout) * (qint64(retries) + 1) + qint64(retries) * 5000 + 5000));
    bool stopped = false, cancelAccepted = false;
    const QJsonObject response = backendClient->runCancellableImageRequest({
        {"type", "process_anime4k_image"}, {"input_path", input}, {"output_path", scaled},
        {"scale", scale}, {"denoise", denoise}, {"settings", settings},
        {"timeout_ms", timeout}, {"retry_count", retries}}, wait, &stopped, &cancelAccepted);
    const QJsonObject result = response.value("data").toObject();
    if (!result.value("finished").toBool()) {
        staging.setAutoRemove(false);
        qWarning().noquote() << "[image2x] unconfirmed image job; staging retained:" << staging.path();
    }
    if (stopped) {
        if (!cancelAccepted) qWarning() << "Image cancellation was not confirmed.";
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();
        return 0;
    }
    if (!response.value("ok").toBool() || !result.value("succeeded").toBool()) {
        QString diagnostic = result.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = result.value("message").toString();
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture.") + " " + diagnostic);
        return 0;
    }
    QString preparedInput = scaled;
    if (custom) {
        preparedInput = staging.filePath(QStringLiteral("resized.png"));
        const QJsonObject resized = ImageRequest::run(backendClient, {
            {"action", "resize"}, {"input_path", scaled}, {"output_path", preparedInput},
            {"width", width}, {"height", height}, {"aspect", Image_AspectMode()}}, stop);
        if (!resized.value("ok").toBool()) {
            failed(tr("Unable to resize the scaled picture."));
            return 0;
        }
    }
    const QString dimensionsName = custom ? QString::number(width) + "x" + QString::number(height)
                                          : QString::number(scale) + "x";
    const QString denoiseName = !custom && denoise != -1 ? "_" + QString::number(denoise) + "n" : QString();
    QString finalPath = names.value("directory").toString() + "/" + names.value("base_name").toString()
        + "_waifu2x_" + dimensionsName + denoiseName + "_" + names.value("extension").toString() + ".png";
    const QString label = resolution.status == ResolutionLookup::Status::Found
        ? QString::number(width) + "x" + QString::number(height) : QString("%1x").arg(requestedScale);
    const QJsonObject prepared = ImageRequest::run(backendClient, {
        {"action", "prepare_output"}, {"original_path", original}, {"input_path", preparedInput},
        {"output_path", finalPath}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()}, {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"scale_label", label}, {"denoise", denoise != -1 ? QJsonValue(denoise) : QJsonValue(QJsonValue::Null)}}, stop);
    if (!prepared.value("ok").toBool()) {
        failed(tr("Unable to save the processed image."));
        return 0;
    }
    preparedInput = prepared.value("data").toObject().value("input_path").toString();
    finalPath = prepared.value("data").toObject().value("output_path").toString();
    if (!ReProcess_MissingAlphaChannel && ui->checkBox_AutoDetectAlphaChannel->isChecked()) {
        const auto alphaLost = ImageRequest::alphaLost(backendClient, original, preparedInput);
        if (!alphaLost) {
            staging.setAutoRemove(false);
            Image_ProcessingFailed(rowNum, tr("Unable to inspect image transparency."));
            return 0;
        }
        if (*alphaLost) {
            emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
            return Anime4k_Image(rowNum, true);
        }
    }
    const QJsonObject published = ImageRequest::run(backendClient, {
        {"action", "publish"}, {"input_path", preparedInput}, {"output_path", finalPath},
        {"original_path", original}}, stop);
    if (!published.value("ok").toBool()) {
        failed(tr("Unable to safely save the result."));
        return 0;
    }
    if (ui->checkBox_DelOriginal->isChecked() || ui->checkBox_ReplaceOriginalFile->isChecked()) {
        const auto replacement = ReplaceOriginalFile(original, finalPath);
        if (replacement == ReplacementResult::Failed) {
            Image_ProcessingFailed(rowNum, tr("Unable to replace the original file."));
            return 0;
        }
        bool deleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
            deleted = QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()
                ? file_TrashOriginal(original, finalPath) : file_RemoveOriginal(original, finalPath);
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, deleted ? "Finished, original file deleted" : "Failed");
    } else {
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    if (ui->checkBox_OutPath_isEnabled->isChecked()) MoveFileToOutputPath(finalPath, original);
    emit Send_progressbar_Add();
    mutex_ThreadNumRunning.lock();
    ThreadNumRunning--;
    mutex_ThreadNumRunning.unlock();
    return 0;
#else
    //============================= 读取设置 ================================
    int ScaleRatio = 0;
    int denoiseLevel = ui->spinBox_DenoiseLevel_image->value();//获取降噪等级
    bool isDenoiseEnabled = (denoiseLevel != -1);//若降噪等级等于-1就是没启用降噪
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
#ifdef PLATFORM_LINUX
    const QJsonObject inspection = ImageRequest::inspect(backendClient, Table_model_image->item(rowNum,2)->text());
    const QJsonValue alpha = inspection.value("data").toObject().value("alpha");
    if (!inspection.value("ok").toBool()
        || inspection.value("event").toString() != QStringLiteral("image_media_result")
        || !alpha.isBool()) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect image transparency."));
        return 0;
    }
    const bool PreserveAlphaChannel = alpha.toBool();
#else
    bool PreserveAlphaChannel = Imgae_hasAlphaChannel(rowNum);
#endif
    QString OutPutPath_Final ="";
    //========================= 拆解map得到参数 =============================
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    if(!QFile::exists(SourceFile_fullPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();//线程数量统计-1
        return 0;
    }
    //========= 转换到 PNG =========
    QString SourceFile_fullPath_Original = SourceFile_fullPath;
    SourceFile_fullPath = Imgae_PreProcess(SourceFile_fullPath_Original,ReProcess_MissingAlphaChannel);
    if (SourceFile_fullPath.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to pre-process the image."));
        return 0;
    }
    //================================
    //  自定义分辨率设定
    //================================
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    const auto resolution = CustRes_lookup(SourceFile_fullPath_Original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + resolution.error);
        return 0;
    }
    if (resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        const auto &Res_map = resolution.record;
        ScaleRatio = CustRes_CalNewScaleRatio(SourceFile_fullPath,Res_map["height"].toInt(),Res_map["width"].toInt());
        if(ScaleRatio==0)
        {
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath_Original+tr("]. Error: [The resolution of the source file cannot be read, so the image cannot be scaled to a custom resolution.]"));
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning--;
            mutex_ThreadNumRunning.unlock();//线程数量统计-1
            return 0;
        }
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    else
    {
        double ScaleRatio_double_tmp = ui->doubleSpinBox_ScaleRatio_image->value();
        if(ScaleRatio_double_tmp == (int)ScaleRatio_double_tmp)
        {
            ScaleRatio = qRound(ScaleRatio_double_tmp);
        }
        else
        {
            CustRes_isEnabled=true;
            QMap<QString, QString> Res_map = DoubleScaleRatio_Cal_NewScaleRatio_NewHW(SourceFile_fullPath,ScaleRatio_double_tmp);
            //====
            if(Res_map.isEmpty())
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to read the resolution of the source file.]"));
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                mutex_ThreadNumRunning.lock();
                ThreadNumRunning--;
                mutex_ThreadNumRunning.unlock();//线程数量统计-1
                return 0;
            }
            //====
            ScaleRatio = Res_map["ScaleRatio"].toInt();
            CustRes_height = Res_map["Height_new"].toInt();
            CustRes_width = Res_map["width_new"].toInt();
        }
    }
    //=======================================================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString SourceFile_fullPath_FileName = file_getBaseName(SourceFile_fullPath);
    QString SourceFile_fullPath_FileExt = fileinfo.suffix();
    QString SourceFile_fullPath_FolderPath = file_getFolderPath(fileinfo);
    QString OutPut_Path = SourceFile_fullPath_FolderPath + "/" + SourceFile_fullPath_FileName + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_"+SourceFile_fullPath_FileExt+".png";
    if(isDenoiseEnabled == true)
    {
        OutPut_Path = SourceFile_fullPath_FolderPath + "/" + SourceFile_fullPath_FileName + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_"+QString::number(denoiseLevel, 10)+"n_"+SourceFile_fullPath_FileExt+".png";
    }
    else
    {
        OutPut_Path = SourceFile_fullPath_FolderPath + "/" + SourceFile_fullPath_FileName + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x_"+SourceFile_fullPath_FileExt+".png";
    }
    //============================== 放大 =======================================
    QProcess *Waifu2x = new QProcess();
    QString CMD = "\"" + Anime4k_ProgramPath + "\" -i \"" + SourceFile_fullPath + "\" -o \"" + OutPut_Path + "\" -z " + QString::number(ScaleRatio, 10) + HDNDenoiseLevel_image + Anime4k_ReadSettings(PreserveAlphaChannel);
    //========
    for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
    {
        StartProcessCommand(Waifu2x, CMD);
        while(!Waifu2x->waitForStarted(100)&&!QProcess_stop) {}
        while(!Waifu2x->waitForFinished(500)&&!QProcess_stop)
        {
            if(waifu2x_STOP)
            {
                Waifu2x->close();
                QFile::remove(OutPut_Path);
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                mutex_ThreadNumRunning.lock();
                ThreadNumRunning--;
                mutex_ThreadNumRunning.unlock();
                return 0;
            }
        }
        DelTrash_ForceRetry_Anime4k(OutPut_Path);//删除强制关闭导致生成的垃圾缓存文件
        if(QFile::exists(OutPut_Path))//判断是否成功输出目标文件
        {
            break;
        }
        else
        {
            if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
            Delay_sec_sleep(5);
            emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
        }
    }
    //========
    if(QFile::exists(OutPut_Path)==false)
    {
        if(SourceFile_fullPath_Original!=SourceFile_fullPath)
        {
            QFile::remove(SourceFile_fullPath);
        }
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath_Original+tr("]. Error: [Unable to scale the picture.]"));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();
        return 0;
    }
    //============================ 调整大小 ====================================================
    if(CustRes_isEnabled == true)
    {
        do
        {
            #ifdef PLATFORM_LINUX
        const bool imageResizeSucceeded = ImageRequest::resize(backendClient, OutPut_Path, OutPut_Path, CustRes_width, CustRes_height, Image_AspectMode());
#else
QImage qimage_adj(OutPut_Path);
            //读取放大后的图片并调整大小
            QImage qimage_adj_scaled = qimage_adj.scaled(CustRes_width,CustRes_height,CustRes_AspectRatioMode,Qt::SmoothTransformation);
            QImageWriter qimageW_adj;
            qimageW_adj.setFormat("png");
            qimageW_adj.setFileName(OutPut_Path);
            if(qimageW_adj.canWrite())
            {
                qimageW_adj.write(qimage_adj_scaled);
            }
        const bool imageResizeSucceeded = QFile::exists(OutPut_Path);
#endif
            if(!imageResizeSucceeded || !QFile::exists(OutPut_Path))
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to resize the scaled picture to the target size]"));
                emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                mutex_ThreadNumRunning.lock();
                ThreadNumRunning--;
                mutex_ThreadNumRunning.unlock();//线程数量统计-1
                return 0;
            }
        }
        while(false);
        QString OutPut_Path_CustRes = SourceFile_fullPath_FolderPath + "/" + SourceFile_fullPath_FileName + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height, 10)+"_"+SourceFile_fullPath_FileExt+".png";
#ifdef PLATFORM_LINUX
        if (!ImageRequest::publish(backendClient, OutPut_Path, OutPut_Path_CustRes, SourceFile_fullPath_Original))
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to save the resized image."));
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            mutex_ThreadNumRunning.lock();
            ThreadNumRunning--;
            mutex_ThreadNumRunning.unlock();
            return 0;
        }
#else
        QFile::remove(OutPut_Path_CustRes);
        QFile::rename(OutPut_Path,OutPut_Path_CustRes);
#endif
        //=========================== 另存为JPG&压缩JPG ===========================================
        OutPutPath_Final = SaveImageAs_FormatAndQuality(SourceFile_fullPath_Original,OutPut_Path_CustRes,isDenoiseEnabled,denoiseLevel);
    }
    else
    {
        //=========================== 另存为JPG&压缩JPG ===========================================
        OutPutPath_Final = SaveImageAs_FormatAndQuality(SourceFile_fullPath_Original,OutPut_Path,isDenoiseEnabled,denoiseLevel);
    }
    if (OutPutPath_Final.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to save the processed image."));
        return 0;
    }
    //================== 检查是否丢失了透明通道 =====================
    if(ReProcess_MissingAlphaChannel==false)
    {
        #ifdef PLATFORM_LINUX
        const auto alphaLost = ui->checkBox_AutoDetectAlphaChannel->isChecked()
            ? ImageRequest::alphaLost(backendClient, SourceFile_fullPath_Original, OutPutPath_Final)
            : std::optional<bool>(false);
        if (!alphaLost) {
            Image_ProcessingFailed(rowNum, tr("Unable to inspect image transparency."));
            return 0;
        }
        if (*alphaLost)
#else
QImage QImage_Final(OutPutPath_Final);
        if(PreserveAlphaChannel == true && QImage_Final.hasAlphaChannel() == false && ui->checkBox_AutoDetectAlphaChannel->isChecked())
#endif
        {
            QFile::remove(OutPutPath_Final);
            emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
            return Anime4k_Image(rowNum,true);
        }
    }
    //============================= 删除原文件 & 更新table status ============================
    if(SourceFile_fullPath_Original!=SourceFile_fullPath)
    {
        QFile::remove(SourceFile_fullPath);
    }
    if(DelOriginal == true)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath_Original,OutPutPath_Final);
        if (replacement == ReplacementResult::Failed) {
            Image_ProcessingFailed(rowNum, tr("Unable to replace the original file."));
            return 0;
        }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath_Original, OutPutPath_Final);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath_Original, OutPutPath_Final);
            }
        }
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(OutPutPath_Final,SourceFile_fullPath_Original);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //=========================== 更新线程数量统计==============================
    mutex_ThreadNumRunning.lock();
    ThreadNumRunning--;
    mutex_ThreadNumRunning.unlock();//线程数量统计-1
    //=======
    return 0;
#endif
}
/*
 处理GIF
*/
int MainWindow::Anime4k_GIF(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_gif->value();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    int Sub_gif_ThreadNumRunning = 0;
    QString OutPutPath_Final ="";
    //========================= 拆解map得到参数 =============================
    emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_gif->item(rowNum,2)->text();
    if(!QFile::exists(SourceFile_fullPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //==========================
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    const auto resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if (resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        const auto &Res_map = resolution.record;
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    //==========================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    QString ResGIFPath = file_path + "/" + file_name + "_waifu2x_"+QString::number(ScaleRatio, 10)+"x.gif";
    //=========================== 获取帧时间 ====================================
    int GIF_Duration = Gif_getDuration(SourceFile_fullPath);
    if(GIF_Duration==0)//检查是否成功获取duration
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Can't get Duration value of GIF file.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        //file_DelDir(SplitFramesFolderPath);
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============================== 拆分 ==========================================
    QString SplitFramesFolderPath = file_path+"/"+file_name+"_SplitFrames_W2xEX";//拆分后存储frame的文件夹
    Gif_splitGif(SourceFile_fullPath,SplitFramesFolderPath);
    //============================== 扫描获取文件名 ===============================
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if(Frame_fileName_list.isEmpty())//检查是否成功拆分gif
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Can't split GIF into frames.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        file_DelDir(SplitFramesFolderPath);
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //===========建立存储放大后frame的文件夹===========
    QString ScaledFramesFolderPath = SplitFramesFolderPath+"/ScaledFrames_W2xEX";
    if(file_isDirExist(ScaledFramesFolderPath))
    {
        file_DelDir(ScaledFramesFolderPath);
        file_mkDir(ScaledFramesFolderPath);
    }
    else
    {
        file_mkDir(ScaledFramesFolderPath);
    }
    //=============================开始放大==========================
    //启动进度条
    ReportCurrentFileStart(file_name+"."+file_ext,Frame_fileName_list.size());
    FileProgressWatch_isEnabled=true;
    QFuture<void> FileProgressWatch_QFuture = StartFileProgressWatch(ScaledFramesFolderPath);
    if(ui->checkBox_ShowInterPro->isChecked()==false)
    {
        FileProgressWatch_isEnabled=false;
        FileProgressWatch_QFuture.cancel();
        ReportCurrentFileStop();
    }
    //=======获取显卡信息========
    int NumOfGPU = 1;
    if(ui->checkBox_SpecifyGPU_Anime4k->isChecked()==true)
    {
        NumOfGPU = Get_NumOfGPU_Anime4k();
    }
    //============创建显卡文件夹===========
    QStringList GPU_SplitFramesFolderPath_List;
    for(int i = 0; i < NumOfGPU; i++)
    {
        QString GPU_SplitFramesFolderPath = SplitFramesFolderPath+"/"+"GPU_"+QString::number(i);
        if(file_isDirExist(GPU_SplitFramesFolderPath))
        {
            file_DelDir(GPU_SplitFramesFolderPath);
            file_mkDir(GPU_SplitFramesFolderPath);
        }
        else
        {
            file_mkDir(GPU_SplitFramesFolderPath);
        }
        GPU_SplitFramesFolderPath_List.append(GPU_SplitFramesFolderPath);
    }
    int TotalFramesNum = Frame_fileName_list.size();
    int FramesNumForEachGPU = TotalFramesNum/NumOfGPU;
    if(FramesNumForEachGPU<1)FramesNumForEachGPU=1;
    int start_num=0;
    for(int x = 0; x < GPU_SplitFramesFolderPath_List.size(); x++)
    {
        if(x==GPU_SplitFramesFolderPath_List.size()-1)FramesNumForEachGPU=TotalFramesNum;
        QStringList file_waitformove = Frame_fileName_list.mid(start_num,FramesNumForEachGPU);
        for(int i = 0; i < file_waitformove.size(); i++)
        {
            QString FileName = file_waitformove.at(i);
            QFile::rename(SplitFramesFolderPath+"/"+FileName,GPU_SplitFramesFolderPath_List.at(x)+"/"+FileName);
        }
        start_num+=FramesNumForEachGPU;
    }
    //===
    QMap<QString,QString> Sub_Thread_info;
    Sub_Thread_info["ScaledFramesFolderPath"]=ScaledFramesFolderPath;
    if(CustRes_isEnabled == true)
    {
        Sub_Thread_info["ScaleRatio"] = QString("%1").arg(CustRes_CalNewScaleRatio(SourceFile_fullPath,CustRes_height,CustRes_width));
    }
    else
    {
        Sub_Thread_info["ScaleRatio"] = QString("%1").arg(qRound(ui->doubleSpinBox_ScaleRatio_gif->value()));
    }
    //=========================
    bool Frame_failed = false;//放大失败标志
    //=========================
    for(int i = 0; i < GPU_SplitFramesFolderPath_List.size(); i++)
    {
        Sub_Thread_info["SplitFramesFolderPath"]=GPU_SplitFramesFolderPath_List.at(i);
        mutex_SubThreadNumRunning.lock();
        Sub_gif_ThreadNumRunning++;
        mutex_SubThreadNumRunning.unlock();
        QtConcurrent::run(this,&MainWindow::Anime4k_GIF_scale,Sub_Thread_info,&Sub_gif_ThreadNumRunning,&Frame_failed);
        while (Sub_gif_ThreadNumRunning >= NumOfGPU)
        {
            Delay_msec_sleep(500);
        }
        if(waifu2x_STOP)
        {
            while (Sub_gif_ThreadNumRunning > 0)
            {
                Delay_msec_sleep(500);
            }
            FileProgressWatch_isEnabled=false;
            FileProgressWatch_QFuture.cancel();
            file_DelDir(SplitFramesFolderPath);
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        if(Frame_failed)
        {
            while (Sub_gif_ThreadNumRunning > 0) Delay_msec_sleep(500);
            FileProgressWatch_isEnabled=false;
            FileProgressWatch_QFuture.cancel();
            ReportCurrentFileStop();
            Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Failed to scale frames.]"));
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;//如果启用stop位,则直接return
        }
    }
    while (Sub_gif_ThreadNumRunning!=0)
    {
        Delay_msec_sleep(500);
    }
    FileProgressWatch_isEnabled=false;
    FileProgressWatch_QFuture.cancel();
    ReportCurrentFileStop();
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList Frame_fileName_list_scaled;
    bool framesListed = file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled);
    if(Frame_failed || !framesListed || Frame_fileName_list.size()!=Frame_fileName_list_scaled.size())
    {
        Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Failed to scale frames.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //======================================== 组装 ======================================================
    if(CustRes_isEnabled)
    {
        ResGIFPath = file_path + "/" + file_name + "_waifu2x_"+QString::number(CustRes_width, 10)+"x"+QString::number(CustRes_height,10)+".gif";
    }
    //=======================
    //  修改文件名,添加降噪等级
    //=======================
    int denoiseLevel = ui->spinBox_DenoiseLevel_gif->value();
    if(denoiseLevel != -1)
    {
        QFileInfo fileinfo_tmp(ResGIFPath);
        ResGIFPath = file_getFolderPath(fileinfo_tmp) + "/" + file_getBaseName(ResGIFPath) + "_"+QString::number(denoiseLevel, 10)+"n.gif";
    }
    //======================
    const bool assembled = Gif_assembleGif(ResGIFPath,ScaledFramesFolderPath,GIF_Duration,CustRes_isEnabled,CustRes_height,CustRes_width,false,SourceFile_fullPath);
    if(!assembled || !QFile::exists(ResGIFPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble gif.]"));
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    OutPutPath_Final = ResGIFPath;
    //======================================= 优化gif ===================================================
    if(ui->checkBox_OptGIF->isChecked() == true)
    {
        QFileInfo fileinfo_tmp(OutPutPath_Final);
        QString ResGIFPath_compressed = file_getFolderPath(fileinfo_tmp) + "/" + file_getBaseName(OutPutPath_Final) + "_opt.gif";
        OutPutPath_Final = Gif_compressGif(ResGIFPath,ResGIFPath_compressed);
    }
    //============================== 删除缓存文件 ====================================================
    file_DelDir(SplitFramesFolderPath);
    //============================= 删除原文件 &  & 更新table status ============================
    if(DelOriginal)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath,OutPutPath_Final);
        if (replacement == ReplacementResult::Failed) {
            emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath, OutPutPath_Final);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath, OutPutPath_Final);
            }
        }
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(OutPutPath_Final,SourceFile_fullPath);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //===========================  ==============================
    return 0;
}
/*
Anime4k GIF放大子线程
放大,修改大小
*/
int MainWindow::Anime4k_GIF_scale(QMap<QString,QString> Sub_Thread_info,int *Sub_gif_ThreadNumRunning,bool *Frame_failed)
{
    bool AllFinished=true;
    QString SplitFramesFolderPath = Sub_Thread_info["SplitFramesFolderPath"];
    QString ScaledFramesFolderPath = Sub_Thread_info["ScaledFramesFolderPath"];
    //==================
    // 生成输出文件列表
    //==================
    QStringList OutPutFilesFullPathList;
    do
    {
        QStringList InputFilesNameList;
        if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &InputFilesNameList))
        {
            mutex_SubThreadNumRunning.lock();
            *Frame_failed = true;
            *Sub_gif_ThreadNumRunning = *Sub_gif_ThreadNumRunning-1;
            mutex_SubThreadNumRunning.unlock();
            return 0;
        }
        for(int i=0; i<InputFilesNameList.size(); i++)
        {
            OutPutFilesFullPathList.append(ScaledFramesFolderPath+"/"+InputFilesNameList.at(i));
        }
    }
    while(false);
    int OutPutFilesFullPathList_size = OutPutFilesFullPathList.size();
    //=======
    QString CMD = "\"" + Anime4k_ProgramPath + "\" -i \"" + SplitFramesFolderPath + "\" -o \"" + ScaledFramesFolderPath + "\" -z " + QString::number(Sub_Thread_info["ScaleRatio"].toInt(), 10) + HDNDenoiseLevel_gif + Anime4k_ReadSettings(false);
    QProcess *Anime4k = new QProcess();
    //=======
    for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
    {
        StartProcessCommand(Anime4k, CMD);
        while(!Anime4k->waitForStarted(100)&&!QProcess_stop) {}
        while(!Anime4k->waitForFinished(500)&&!QProcess_stop)
        {
            if(waifu2x_STOP)
            {
                Anime4k->close();
                mutex_SubThreadNumRunning.lock();
                *Sub_gif_ThreadNumRunning=*Sub_gif_ThreadNumRunning-1;
                mutex_SubThreadNumRunning.unlock();
                return 0;
            }
        }
        AllFinished = true;
        for(int i=0; i<OutPutFilesFullPathList_size; i++)
        {
            if(QFile::exists(OutPutFilesFullPathList.at(i))==false)
            {
                if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                Delay_sec_sleep(5);
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                AllFinished=false;
                break;
            }
        }
        if(AllFinished == true)break;
    }
    //=========
    AllFinished = true;
    for(int i=0; i<OutPutFilesFullPathList_size; i++)
    {
        if(QFile::exists(OutPutFilesFullPathList.at(i))==false)
        {
            AllFinished=false;
            break;
        }
    }
    if(AllFinished == true)
    {
        file_DelDir(SplitFramesFolderPath);
    }
    else
    {
        *Frame_failed=true;
    }
    //========
    mutex_SubThreadNumRunning.lock();
    *Sub_gif_ThreadNumRunning=*Sub_gif_ThreadNumRunning-1;
    mutex_SubThreadNumRunning.unlock();
    //========
    return 0;
}
/*
#### 正常处理 ####
调用Anime4k处理视频
读取设置,拆分,创建放大子线程,组装视频
*/
int MainWindow::Anime4k_Video(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool isCacheExists = false;
    bool isVideoConfigChanged = true;
    int Sub_video_ThreadNumRunning = 0;
    //========================= 拆解map得到参数 =============================
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_video->item(rowNum,2)->text();
    if(!QFile::exists(SourceFile_fullPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //==========================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    //===================================================================
    //生成mp4
    QString video_mp4_fullpath=video_To_CFRMp4(SourceFile_fullPath);
    if(!QFile::exists(video_mp4_fullpath))//检查是否成功生成mp4
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Cannot convert video format to mp4.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    QJsonObject jobNames;
    if (!processingVideoNames(backendClient, SourceFile_fullPath, &jobNames)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    QString AudioPath = jobNames.value("audio").toString();
    QString SplitFramesFolderPath = jobNames.value("split").toString();
    QString ScaledFramesFolderPath = jobNames.value("scaled").toString();
    //==========================
    // 读取自定义分辨率设定
    //==========================
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    const auto resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if (resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        const auto &Res_map = resolution.record;
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    //==========================
    //   检测之前的视频配置文件
    //==========================
    QString VideoConfiguration_fullPath = jobNames.value("config").toString();
    if(QFile::exists(VideoConfiguration_fullPath))
    {
        QSettings *configIniRead = new QSettings(VideoConfiguration_fullPath, QSettings::IniFormat);
        configIniRead->setIniCodec(QTextCodec::codecForName("UTF-8"));
        //=================== 加载之前存储的视频信息 =========================
        int ScaleRatio_old = configIniRead->value("/VideoConfiguration/ScaleRatio").toInt();
        bool CustRes_isEnabled_old = configIniRead->value("/VideoConfiguration/CustRes_isEnabled").toBool();
        int CustRes_height_old = configIniRead->value("/VideoConfiguration/CustRes_height").toInt();
        int CustRes_width_old = configIniRead->value("/VideoConfiguration/CustRes_width").toInt();
        QString EngineName_old = configIniRead->value("/VideoConfiguration/EngineName").toString();
        bool isProcessBySegment_old = configIniRead->value("/VideoConfiguration/isProcessBySegment").toBool();
        //=================== 比对信息 ================================
        if(EngineName_old=="anime4k")
        {
            if(CustRes_isEnabled_old==false&&CustRes_isEnabled==false)
            {
                if(ScaleRatio_old!=ScaleRatio)
                {
                    isVideoConfigChanged=true;
                }
                else
                {
                    isVideoConfigChanged=false;
                }
            }
            else
            {
                if(CustRes_isEnabled_old==true&&CustRes_isEnabled==true)
                {
                    if(CustRes_height_old!=CustRes_height||CustRes_width_old!=CustRes_width)
                    {
                        isVideoConfigChanged=true;
                    }
                    else
                    {
                        isVideoConfigChanged=false;
                    }
                }
                else
                {
                    isVideoConfigChanged=true;
                }
            }
            if(isProcessBySegment_old==true)
            {
                isVideoConfigChanged=true;
            }
        }
        else
        {
            isVideoConfigChanged=true;
        }
    }
    else
    {
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"anime4k",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
    }
    //=======================
    //   检测缓存是否存在
    //=======================
    if(QFile::exists(video_mp4_fullpath)&&file_isDirExist(SplitFramesFolderPath)&&file_isDirExist(ScaledFramesFolderPath)&&QFile::exists(VideoConfiguration_fullPath))
    {
        if(!isVideoConfigChanged)
        {
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file is detected and processing of the previous video cache will continue. If you want to restart processing of the current video:[")+SourceFile_fullPath+tr("], delete the cache manually."));
        }
        else
        {
            //========
            QFile::remove(VideoConfiguration_fullPath);
            file_DelDir(SplitFramesFolderPath);
            QFile::remove(AudioPath);
            DelVfiDir(video_mp4_fullpath);
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"anime4k",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
            //=======
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file was detected, but because you changed the settings about the video resolution, the previous cache will be deleted and processing of the video:[")+SourceFile_fullPath+tr("] will restart."));
        }
    }
    else
    {
        //========
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        QFile::remove(AudioPath);
        DelVfiDir(video_mp4_fullpath);
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"anime4k",false,"","",ui->groupBox_FrameInterpolation->isChecked(),0);
        //========
    }
    //==========================================
    //                   拆分(正常)
    //==========================================
    if(!isCacheExists)
    {
        if(file_isDirExist(SplitFramesFolderPath))
        {
            file_DelDir(SplitFramesFolderPath);
            file_mkDir(SplitFramesFolderPath);
        }
        else
        {
            file_mkDir(SplitFramesFolderPath);
        }
        QFile::remove(AudioPath);
        bool splitSucceeded = video_video2images(video_mp4_fullpath,SplitFramesFolderPath,AudioPath);
        if(waifu2x_STOP)
        {
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        if(!splitSucceeded)
        {
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
    }
    //============================== 扫描获取文件名 ===============================
    QStringList Frame_fileName_list;
    if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if(!isCacheExists)
    {
        if(Frame_fileName_list.isEmpty())//检查是否成功拆分为帧
        {
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;//如果启用stop位,则直接return
        }
    }
    //============================== 放大 =======================================
    //===========建立存储放大后frame的文件夹===========
    if(!isCacheExists)
    {
        if(file_isDirExist(ScaledFramesFolderPath))
        {
            file_DelDir(ScaledFramesFolderPath);
            file_mkDir(ScaledFramesFolderPath);
        }
        else
        {
            file_mkDir(ScaledFramesFolderPath);
        }
    }
    //==========开始放大==========================
    QStringList scaledFramesForProgress;
    if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFramesForProgress))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    ReportCurrentFileStart(file_name+"."+file_ext,(Frame_fileName_list.size()+scaledFramesForProgress.size()));
    FileProgressWatch_isEnabled=true;
    QFuture<void> FileProgressWatch_QFuture = StartFileProgressWatch(ScaledFramesFolderPath);
    if(ui->checkBox_ShowInterPro->isChecked()==false)
    {
        FileProgressWatch_isEnabled=false;
        FileProgressWatch_QFuture.cancel();
        ReportCurrentFileStop();
    }
    //=======获取显卡信息========
    int NumOfGPU = 1;
    if(ui->checkBox_SpecifyGPU_Anime4k->isChecked()==true)
    {
        NumOfGPU = Get_NumOfGPU_Anime4k();
    }
    //============创建显卡文件夹===========
    QStringList GPU_SplitFramesFolderPath_List;
    for(int i = 0; i < NumOfGPU; i++)
    {
        QString GPU_SplitFramesFolderPath = SplitFramesFolderPath+"/"+"GPU_"+QString::number(i);
        if(file_isDirExist(GPU_SplitFramesFolderPath)==false)
        {
            file_DelDir(GPU_SplitFramesFolderPath);
            file_mkDir(GPU_SplitFramesFolderPath);
        }
        else
        {
            file_mkDir(GPU_SplitFramesFolderPath);
        }
        GPU_SplitFramesFolderPath_List.append(GPU_SplitFramesFolderPath);
    }
    int TotalFramesNum = Frame_fileName_list.size();
    int FramesNumForEachGPU = TotalFramesNum/NumOfGPU;
    if(FramesNumForEachGPU<1)FramesNumForEachGPU=1;
    int start_num=0;
    for(int x = 0; x < GPU_SplitFramesFolderPath_List.size(); x++)
    {
        if(x==GPU_SplitFramesFolderPath_List.size()-1)FramesNumForEachGPU=TotalFramesNum;
        QStringList file_waitformove = Frame_fileName_list.mid(start_num,FramesNumForEachGPU);
        for(int i = 0; i < file_waitformove.size(); i++)
        {
            QString FileName = file_waitformove.at(i);
            QFile::rename(SplitFramesFolderPath+"/"+FileName,GPU_SplitFramesFolderPath_List.at(x)+"/"+FileName);
        }
        start_num+=FramesNumForEachGPU;
    }
    //=========================
    bool Frame_failed = false;//放大失败标志
    QMap<QString,QString> Sub_Thread_info;
    Sub_Thread_info["ScaledFramesFolderPath"]=ScaledFramesFolderPath;
    if(CustRes_isEnabled == true)
    {
        Sub_Thread_info["ScaleRatio"] = QString("%1").arg(CustRes_CalNewScaleRatio(video_mp4_fullpath,CustRes_height,CustRes_width));
    }
    else
    {
        Sub_Thread_info["ScaleRatio"] = QString("%1").arg(ScaleRatio);
    }
    //=========================
    for(int i = 0; i < GPU_SplitFramesFolderPath_List.size(); i++)
    {
        Sub_Thread_info["SplitFramesFolderPath"]=GPU_SplitFramesFolderPath_List.at(i);
        mutex_SubThreadNumRunning.lock();
        Sub_video_ThreadNumRunning++;
        mutex_SubThreadNumRunning.unlock();
        QtConcurrent::run(this,&MainWindow::Anime4k_Video_scale,Sub_Thread_info,&Sub_video_ThreadNumRunning,&Frame_failed);
        while (Sub_video_ThreadNumRunning >= NumOfGPU)
        {
            Delay_msec_sleep(500);
        }
        if(waifu2x_STOP)
        {
            while (Sub_video_ThreadNumRunning > 0)
            {
                Delay_msec_sleep(500);
            }
            FileProgressWatch_isEnabled=false;
            FileProgressWatch_QFuture.cancel();
            Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        if(Frame_failed)
        {
            while (Sub_video_ThreadNumRunning > 0) Delay_msec_sleep(500);
            FileProgressWatch_isEnabled=false;
            FileProgressWatch_QFuture.cancel();
            ReportCurrentFileStop();
            Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Failed to scale frames.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;//如果启用stop位,则直接return
        }
    }
    while (Sub_video_ThreadNumRunning!=0)
    {
        Delay_msec_sleep(500);
    }
    FileProgressWatch_isEnabled=false;
    FileProgressWatch_QFuture.cancel();
    ReportCurrentFileStop();
    //================ 扫描放大后的帧文件数量,判断是否放大成功 =======================
    QStringList Frame_fileName_list_scaled;
    if(Frame_failed || !file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled) || Frame_fileName_list_scaled.size()<Frame_fileName_list.size())
    {
        Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to scale all frames.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //======================================== 组装 ======================================================
    //确定是否插入降噪值
    int denoiseLevel = ui->spinBox_DenoiseLevel_video->value();
    //生成最终视频文件名
    QString video_mp4_scaled_fullpath = "";
    const QString dimensions = CustRes_isEnabled
        ? QString::number(CustRes_width) + "x" + QString::number(CustRes_height)
        : QString::number(ScaleRatio) + "x";
    if (!processingVideoOutput(backendClient, SourceFile_fullPath, dimensions,
                               denoiseLevel == -1 ? QJsonValue() : QJsonValue(denoiseLevel),
                               &video_mp4_scaled_fullpath)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    const int assemblyResult = video_images2video(video_mp4_fullpath,video_mp4_scaled_fullpath,ScaledFramesFolderPath,AudioPath,CustRes_isEnabled,CustRes_height,CustRes_width,false);
    if(assemblyResult < 0 || QFile::exists(video_mp4_scaled_fullpath)==false)//检查是否成功成功生成视频
    {
        if(waifu2x_STOP)
        {
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble pictures into videos.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============================== 删除缓存文件 ====================================================
    if(ui->checkBox_KeepVideoCache->isChecked()==false)
    {
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        QFile::remove(AudioPath);
        if(SourceFile_fullPath!=video_mp4_fullpath)QFile::remove(video_mp4_fullpath);
    }
    else
    {
        DelOriginal=false;
    }
    //============================= 删除原文件 &  & 更新table status ============================
    if(DelOriginal)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath,video_mp4_scaled_fullpath);
        if (replacement == ReplacementResult::Failed) {
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
        }
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(video_mp4_scaled_fullpath,SourceFile_fullPath);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //===========================  ==============================
    return 0;
}
/*
#### 分段处理 ####
调用Anime4k处理视频
读取设置,拆分,创建放大子线程,组装视频
*/
int MainWindow::Anime4k_Video_BySegment(int rowNum)
{
    CurrentFileProgressScope progressScope(this);
    //============================= 读取设置 ================================
    int ScaleRatio = ui->doubleSpinBox_ScaleRatio_video->value();
    bool DelOriginal = (ui->checkBox_DelOriginal->isChecked()||ui->checkBox_ReplaceOriginalFile->isChecked());
    bool isVideoConfigChanged = true;
    int Sub_video_ThreadNumRunning = 0;
    int SegmentDuration = ui->spinBox_SegmentDuration->value();
    //========================= 拆解map得到参数 =============================
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString SourceFile_fullPath = Table_model_video->item(rowNum,2)->text();
    if(!QFile::exists(SourceFile_fullPath))
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    //==========================
    QFileInfo fileinfo(SourceFile_fullPath);
    QString file_name = file_getBaseName(SourceFile_fullPath);
    QString file_ext = fileinfo.suffix();
    QString file_path = file_getFolderPath(fileinfo);
    //===================================================================
    //生成mp4
    QString video_mp4_fullpath=video_To_CFRMp4(SourceFile_fullPath);
    if(!QFile::exists(video_mp4_fullpath))//检查是否成功生成mp4
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Cannot convert video format to mp4.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============= 读取自定义分辨率 =============
    bool CustRes_isEnabled = false;
    int CustRes_height=0;
    int CustRes_width=0;
    const auto resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if (resolution.status == ResolutionLookup::Status::Found)
    {
        CustRes_isEnabled=true;
        const auto &Res_map = resolution.record;
        CustRes_height=Res_map["height"].toInt();
        CustRes_width=Res_map["width"].toInt();
    }
    //=================
    QJsonObject jobNames;
    if (!processingVideoNames(backendClient, SourceFile_fullPath, &jobNames)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    QString AudioPath = jobNames.value("audio").toString();
    QString SplitFramesFolderPath = jobNames.value("split").toString();
    QString ScaledFramesFolderPath = jobNames.value("scaled").toString();
    //===
    QString VideoClipsFolderPath, VideoClipsFolderName;
    if (!processingVideoClips(backendClient, SourceFile_fullPath, video_getClipsFolderNo(), &VideoClipsFolderPath, &VideoClipsFolderName)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); emit Send_progressbar_Add(); return 0;
    }
    const ProcessingClipReservation clipReservation(VideoClipsFolderPath);
    //==========================
    //   检测之前的视频配置文件
    //==========================
    QString VideoConfiguration_fullPath = jobNames.value("config").toString();
    if(QFile::exists(VideoConfiguration_fullPath))
    {
        QSettings *configIniRead = new QSettings(VideoConfiguration_fullPath, QSettings::IniFormat);
        configIniRead->setIniCodec(QTextCodec::codecForName("UTF-8"));
        //=================== 加载之前存储的视频信息 =========================
        int ScaleRatio_old = configIniRead->value("/VideoConfiguration/ScaleRatio").toInt();
        bool CustRes_isEnabled_old = configIniRead->value("/VideoConfiguration/CustRes_isEnabled").toBool();
        int CustRes_height_old = configIniRead->value("/VideoConfiguration/CustRes_height").toInt();
        int CustRes_width_old = configIniRead->value("/VideoConfiguration/CustRes_width").toInt();
        QString EngineName_old = configIniRead->value("/VideoConfiguration/EngineName").toString();
        bool isProcessBySegment_old = configIniRead->value("/VideoConfiguration/isProcessBySegment").toBool();
        bool isVideoFrameInterpolationEnabled_old = configIniRead->value("/VideoConfiguration/isVideoFrameInterpolationEnabled").toBool();
        int MultipleOfFPS_old = configIniRead->value("/VideoConfiguration/MultipleOfFPS").toInt();
        //=================== 比对信息 ================================
        if(EngineName_old=="anime4k")
        {
            if(CustRes_isEnabled_old==false&&CustRes_isEnabled==false)
            {
                if(ScaleRatio_old!=ScaleRatio)
                {
                    isVideoConfigChanged=true;
                }
                else
                {
                    isVideoConfigChanged=false;
                }
            }
            else
            {
                if(CustRes_isEnabled_old==true&&CustRes_isEnabled==true)
                {
                    if(CustRes_height_old!=CustRes_height||CustRes_width_old!=CustRes_width)
                    {
                        isVideoConfigChanged=true;
                    }
                    else
                    {
                        isVideoConfigChanged=false;
                    }
                }
                else
                {
                    isVideoConfigChanged=true;
                }
            }
            if(isProcessBySegment_old == false)
            {
                isVideoConfigChanged=true;
            }
            if(isVideoFrameInterpolationEnabled_old != ui->groupBox_FrameInterpolation->isChecked())
            {
                isVideoConfigChanged=true;
            }
            if(MultipleOfFPS_old != ui->spinBox_MultipleOfFPS_VFI->value() && ui->groupBox_FrameInterpolation->isChecked())
            {
                isVideoConfigChanged=true;
            }
        }
        else
        {
            isVideoConfigChanged=true;
        }
        //============ 修正文件夹名称 =============
        QString VideoClipsFolderPath_old = configIniRead->value("/VideoConfiguration/VideoClipsFolderPath").toString();
        QString VideoClipsFolderName_old = configIniRead->value("/VideoConfiguration/VideoClipsFolderName").toString();
        file_mkDir(VideoClipsFolderPath_old);
        if(file_isDirExist(VideoClipsFolderPath_old)==true)
        {
            VideoClipsFolderPath = VideoClipsFolderPath_old;
            VideoClipsFolderName = VideoClipsFolderName_old;
        }
    }
    else
    {
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"anime4k",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),ui->spinBox_MultipleOfFPS_VFI->value());
    }
    //=======================
    //   检测缓存是否存在
    //=======================
    if(file_isDirExist(SplitFramesFolderPath))
    {
        if(!isVideoConfigChanged)
        {
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file is detected and processing of the previous video cache will continue. If you want to restart processing of the current video:[")+SourceFile_fullPath+tr("], delete the cache manually."));
        }
        else
        {
            //========
            QFile::remove(VideoConfiguration_fullPath);
            file_DelDir(SplitFramesFolderPath);
            if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
            QFile::remove(AudioPath);
            DelVfiDir(video_mp4_fullpath);
            emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"anime4k",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),ui->spinBox_MultipleOfFPS_VFI->value());
            //=======
            emit Send_TextBrowser_NewMessage(tr("The previous video cache file was detected, but because you changed the settings about the video resolution, the previous cache will be deleted and processing of the video:[")+SourceFile_fullPath+tr("] will restart."));
        }
    }
    else
    {
        //========
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
        QFile::remove(AudioPath);
        DelVfiDir(video_mp4_fullpath);
        emit Send_video_write_VideoConfiguration(VideoConfiguration_fullPath,ScaleRatio,0,CustRes_isEnabled,CustRes_height,CustRes_width,"anime4k",true,VideoClipsFolderPath,VideoClipsFolderName,ui->groupBox_FrameInterpolation->isChecked(),ui->spinBox_MultipleOfFPS_VFI->value());
        //========
    }
    /*====================================
                  提取音频
    ======================================*/
    if(!QFile::exists(AudioPath))
    {
        video_get_audio(video_mp4_fullpath,AudioPath);
    }
    //================================== 开始分段处理视频 =================================================
    int StartTime = 0;//起始时间(秒)
    int VideoDuration = video_get_duration(video_mp4_fullpath);
    bool isSplitComplete = false;
    bool isScaleComplete = false;
    /*
    ============================================
                  开始之前先读取进度
    ============================================
    */
    int OLD_SegmentDuration=-1;
    bool read_OLD_SegmentDuration =false;
    int LastVideoClipNo = -1;
#ifdef PLATFORM_LINUX
    QJsonObject segmentState = video_NextSegment(VideoConfiguration_fullPath, VideoDuration, SegmentDuration);
    if (segmentState.isEmpty()) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); return 0; }
    StartTime = segmentState.value("start_time").toInt();
    isSplitComplete = segmentState.value("split_complete").toBool();
    isScaleComplete = segmentState.value("scale_complete").toBool();
    OLD_SegmentDuration = segmentState.value("old_duration").toInt(-1);
    LastVideoClipNo = segmentState.value("last_clip").toInt(-1);
#else
    if(QFile::exists(VideoConfiguration_fullPath))
    {
        QSettings *configIniRead = new QSettings(VideoConfiguration_fullPath, QSettings::IniFormat);
        configIniRead->setIniCodec(QTextCodec::codecForName("UTF-8"));
        //=================== 加载进度 =========================
        StartTime = configIniRead->value("/Progress/StartTime").toInt();
        isSplitComplete = configIniRead->value("/Progress/isSplitComplete").toBool();
        isScaleComplete = configIniRead->value("/Progress/isScaleComplete").toBool();
        OLD_SegmentDuration = configIniRead->value("/Progress/OLDSegmentDuration").toInt();
        LastVideoClipNo = configIniRead->value("/Progress/LastVideoClipNo").toInt();
    }
#endif
    if(OLD_SegmentDuration>0)
    {
        read_OLD_SegmentDuration = true;
    }
    /*
    加载进度条
    */
    int SegmentDuration_tmp_progressbar = 0;
    if(read_OLD_SegmentDuration)
    {
        SegmentDuration_tmp_progressbar = OLD_SegmentDuration;
    }
    else
    {
        SegmentDuration_tmp_progressbar = SegmentDuration;
    }
    if(ui->checkBox_ShowInterPro->isChecked()&&VideoDuration>SegmentDuration_tmp_progressbar)
    {
        ReportCurrentFileStart(file_name+"."+file_ext,VideoDuration);
        if(StartTime>0)
        {
            ReportCurrentFileAddDuration(StartTime);
        }
    }
    /*
    ============================================
                    正式开始处理
    ============================================
    */
    int SegmentDuration_tmp=0;
#ifndef PLATFORM_LINUX
    int TimeLeft_tmp=0;
#endif
#ifdef PLATFORM_LINUX
    while(true)
#else
    while(VideoDuration>StartTime)
#endif
    {
        /*==========================
                计算视频片段时间
        ==========================*/
#ifdef PLATFORM_LINUX
        segmentState = video_NextSegment(VideoConfiguration_fullPath, VideoDuration, SegmentDuration);
        if (segmentState.isEmpty()) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); return 0; }
        if (segmentState.value("stage").toString() == "finished") break;
        StartTime = segmentState.value("start_time").toInt();
        SegmentDuration_tmp = segmentState.value("duration").toInt();
        isSplitComplete = segmentState.value("split_complete").toBool();
        isScaleComplete = segmentState.value("scale_complete").toBool();
        LastVideoClipNo = segmentState.value("last_clip").toInt(-1);
        read_OLD_SegmentDuration = false;
#else
        TimeLeft_tmp = VideoDuration-StartTime;
        if((TimeLeft_tmp)>=SegmentDuration)
        {
            SegmentDuration_tmp = SegmentDuration;
        }
        else
        {
            SegmentDuration_tmp = TimeLeft_tmp;
        }
        if(read_OLD_SegmentDuration)
        {
            SegmentDuration_tmp = OLD_SegmentDuration;
            read_OLD_SegmentDuration=false;
        }
#endif
        /*==========================
                 拆分视频片段
        ==========================*/
        if(isSplitComplete==false)
        {
            if(file_isDirExist(SplitFramesFolderPath))
            {
                file_DelDir(SplitFramesFolderPath);
                file_mkDir(SplitFramesFolderPath);
            }
            else
            {
                file_mkDir(SplitFramesFolderPath);
            }
            bool splitSucceeded = video_video2images_ProcessBySegment(video_mp4_fullpath,SplitFramesFolderPath,StartTime,SegmentDuration_tmp);
            if(waifu2x_STOP)
            {
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                return 0;//如果启用stop位,则直接return
            }
            if(!splitSucceeded)
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
        }
        /*==========================
               处理视频片段的帧
        ==========================*/
        if(isScaleComplete==false)
        {
            //============================== 扫描获取文件名 ===============================
            QStringList Frame_fileName_list;
            if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &Frame_fileName_list))
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
            if(isSplitComplete==false)
            {
                if(Frame_fileName_list.isEmpty())//检查是否成功拆分为帧
                {
                    emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to split video into pictures.]"));
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                    emit Send_progressbar_Add();
                    return 0;//如果启用stop位,则直接return
                }
            }
            /*
            记录进度
            帧拆分成功
            */
            emit Send_video_write_Progress_ProcessBySegment(VideoConfiguration_fullPath,StartTime,true,false,SegmentDuration_tmp,LastVideoClipNo);
            //============================== 放大 =======================================
            //===========建立存储放大后frame的文件夹===========
            if(isSplitComplete==false)
            {
                if(file_isDirExist(ScaledFramesFolderPath))
                {
                    file_DelDir(ScaledFramesFolderPath);
                    file_mkDir(ScaledFramesFolderPath);
                }
                else
                {
                    file_mkDir(ScaledFramesFolderPath);
                }
            }
            //==========开始放大==========================
            QStringList scaledFramesForProgress;
            if(!file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &scaledFramesForProgress))
            {
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to list frames.]"));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;
            }
            FileProgressWatch_isEnabled=true;
            QFuture<void> FileProgressWatch_QFuture = StartFileProgressWatch(ScaledFramesFolderPath, SourceFile_fullPath, Frame_fileName_list.size()+scaledFramesForProgress.size());
            if(ui->checkBox_ShowInterPro->isChecked()==false)
            {
                FileProgressWatch_isEnabled=false;
                FileProgressWatch_QFuture.cancel();
            }
            //=======获取显卡信息========
            int NumOfGPU = 1;
            if(ui->checkBox_SpecifyGPU_Anime4k->isChecked()==true)
            {
                NumOfGPU = Get_NumOfGPU_Anime4k();
            }
            //============创建显卡文件夹===========
            QStringList GPU_SplitFramesFolderPath_List;
            for(int i = 0; i < NumOfGPU; i++)
            {
                QString GPU_SplitFramesFolderPath = SplitFramesFolderPath+"/"+"GPU_"+QString::number(i);
                if(file_isDirExist(GPU_SplitFramesFolderPath)==false)
                {
                    file_DelDir(GPU_SplitFramesFolderPath);
                    file_mkDir(GPU_SplitFramesFolderPath);
                }
                else
                {
                    file_mkDir(GPU_SplitFramesFolderPath);
                }
                GPU_SplitFramesFolderPath_List.append(GPU_SplitFramesFolderPath);
            }
            int TotalFramesNum = Frame_fileName_list.size();
            int FramesNumForEachGPU = TotalFramesNum/NumOfGPU;
            if(FramesNumForEachGPU<1)FramesNumForEachGPU=1;
            int start_num=0;
            for(int x = 0; x < GPU_SplitFramesFolderPath_List.size(); x++)
            {
                if(x==GPU_SplitFramesFolderPath_List.size()-1)FramesNumForEachGPU=TotalFramesNum;
                QStringList file_waitformove = Frame_fileName_list.mid(start_num,FramesNumForEachGPU);
                for(int i = 0; i < file_waitformove.size(); i++)
                {
                    QString FileName = file_waitformove.at(i);
                    QFile::rename(SplitFramesFolderPath+"/"+FileName,GPU_SplitFramesFolderPath_List.at(x)+"/"+FileName);
                }
                start_num+=FramesNumForEachGPU;
            }
            //=========================
            bool Frame_failed = false;//放大失败标志
            QMap<QString,QString> Sub_Thread_info;
            Sub_Thread_info["ScaledFramesFolderPath"]=ScaledFramesFolderPath;
            if(CustRes_isEnabled == true)
            {
                Sub_Thread_info["ScaleRatio"] = QString("%1").arg(CustRes_CalNewScaleRatio(video_mp4_fullpath,CustRes_height,CustRes_width));
            }
            else
            {
                Sub_Thread_info["ScaleRatio"] = QString("%1").arg(ScaleRatio);
            }
            //=========================
            for(int i = 0; i < GPU_SplitFramesFolderPath_List.size(); i++)
            {
                Sub_Thread_info["SplitFramesFolderPath"]=GPU_SplitFramesFolderPath_List.at(i);
                mutex_SubThreadNumRunning.lock();
                Sub_video_ThreadNumRunning++;
                mutex_SubThreadNumRunning.unlock();
                QtConcurrent::run(this,&MainWindow::Anime4k_Video_scale,Sub_Thread_info,&Sub_video_ThreadNumRunning,&Frame_failed);
                while (Sub_video_ThreadNumRunning >= NumOfGPU)
                {
                    Delay_msec_sleep(500);
                }
                if(waifu2x_STOP)
                {
                    while (Sub_video_ThreadNumRunning > 0)
                    {
                        Delay_msec_sleep(500);
                    }
                    FileProgressWatch_isEnabled=false;
                    FileProgressWatch_QFuture.cancel();
                    Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                    return 0;//如果启用stop位,则直接return
                }
                if(Frame_failed)
                {
                    while (Sub_video_ThreadNumRunning > 0) Delay_msec_sleep(500);
                    FileProgressWatch_isEnabled=false;
                    FileProgressWatch_QFuture.cancel();
                    ReportCurrentFileStop();
                    Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
                    emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Failed to scale frames.]"));
                    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                    emit Send_progressbar_Add();
                    return 0;//如果启用stop位,则直接return
                }
            }
            while (Sub_video_ThreadNumRunning!=0)
            {
                Delay_msec_sleep(500);
            }
            FileProgressWatch_isEnabled=false;
            FileProgressWatch_QFuture.cancel();
            //================ 扫描放大后的帧文件数量,判断是否放大成功 =======================
            QStringList Frame_fileName_list_scaled;
            if(Frame_failed || !file_getFileNames_in_Folder_nofilter(ScaledFramesFolderPath, &Frame_fileName_list_scaled) || Frame_fileName_list_scaled.size()<Frame_fileName_list.size())
            {
                Restore_SplitFramesFolderPath(SplitFramesFolderPath,GPU_SplitFramesFolderPath_List);
                emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to scale all frames.]"));
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
                emit Send_progressbar_Add();
                return 0;//如果启用stop位,则直接return
            }
            /*
            记录进度
            帧处理成功
            */
            emit Send_video_write_Progress_ProcessBySegment(VideoConfiguration_fullPath,StartTime,true,true,SegmentDuration_tmp,LastVideoClipNo);
        }
        /*==========================
            组装视频片段(由帧到视频)
        ==========================*/
        if(!file_isDirExist(VideoClipsFolderPath))
        {
            file_mkDir(VideoClipsFolderPath);
        }
        int VideoClipNo = LastVideoClipNo+1;
        QString video_mp4_scaled_clip_fullpath = VideoClipsFolderPath+"/"+QString::number(VideoClipNo,10)+".mp4";
        const int assemblyResult = video_images2video(video_mp4_fullpath,video_mp4_scaled_clip_fullpath,ScaledFramesFolderPath,"",CustRes_isEnabled,CustRes_height,CustRes_width,false);
        if(assemblyResult < 0 || !QFile::exists(video_mp4_scaled_clip_fullpath))//检查是否成功成功生成视频
        {
            if(waifu2x_STOP)
            {
                emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
                return 0;//如果启用stop位,则直接return
            }
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble pictures into videos.]"));
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;//如果启用stop位,则直接return
        }
        /*==========================
        处理完当前片段,时间后移,记录起始时间
        ==========================*/
        if(ui->checkBox_ShowInterPro->isChecked())
        {
            ReportCurrentFileAddDuration(SegmentDuration_tmp);
        }
#ifdef PLATFORM_LINUX
        StartTime = video_AdvanceSegment(VideoConfiguration_fullPath, StartTime, SegmentDuration_tmp, VideoClipNo);
        if (StartTime < 0) { emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed"); return 0; }
#else
        StartTime+=SegmentDuration_tmp;
#endif
        isSplitComplete = false;
        isScaleComplete = false;
        LastVideoClipNo=VideoClipNo;
#ifndef PLATFORM_LINUX
        emit Send_video_write_Progress_ProcessBySegment(VideoConfiguration_fullPath,StartTime,false,false,-1,VideoClipNo);
#endif
    }
    ReportCurrentFileStop();
    //======================================================
    //                    组装(片段到成片)
    //======================================================
    //确定是否插入降噪值
    int denoiseLevel = ui->spinBox_DenoiseLevel_video->value();
    //生成最终视频名称
    QString video_mp4_scaled_fullpath = "";
    const QString dimensions = CustRes_isEnabled
        ? QString::number(CustRes_width) + "x" + QString::number(CustRes_height)
        : QString::number(ScaleRatio) + "x";
    if (!processingVideoOutput(backendClient, SourceFile_fullPath, dimensions,
                               denoiseLevel == -1 ? QJsonValue() : QJsonValue(denoiseLevel),
                               &video_mp4_scaled_fullpath)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan video file names."));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;
    }
    if(!video_AssembleVideoClips(VideoClipsFolderPath,VideoClipsFolderName,video_mp4_scaled_fullpath,AudioPath)
       || QFile::exists(video_mp4_scaled_fullpath)==false)//检查是否成功生成视频
    {
        if(waifu2x_STOP)
        {
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
            return 0;//如果启用stop位,则直接return
        }
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [Unable to assemble video clips.]"));
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        return 0;//如果启用stop位,则直接return
    }
    //============================== 删除缓存文件 ====================================================
    if(ui->checkBox_KeepVideoCache->isChecked()==false)
    {
        QFile::remove(VideoConfiguration_fullPath);
        file_DelDir(SplitFramesFolderPath);
        if (!clipReservation.isEmptyReserved(VideoClipsFolderPath)) file_DelDir(VideoClipsFolderPath);
        QFile::remove(AudioPath);
        if(SourceFile_fullPath!=video_mp4_fullpath)QFile::remove(video_mp4_fullpath);
    }
    else
    {
        DelOriginal=false;
    }
    //============================= 删除原文件 &  & 更新table status ============================
    if(DelOriginal)
    {
        const auto replacement = ReplaceOriginalFile(SourceFile_fullPath,video_mp4_scaled_fullpath);
        if (replacement == ReplacementResult::Failed) {
            emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
            emit Send_progressbar_Add();
            return 0;
        }
        bool originalDeleted = replacement == ReplacementResult::Replaced;
        if (replacement == ReplacementResult::NotRequested)
        {
            if(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked())
            {
                originalDeleted = file_TrashOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
            else
            {
                originalDeleted = file_RemoveOriginal(SourceFile_fullPath, video_mp4_scaled_fullpath);
            }
        }
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, originalDeleted ? "Finished, original file deleted" : "Failed");
    }
    else
    {
        emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Finished");
    }
    //========== 移动到输出路径 =========
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        MoveFileToOutputPath(video_mp4_scaled_fullpath,SourceFile_fullPath);
    }
    //============================ 更新进度条 =================================
    emit Send_progressbar_Add();
    //===========================  ==============================
    return 0;
}
/*
Anime4k视频放大子线程
放大,修改大小
*/
int MainWindow::Anime4k_Video_scale(QMap<QString,QString> Sub_Thread_info,int *Sub_video_ThreadNumRunning,bool *Frame_failed)
{
    bool AllFinished=true;
    QString SplitFramesFolderPath = Sub_Thread_info["SplitFramesFolderPath"];
    QString ScaledFramesFolderPath = Sub_Thread_info["ScaledFramesFolderPath"];
    //===========
    QStringList OutPutFilesFullPathList;
    do
    {
        QStringList InputFilesNameList;
        if(!file_getFileNames_in_Folder_nofilter(SplitFramesFolderPath, &InputFilesNameList))
        {
            mutex_SubThreadNumRunning.lock();
            *Frame_failed = true;
            *Sub_video_ThreadNumRunning = *Sub_video_ThreadNumRunning-1;
            mutex_SubThreadNumRunning.unlock();
            return 0;
        }
        for(int i=0; i<InputFilesNameList.size(); i++)
        {
            OutPutFilesFullPathList.append(ScaledFramesFolderPath+"/"+InputFilesNameList.at(i));
        }
    }
    while(false);
    int OutPutFilesFullPathList_size = OutPutFilesFullPathList.size();
    //=======
    QString CMD = "\"" + Anime4k_ProgramPath + "\" -i \"" + SplitFramesFolderPath + "\" -o \"" + ScaledFramesFolderPath + "\" -z " + QString::number(Sub_Thread_info["ScaleRatio"].toInt(), 10) + HDNDenoiseLevel_video + Anime4k_ReadSettings(false);
    QProcess *Anime4k = new QProcess();
    //=======
    for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
    {
        StartProcessCommand(Anime4k, CMD);
        while(!Anime4k->waitForStarted(100)&&!QProcess_stop) {}
        while(!Anime4k->waitForFinished(500)&&!QProcess_stop)
        {
            if(waifu2x_STOP)
            {
                QStringList FinfishedFileList = WaitForEngineIO(OutPutFilesFullPathList);
                Anime4k->close();
                //============
                QString file_fullpath_tmp="";
                QString file_name="";
                QString file_ext="";
                for(int i=0; i<OutPutFilesFullPathList_size; i++)
                {
                    file_fullpath_tmp = OutPutFilesFullPathList.at(i);
                    if(FinfishedFileList.contains(file_fullpath_tmp))
                    {
                        QFileInfo fileinfo(file_fullpath_tmp);
                        file_name = file_getBaseName(file_fullpath_tmp);
                        file_ext = fileinfo.suffix();
                        QFile::remove(SplitFramesFolderPath + "/" + file_name + "." + file_ext);
                    }
                    else
                    {
                        QFile::remove(file_fullpath_tmp);
                    }
                }
                //=============
                mutex_SubThreadNumRunning.lock();
                *Sub_video_ThreadNumRunning=*Sub_video_ThreadNumRunning-1;
                mutex_SubThreadNumRunning.unlock();
                return 0;
            }
        }
        AllFinished = true;
        for(int i=0; i<OutPutFilesFullPathList_size; i++)
        {
            if(QFile::exists(OutPutFilesFullPathList.at(i))==false)
            {
                if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                Delay_sec_sleep(5);
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                AllFinished=false;
                break;
            }
        }
        if(AllFinished== true)break;
    }
    //=========
    AllFinished = true;
    for(int i=0; i<OutPutFilesFullPathList_size; i++)
    {
        if(QFile::exists(OutPutFilesFullPathList.at(i))==false)
        {
            AllFinished=false;
            break;
        }
    }
    if(AllFinished == true)
    {
        file_DelDir(SplitFramesFolderPath);
    }
    else
    {
        *Frame_failed=true;
    }
    //========
    mutex_SubThreadNumRunning.lock();
    *Sub_video_ThreadNumRunning=*Sub_video_ThreadNumRunning-1;
    mutex_SubThreadNumRunning.unlock();
    //========
    return 0;
}
/*
预读取引擎配置
*/
QString MainWindow::Anime4k_PreLoad_Settings()
{
    QString Anime4k_Settings_str = " ";
    //快速模式
    if(ui->checkBox_FastMode_Anime4K->isChecked())
    {
        Anime4k_Settings_str.append("-f ");
    }
    //GPU加速
    if(ui->checkBox_GPUMode_Anime4K->isChecked())
    {
        Anime4k_Settings_str.append("-q ");
        //加载GPGPU模式
        QString GPGPU_Model = ui->comboBox_GPGPUModel_A4k->currentText().toLower().trimmed();
        Anime4k_Settings_str.append("-M "+GPGPU_Model+" ");
        //加载OpenCL选项
        if(GPGPU_Model=="opencl")
        {
            if(ui->checkBox_OpenCLParallelIO_A4k->isChecked())Anime4k_Settings_str.append("-P ");
            Anime4k_Settings_str.append("-Q "+QString::number(ui->spinBox_OpenCLCommandQueues_A4k->value(),10)+" ");
        }
    }
    //ACNet
    if(ui->checkBox_ACNet_Anime4K->isChecked())
    {
        Anime4k_Settings_str.append("-w ");//启用acnet
        if(ui->checkBox_HDNMode_Anime4k->isChecked())
        {
            Anime4k_Settings_str.append("-H ");//启用HDN
        }
        return Anime4k_Settings_str;
    }
    //============= 非ACNET选项 ===========
    //Passes
    Anime4k_Settings_str.append("-p "+QString::number(ui->spinBox_Passes_Anime4K->value(),10)+" ");
    //Push color count
    Anime4k_Settings_str.append("-n "+QString::number(ui->spinBox_PushColorCount_Anime4K->value(),10)+" ");
    //Push color strength
    Anime4k_Settings_str.append("-c "+QString::number(ui->doubleSpinBox_PushColorStrength_Anime4K->value(),'f',2)+" ");
    //Push gradient strength
    Anime4k_Settings_str.append("-g "+QString::number(ui->doubleSpinBox_PushGradientStrength_Anime4K->value(),'f',2)+" ");
    //Pre-processing
    if(ui->checkBox_EnablePreProcessing_Anime4k->isChecked())
    {
        Anime4k_Settings_str.append("-b ");
        uint8_t PreProcessingFilters = 0;
        //读取滤镜选择情况
        if (ui->checkBox_MedianBlur_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=1;
        }
        if (ui->checkBox_MeanBlur_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=2;
        }
        if (ui->checkBox_CASSharping_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=4;
        }
        if (ui->checkBox_GaussianBlurWeak_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=8;
        }
        if (ui->checkBox_GaussianBlur_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=16;
        }
        if (ui->checkBox_BilateralFilter_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=32;
        }
        if (ui->checkBox_BilateralFilterFaster_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=64;
        }
        //生成添加滤镜指令
        if(PreProcessingFilters!=0)
        {
            Anime4k_Settings_str.append("-r "+QString::number(PreProcessingFilters,10)+" ");
        }
        else
        {
            Anime4k_Settings_str.append("-r 4 ");
        }
    }
    //Post-processing
    if(ui->checkBox_EnablePostProcessing_Anime4k->isChecked())
    {
        Anime4k_Settings_str.append("-a ");
        uint8_t PostProcessingFilters = 0;
        //读取滤镜选择情况
        if (ui->checkBox_MedianBlur_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=1;
        }
        if (ui->checkBox_MeanBlur_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=2;
        }
        if (ui->checkBox_CASSharping_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=4;
        }
        if (ui->checkBox_GaussianBlurWeak_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=8;
        }
        if (ui->checkBox_GaussianBlur_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=16;
        }
        if (ui->checkBox_BilateralFilter_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=32;
        }
        if (ui->checkBox_BilateralFilterFaster_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=64;
        }
        //生成添加滤镜指令
        if(PostProcessingFilters!=0)
        {
            Anime4k_Settings_str.append("-e "+QString::number(PostProcessingFilters,10)+" ");
        }
        else
        {
            Anime4k_Settings_str.append("-e 4 ");
        }
    }
    return Anime4k_Settings_str;
}
/*
Anime4k
读取配置生成配置string
*/
QString MainWindow::Anime4k_ReadSettings(bool PreserveAlphaChannel)
{
    QString Anime4k_Settings_str = "";
    //=================================
    Anime4k_Settings_str.append(Anime4k_PreLoad_Settings_Str);
    //保留透明通道
    if(PreserveAlphaChannel)
    {
        Anime4k_Settings_str.append("-A ");//保留透明通道
    }
    //GPU加速
    if(ui->checkBox_GPUMode_Anime4K->isChecked())
    {
        //指定GPU
        if(ui->checkBox_SpecifyGPU_Anime4k->isChecked())
        {
            Anime4k_Settings_str.append(Anime4k_GetGPUInfo()+" ");
        }
    }
    //=================================
    return Anime4k_Settings_str;
}

QString MainWindow::Anime4k_GetGPUInfo()
{
    GetGPUInfo_QMutex_Anime4k.lock();
    //====
    QStringList GPU_List = ui->lineEdit_GPUs_Anime4k->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    //====
    int MAX_GPU_ID_Anime4k = GPU_List.size()-1;
    if(GPU_ID_Anime4k_GetGPUInfo>MAX_GPU_ID_Anime4k)
    {
        GPU_ID_Anime4k_GetGPUInfo=0;
    }
    //======
    QString GPUInfo="";
    QStringList PID_DID = GPU_List.at(GPU_ID_Anime4k_GetGPUInfo).split(",");
    PID_DID.removeAll("");
    if(PID_DID.size()==2)
    {
        GPUInfo = "-h "+PID_DID.at(0).trimmed()+" -d "+PID_DID.at(1).trimmed();
    }
    else
    {
        GPUInfo = "-h 0 -d 0";
    }
    //======
    GPU_ID_Anime4k_GetGPUInfo++;
    if(GPU_ID_Anime4k_GetGPUInfo>MAX_GPU_ID_Anime4k)
    {
        GPU_ID_Anime4k_GetGPUInfo=0;
    }
    //======
    GetGPUInfo_QMutex_Anime4k.unlock();
    return GPUInfo;
}
/*
列出可用的GPUs
*/
void MainWindow::on_pushButton_ListGPUs_Anime4k_clicked()
{
    QtConcurrent::run(this, &MainWindow::ListGPUs_Anime4k);
}

void MainWindow::ListGPUs_Anime4k()
{
    QString cmd = "\"" + Anime4k_ProgramPath + "\" -l";
    ExecuteCMD_batFile(cmd.replace("%","%%")+"\n title = GPU List for Anime4K @ Waifu2x-Extension-GUI\n pause",false);
}

void MainWindow::on_lineEdit_GPUs_Anime4k_editingFinished()
{
    QString Format_str="0123456789:,";
    QString GPUs_str = ui->lineEdit_GPUs_Anime4k->text().trimmed().replace("：",":").replace("，",",").remove(" ").remove("　");
    for (int i=0; i<GPUs_str.length(); i++)
    {
        if(Format_str.contains(GPUs_str.at(i))==false)
        {
            GPUs_str.remove(GPUs_str.at(i));
        }
    }
    ui->lineEdit_GPUs_Anime4k->setText(GPUs_str);
}

void MainWindow::on_pushButton_VerifyGPUsConfig_Anime4k_clicked()
{
    on_lineEdit_GPUs_Anime4k_editingFinished();
    QStringList GPU_List = ui->lineEdit_GPUs_Anime4k->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    //======
    QString VerRes = "";
    //======
    for (int i=0; i<GPU_List.size(); i++)
    {
        QStringList PID_DID = GPU_List.at(i).split(",");
        PID_DID.removeAll("");
        if(PID_DID.size()==2)
        {
            VerRes.append("GPU ["+QString::number(i,10)+tr("]: Platform ID:[")+PID_DID.at(0).trimmed()+"]"+tr(" Device ID:[")+PID_DID.at(1).trimmed()+"]\n\n");
        }
        else
        {
            VerRes.append("Error:["+GPU_List.at(i)+"]\n\n");
        }
    }
    //=====
    if(VerRes=="")
    {
        VerRes=tr("Current configuration is wrong or empty.");
    }
    //======
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("GPUs List according to your configuration"));
    MSG->setText(VerRes);
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
    //======
    emit Send_TextBrowser_NewMessage(tr("\nAnime4k GPUs List(user configuration):\n")+VerRes.trimmed());
}

/*
删除强制重试时生成的垃圾缓存文件
*/
void MainWindow::DelTrash_ForceRetry_Anime4k(QString OutPut_Path)
{
    if(isForceRetryClicked)//判断是否触发强制重试,若触发,直接删除垃圾缓存
    {
        QFile::remove(OutPut_Path);
        isForceRetryClicked_QMutex.lock();
        isForceRetryClicked=false;
        isForceRetryClicked_QMutex.unlock();
    }
    return;
}
//阻断其他线程重置是否强制重试的标记,并检测anime4k是否正在运行
void MainWindow::isForceRetryClicked_SetTrue_Block_Anime4k()
{
    isForceRetryClicked_QMutex.lock();
    isForceRetryClicked=true;
    Delay_sec_sleep(5);
    QProcess Get_tasklist;
    do
    {
        StartProcessCommand(Get_tasklist, "tasklist /fo csv");
        while(!Get_tasklist.waitForStarted(100)) {}
        while(!Get_tasklist.waitForFinished(100)) {}
        if(Get_tasklist.readAllStandardOutput().contains("Anime4K_waifu2xEX.exe")==false)
        {
            break;
        }
        Delay_sec_sleep(1);
    }
    while(true);
    isForceRetryClicked_QMutex.unlock();
    emit Send_SetEnable_pushButton_ForceRetry_self();
}

void MainWindow::DenoiseLevelSpinboxSetting_Anime4k()
{
    if(ui->checkBox_ACNet_Anime4K->isChecked()&&ui->checkBox_HDNMode_Anime4k->isChecked())
    {
        if(ui->comboBox_Engine_Image->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_image->setRange(1,3);
            ui->spinBox_DenoiseLevel_image->setValue(1);
            ui->spinBox_DenoiseLevel_image->setEnabled(1);
            ui->spinBox_DenoiseLevel_image->setToolTip(tr("Range:1~3"));
            ui->label_ImageDenoiseLevel->setToolTip(tr("Range:1~3"));
        }
        if(ui->comboBox_Engine_GIF->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_gif->setRange(1,3);
            ui->spinBox_DenoiseLevel_gif->setValue(1);
            ui->spinBox_DenoiseLevel_gif->setEnabled(1);
            ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Range:1~3"));
            ui->label_GIFDenoiseLevel->setToolTip(tr("Range:1~3"));
        }
        if(ui->comboBox_Engine_Video->currentIndex()==2)
        {
            ui->spinBox_DenoiseLevel_video->setRange(1,3);
            ui->spinBox_DenoiseLevel_video->setValue(1);
            ui->spinBox_DenoiseLevel_video->setEnabled(1);
            ui->spinBox_DenoiseLevel_video->setToolTip(tr("Range:1~3"));
            ui->label_VideoDenoiseLevel->setToolTip(tr("Range:1~3"));
        }
    }
    else
    {
        if(ui->comboBox_Engine_Image->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_image->setRange(-1,0);
            ui->spinBox_DenoiseLevel_image->setValue(-1);
            ui->spinBox_DenoiseLevel_image->setEnabled(0);
            ui->spinBox_DenoiseLevel_image->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
            ui->label_ImageDenoiseLevel->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
        }
        if(ui->comboBox_Engine_GIF->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_gif->setRange(-1,0);
            ui->spinBox_DenoiseLevel_gif->setValue(-1);
            ui->spinBox_DenoiseLevel_gif->setEnabled(0);
            ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
            ui->label_GIFDenoiseLevel->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
        }
        if(ui->comboBox_Engine_Video->currentIndex()==2)
        {
            ui->spinBox_DenoiseLevel_video->setRange(-1,0);
            ui->spinBox_DenoiseLevel_video->setValue(-1);
            ui->spinBox_DenoiseLevel_video->setEnabled(0);
            ui->spinBox_DenoiseLevel_video->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
            ui->label_VideoDenoiseLevel->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
        }
    }
}
/*
获取可用显卡数量
*/
int MainWindow::Get_NumOfGPU_Anime4k()
{
    QStringList GPU_List = ui->lineEdit_GPUs_Anime4k->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    int GPUNum = 0;
    QStringList PID_DID;
    for (int i=0; i<GPU_List.size(); i++)
    {
        PID_DID = GPU_List.at(i).split(",");
        PID_DID.removeAll("");
        if(PID_DID.size()==2)
        {
            GPUNum++;
        }
    }
    if(GPUNum<1)GPUNum=1;
    return GPUNum;
}
/*
放大 APNG
*/
bool MainWindow::APNG_Anime4k(QString splitFramesFolder,QString scaledFramesFolder,QString sourceFileFullPath,QStringList framesFileName_qStrList,QString resultFileFullPath)
{
    CurrentFileProgressScope progressScope(this);
    const auto resolution = CustRes_lookup(sourceFileFullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        return false;
    }
    //生成文件夹
    file_DelDir(scaledFramesFolder);
    file_mkDir(scaledFramesFolder);
    //============================================================
    //启动进度条
    ReportCurrentFileStart(file_getBaseName(sourceFileFullPath)+"."+sourceFileFullPath.split(".").last(),framesFileName_qStrList.size());
    FileProgressWatch_isEnabled=true;
    QFuture<void> FileProgressWatch_QFuture = StartFileProgressWatch(scaledFramesFolder);
    if(ui->checkBox_ShowInterPro->isChecked()==false)
    {
        FileProgressWatch_isEnabled=false;
        FileProgressWatch_QFuture.cancel();
        ReportCurrentFileStop();
    }
    //=======获取显卡信息========
    int NumOfGPU = 1;
    if(ui->checkBox_SpecifyGPU_Anime4k->isChecked()==true)
    {
        NumOfGPU = Get_NumOfGPU_Anime4k();
    }
    //============创建显卡文件夹===========
    QStringList GPU_splitFramesFolder_List;
    for(int i = 0; i < NumOfGPU; i++)
    {
        QString GPU_splitFramesFolder = splitFramesFolder+"/"+"GPU_"+QString::number(i);
        if(file_isDirExist(GPU_splitFramesFolder))
        {
            file_DelDir(GPU_splitFramesFolder);
            file_mkDir(GPU_splitFramesFolder);
        }
        else
        {
            file_mkDir(GPU_splitFramesFolder);
        }
        GPU_splitFramesFolder_List.append(GPU_splitFramesFolder);
    }
    int TotalFramesNum = framesFileName_qStrList.size();
    int FramesNumForEachGPU = TotalFramesNum/NumOfGPU;
    if(FramesNumForEachGPU<1)FramesNumForEachGPU=1;
    int start_num=0;
    for(int x = 0; x < GPU_splitFramesFolder_List.size(); x++)
    {
        if(x==GPU_splitFramesFolder_List.size()-1)FramesNumForEachGPU=TotalFramesNum;
        QStringList file_waitformove = framesFileName_qStrList.mid(start_num,FramesNumForEachGPU);
        for(int i = 0; i < file_waitformove.size(); i++)
        {
            QString FileName = file_waitformove.at(i);
            QFile::rename(splitFramesFolder+"/"+FileName,GPU_splitFramesFolder_List.at(x)+"/"+FileName);
        }
        start_num+=FramesNumForEachGPU;
    }
    //===
    QMap<QString,QString> Sub_Thread_info;
    Sub_Thread_info["scaledFramesFolder"]=scaledFramesFolder;
    if (resolution.status == ResolutionLookup::Status::Found)
    {
        const auto &Res_map = resolution.record;
        Sub_Thread_info["ScaleRatio"] = QString("%1").arg(CustRes_CalNewScaleRatio(sourceFileFullPath,Res_map["height"].toInt(),Res_map["width"].toInt()));
    }
    else
    {
        Sub_Thread_info["ScaleRatio"] = QString("%1").arg(qRound(ui->doubleSpinBox_ScaleRatio_gif->value()));
    }
    //=========================
    bool Frame_failed = false;//放大失败标志
    int Sub_gif_ThreadNumRunning=0;//正在运行的线程数量
    //=========================
    for(int i = 0; i < GPU_splitFramesFolder_List.size(); i++)
    {
        Sub_Thread_info["splitFramesFolder"]=GPU_splitFramesFolder_List.at(i);
        mutex_SubThreadNumRunning.lock();
        Sub_gif_ThreadNumRunning++;
        mutex_SubThreadNumRunning.unlock();
        QtConcurrent::run(this,&MainWindow::Anime4k_APNG_scale,Sub_Thread_info,&Sub_gif_ThreadNumRunning,&Frame_failed);
        while (Sub_gif_ThreadNumRunning >= NumOfGPU)
        {
            Delay_msec_sleep(500);
        }
        if(waifu2x_STOP)
        {
            while (Sub_gif_ThreadNumRunning > 0)
            {
                Delay_msec_sleep(500);
            }
            FileProgressWatch_isEnabled=false;
            FileProgressWatch_QFuture.cancel();
            return false;
        }
        if(Frame_failed)
        {
            while (Sub_gif_ThreadNumRunning > 0) Delay_msec_sleep(500);
            FileProgressWatch_isEnabled=false;
            FileProgressWatch_QFuture.cancel();
            ReportCurrentFileStop();
            Restore_SplitFramesFolderPath(splitFramesFolder,GPU_splitFramesFolder_List);
            emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Failed to scale frames.]"));
            return false;
        }
    }
    while (Sub_gif_ThreadNumRunning!=0)
    {
        Delay_msec_sleep(500);
    }
    FileProgressWatch_isEnabled=false;
    FileProgressWatch_QFuture.cancel();
    ReportCurrentFileStop();
    //======================= 检查是否成功放大所有帧 ===========================
    QStringList framesFileName_qStrList_scaled;
    if(Frame_failed || !file_getFileNames_in_Folder_nofilter(scaledFramesFolder, &framesFileName_qStrList_scaled) || framesFileName_qStrList.size()!=framesFileName_qStrList_scaled.size())
    {
        Restore_SplitFramesFolderPath(splitFramesFolder,GPU_splitFramesFolder_List);
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+sourceFileFullPath+tr("]. Error: [Failed to scale frames.]"));
        return false;
    }
    //============================================================
    //组装apng
    return APNG_Frames2APNG(sourceFileFullPath, scaledFramesFolder, resultFileFullPath, false);
}
/*
Anime4k APNG 放大子线程
*/
int MainWindow::Anime4k_APNG_scale(QMap<QString,QString> Sub_Thread_info,int *Sub_gif_ThreadNumRunning,bool *Frame_failed)
{
    bool AllFinished=true;
    QString splitFramesFolder = Sub_Thread_info["splitFramesFolder"];
    QString scaledFramesFolder = Sub_Thread_info["scaledFramesFolder"];
    //==================
    // 生成输出文件列表
    //==================
    QStringList OutPutFilesFullPathList;
    do
    {
        QStringList InputFilesNameList;
        if(!file_getFileNames_in_Folder_nofilter(splitFramesFolder, &InputFilesNameList))
        {
            mutex_SubThreadNumRunning.lock();
            *Frame_failed = true;
            *Sub_gif_ThreadNumRunning = *Sub_gif_ThreadNumRunning-1;
            mutex_SubThreadNumRunning.unlock();
            return 0;
        }
        for(int i=0; i<InputFilesNameList.size(); i++)
        {
            OutPutFilesFullPathList.append(scaledFramesFolder+"/"+InputFilesNameList.at(i));
        }
    }
    while(false);
    int OutPutFilesFullPathList_size = OutPutFilesFullPathList.size();
    //=======
    QString CMD = "\"" + Anime4k_ProgramPath + "\" -i \"" + splitFramesFolder + "\" -o \"" + scaledFramesFolder + "\" -z " + QString::number(Sub_Thread_info["ScaleRatio"].toInt(), 10) + HDNDenoiseLevel_gif + Anime4k_ReadSettings(true);
    QProcess *Anime4k = new QProcess();
    //=======
    for(int retry=0; retry<(ui->spinBox_retry->value()+ForceRetryCount); retry++)
    {
        StartProcessCommand(Anime4k, CMD);
        while(!Anime4k->waitForStarted(100)&&!QProcess_stop) {}
        while(!Anime4k->waitForFinished(500)&&!QProcess_stop)
        {
            if(waifu2x_STOP)
            {
                Anime4k->close();
                mutex_SubThreadNumRunning.lock();
                *Sub_gif_ThreadNumRunning=*Sub_gif_ThreadNumRunning-1;
                mutex_SubThreadNumRunning.unlock();
                return 0;
            }
        }
        AllFinished = true;
        for(int i=0; i<OutPutFilesFullPathList_size; i++)
        {
            if(QFile::exists(OutPutFilesFullPathList.at(i))==false)
            {
                if(retry==ui->spinBox_retry->value()+(ForceRetryCount-1))break;
                Delay_sec_sleep(5);
                emit Send_TextBrowser_NewMessage(tr("Automatic retry, please wait."));
                AllFinished=false;
                break;
            }
        }
        if(AllFinished == true)break;
    }
    //=========
    AllFinished = true;
    for(int i=0; i<OutPutFilesFullPathList_size; i++)
    {
        if(QFile::exists(OutPutFilesFullPathList.at(i))==false)
        {
            AllFinished=false;
            break;
        }
    }
    if(!AllFinished) *Frame_failed=true;
    //========
    mutex_SubThreadNumRunning.lock();
    *Sub_gif_ThreadNumRunning=*Sub_gif_ThreadNumRunning-1;
    mutex_SubThreadNumRunning.unlock();
    //========
    return 0;
}
