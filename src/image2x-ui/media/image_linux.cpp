#include "mainwindow.h"
#include "ui_mainwindow.h"
#if defined(PLATFORM_LINUX) || defined(PLATFORM_WINDOWS)
#include "image_request.h"

#ifdef PLATFORM_LINUX
QString MainWindow::Image_AspectMode() const
{
    return CustRes_AspectRatioMode == Qt::IgnoreAspectRatio ? QStringLiteral("ignore")
        : CustRes_AspectRatioMode == Qt::KeepAspectRatio ? QStringLiteral("fit") : QStringLiteral("expand");
}

void MainWindow::FinishStillImageOutcome(int rowNum, const QString &original, const QString &output)
{
    QJsonObject response;
    {
        // The same lock serializes output naming with other Qt workers until
        // the durable Rust operation confirms its outcome.
        QMutexLocker locker(&MoveFile_QMutex);
        response = backendClient->runDestructiveBlocking({
            {"type", "file_movement"}, {"action", "finish_image"},
            {"original", original}, {"output", output},
            {"delete_original", ui->checkBox_DelOriginal->isChecked()},
            {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
            {"trash_original", QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
            {"trash_replaced", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
            {"output_directory", ui->checkBox_OutPath_isEnabled->isChecked()
                 ? QJsonValue(OutPutFolder_main) : QJsonValue(QJsonValue::Null)},
            {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
            {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()},
            {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}
        }, 3600000);
    }
    const QJsonObject data = response.value("data").toObject();
    const QString status = data.value("status").toString();
    if (!response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("file_movement")
        || (status != QStringLiteral("Finished") && status != QStringLiteral("Finished, original file deleted"))
        || data.value("output_path").toString().isEmpty()) {
        const QString diagnostic = data.value("message").toString();
        emit Send_TextBrowser_NewMessage(tr("Unable to complete the processed image: ")
            + (diagnostic.isEmpty() ? tr("The operation outcome could not be confirmed.") : diagnostic));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
    } else {
        const QString warning = data.value("warning").toString();
        if (!warning.isEmpty()) emit Send_TextBrowser_NewMessage(warning);
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, status);
    }
    emit Send_progressbar_Add();
    QMutexLocker locker(&mutex_ThreadNumRunning);
    --ThreadNumRunning;
}

bool MainWindow::ImagesResize_Folder_MultiThread(int New_width,int New_height,QString ImagesFolderPath)
{
    const QJsonObject result = ImageRequest::run(backendClient, {{"action", "resize_folder"}, {"directory", ImagesFolderPath}, {"width", New_width}, {"height", New_height}, {"aspect", Image_AspectMode()}}, [this] { return waifu2x_STOP || QProcess_stop; });
    if (!result.value("ok").toBool()) emit Send_TextBrowser_NewMessage(tr("Unable to resize image frames: ") + ImagesFolderPath);
    return result.value("ok").toBool() && !waifu2x_STOP && !QProcess_stop;
}
#endif

std::optional<QMap<QString,int>> MainWindow::Image_Gif_Read_Resolution(QString SourceFileFullPath)
{
    const QJsonObject response = ImageRequest::inspect(backendClient, SourceFileFullPath);
    const QJsonObject data = response.value("data").toObject();
    const int width = data.value("width").toInt();
    const int height = data.value("height").toInt();
    if (!response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("image_media_result")
        || width <= 0 || height <= 0) {
        emit Send_TextBrowser_NewMessage(tr("ERROR! Unable to read the resolution of the image. [") + SourceFileFullPath + "]");
        return std::nullopt;
    }
    return QMap<QString,int>{{"width", width}, {"height", height}};
}

#ifdef PLATFORM_LINUX
QString MainWindow::SaveImageAs_FormatAndQuality(QString OriginalSourceImage_fullPath,QString ScaledImage_fullPath,bool isDenoiseLevelEnabled,int DenoiseLevel)
{
    QString format = ui->comboBox_ImageSaveFormat->currentText();
    bool alphaKnown = true;
    if ((format == "jpg" || format == "tga")
        && ui->checkBox_AutoDetectAlphaChannel->isChecked()) {
        const QImage original(OriginalSourceImage_fullPath);
        alphaKnown = !original.isNull();
        if (original.hasAlphaChannel()) format = "png";
    }
    if (alphaKnown && format == QFileInfo(ScaledImage_fullPath).suffix()
        && ui->spinBox_ImageQualityLevel->value() == 100)
        return ScaledImage_fullPath;
    const auto resolution = CustRes_lookup(OriginalSourceImage_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        return {};
    }
    const QString scale = resolution.status == ResolutionLookup::Status::Found
        ? resolution.record.value("width") + "x" + resolution.record.value("height")
        : QString("%1x").arg(ui->doubleSpinBox_ScaleRatio_image->value());
    QJsonObject request{{"action", "save"}, {"original_path", OriginalSourceImage_fullPath}, {"input_path", ScaledImage_fullPath},
                        {"format", ui->comboBox_ImageSaveFormat->currentText()}, {"quality", ui->spinBox_ImageQualityLevel->value()},
                        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()}, {"scale_label", scale}};
    if (isDenoiseLevelEnabled) request.insert("denoise", DenoiseLevel);
    const QJsonObject response = ImageRequest::run(backendClient, request, [this] { return waifu2x_STOP || QProcess_stop; });
    if (!response.value("ok").toBool()) {
        emit Send_TextBrowser_NewMessage(tr("Error: Can't convert [") + ScaledImage_fullPath + "].");
        return {};
    }
    return response.value("data").toObject().value("output_path").toString();
}

QString MainWindow::Imgae_PreProcess(QString ImagePath,bool ReProcess_AlphaChannel)
{
    const QJsonObject response = ImageRequest::run(backendClient, {{"action", "preprocess"}, {"input_path", ImagePath},
        {"alpha", ReProcess_AlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"enabled", ui->checkBox_PreProcessImage->isChecked()}}, [this] { return waifu2x_STOP || QProcess_stop; });
    if (!response.value("ok").toBool()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to pre-process image: ") + ImagePath);
        return {};
    }
    return response.value("data").toObject().value("output_path").toString();
}
#endif
#endif
