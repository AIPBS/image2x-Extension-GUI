#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "image_request.h"

QString MainWindow::Image_AspectMode() const
{
    return CustRes_AspectRatioMode == Qt::IgnoreAspectRatio ? QStringLiteral("ignore")
        : CustRes_AspectRatioMode == Qt::KeepAspectRatio ? QStringLiteral("fit") : QStringLiteral("expand");
}

QJsonObject MainWindow::StillImageOutcomeOptions() const
{
    return {
            {"delete_original", ui->checkBox_DelOriginal->isChecked()},
            {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
            {"trash_original", QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
            {"trash_replaced", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
            {"output_directory", ui->checkBox_OutPath_isEnabled->isChecked()
                 ? QJsonValue(OutPutFolder_main) : QJsonValue(QJsonValue::Null)},
            {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
            {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()},
            {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}};
}

void MainWindow::DisplayStillImageOutcome(int rowNum, const QJsonObject &data)
{
    const QString diagnostic = data.value("diagnostic").toString();
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    const QString status = data.value("status").toString();
    if ((status != QStringLiteral("Finished") && status != QStringLiteral("Finished, original file deleted"))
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
}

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
