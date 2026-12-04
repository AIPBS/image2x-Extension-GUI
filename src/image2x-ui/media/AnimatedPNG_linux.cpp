#include "mainwindow.h"
#include "ui_mainwindow.h"
#ifdef PLATFORM_LINUX
#include "animation_request.h"

void MainWindow::APNG_Main(int rowNum, bool isFromImageList)
{
    const QString source = isFromImageList ? Table_model_image->item(rowNum, 2)->text()
                                           : Table_model_gif->item(rowNum, 2)->text();
    const auto status = [this, rowNum, isFromImageList](const QString &value) {
        if (isFromImageList) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, value);
        else emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(rowNum, value);
    };
    status("Processing");
    if (isFromImageList)
        emit Send_TextBrowser_NewMessage("It is detected that this PNG is actually an APNG(Animated PNG), so it will be processed as an APNG. [" + source + "]");
    const bool custom = CustRes_isContained(source);
    const QMap<QString, QString> customSize = custom ? CustRes_getResMap(source) : QMap<QString, QString>();
    const double scale = ui->doubleSpinBox_ScaleRatio_gif->value();
    const QJsonObject plan = AnimationRequest::flow(backendClient, {
        {"action", "plan"}, {"source", source}, {"scale", scale}, {"scale_label", QString("%1").arg(scale)},
        {"denoise", ui->spinBox_DenoiseLevel_gif->value()},
        {"custom_width", custom ? QJsonValue(customSize.value("width").toInt()) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(customSize.value("height").toInt()) : QJsonValue()}});
    if (!plan.value("ok").toBool()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan APNG processing: ") + plan.value("data").toObject().value("message").toString());
        status("Failed");
        emit Send_progressbar_Add();
        return;
    }
    const QJsonObject data = plan.value("data").toObject();
    const QString split = data.value("split").toString();
    const QString scaled = data.value("scaled").toString();
    const QString workspace = data.value("workspace").toString();
    const auto cleanup = [this, source, workspace] {
        const QJsonObject result = AnimationRequest::flow(backendClient, {
            {"action", "cleanup"}, {"source", source}, {"workspace", workspace}
        });
        if (!result.value("ok").toBool())
            emit Send_TextBrowser_NewMessage(tr("Unable to remove APNG workspace: ")
                + result.value("data").toObject().value("message").toString());
    };
    const QString result = data.value("result").toString();
    const bool temporaryResolution = !data.value("temporary_width").isNull();
    if (temporaryResolution) {
        QMap<QString, QString> size;
        size["fullpath"] = source;
        size["width"] = QString::number(data.value("temporary_width").toInt());
        size["height"] = QString::number(data.value("temporary_height").toInt());
        Custom_resolution_list.append(size);
    }
    if (!APNG_Split2Frames(source, split)) {
        cleanup();
        if (temporaryResolution) CustRes_remove(source);
        status(waifu2x_STOP || QProcess_stop ? "Interrupted" : "Failed");
        if (!waifu2x_STOP && !QProcess_stop) emit Send_progressbar_Add();
        return;
    }
    QStringList frames;
    const bool framesListed = file_getFileNames_in_Folder_nofilter(split, &frames);
    bool completed = false;
    if (framesListed && !waifu2x_STOP && !QProcess_stop && !frames.isEmpty()) {
        switch (ui->comboBox_Engine_GIF->currentIndex()) {
        case 0: completed = APNG_Waifu2xNCNNVulkan(split, scaled, source, frames, result); break;
        case 1: completed = APNG_Waifu2xConverter(split, scaled, source, frames, result); break;
        case 2: completed = APNG_SrmdNCNNVulkan(split, scaled, source, frames, result); break;
        case 3: completed = APNG_Anime4k(split, scaled, source, frames, result); break;
        case 4: completed = APNG_Waifu2xCaffe(split, scaled, source, frames, result); break;
        case 5: completed = APNG_RealsrNCNNVulkan(split, scaled, source, frames, result); break;
        case 6: completed = APNG_SrmdCUDA(split, scaled, source, frames, result); break;
        }
    } else if (!waifu2x_STOP && !QProcess_stop) {
        emit Send_TextBrowser_NewMessage(tr("Unable to split APNG into frames: ") + source);
    }
    if (temporaryResolution) CustRes_remove(source);
    if (!framesListed || !completed) {
        cleanup();
        status(waifu2x_STOP || QProcess_stop ? "Interrupted" : "Failed");
        emit Send_progressbar_Add();
        return;
    }
    const QJsonObject finish = AnimationRequest::flow(backendClient, {
        {"action", "finish"}, {"source", source}, {"workspace", workspace}, {"result", result}, {"interrupted", waifu2x_STOP || QProcess_stop},
        {"scaled", completed}, {"delete_original", ui->checkBox_DelOriginal->isChecked()},
        {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
        {"trash_original", QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
        {"trash_replaced", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
        {"output_directory", ui->checkBox_OutPath_isEnabled->isChecked() ? QJsonValue(OutPutFolder_main) : QJsonValue()},
        {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
        {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()}, {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}});
    if (!finish.value("ok").toBool()) {
        cleanup();
        emit Send_TextBrowser_NewMessage(tr("Unable to finish APNG processing: ") + finish.value("data").toObject().value("message").toString());
        status("Failed");
        emit Send_progressbar_Add();
        return;
    }
    const QJsonObject outcome = finish.value("data").toObject();
    const QString message = outcome.value("message").toString();
    if (!message.isEmpty()) emit Send_TextBrowser_NewMessage(message + " [" + source + "]");
    status(outcome.value("status").toString());
    if (outcome.value("progress").toBool()) emit Send_progressbar_Add();
}
#endif
