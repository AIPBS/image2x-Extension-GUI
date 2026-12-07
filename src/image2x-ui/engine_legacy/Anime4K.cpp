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
#include <QJsonArray>
#include <QUuid>
#include "ui_mainwindow.h"
#include "device_control_request.h"
#include "caffe_settings.h"
#include "gpu_selection_request.h"
#include "picture_snapshot.h"

namespace CaffeSettings {
QJsonObject capture(const Ui::MainWindow *ui, const QString *animeDeviceText);
}

QJsonObject pictureSnapshot(MainWindow *window, const Ui::MainWindow *ui,
                            const QString &kind, int phase, int row, bool reprocess)
{
    if (!window || !ui || phase != 0 || row < 0 || row >= window->Table_model_image->rowCount())
        return {};
    const QStandardItem *item = window->Table_model_image->item(row, 2);
    if (!item) return {};
    const QJsonObject widgets = pictureWidgetSnapshot(window);
    if (widgets.isEmpty()) return {};
    QJsonObject devices;
    {
        QMutexLocker lock(&window->MultiGPU_QMutex_Waifu2xNCNNVulkan);
        devices.insert("waifu2x", GpuSelection::devices(window->GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan));
    }
    {
        QMutexLocker lock(&window->MultiGPU_QMutex_Waifu2xConverter);
        devices.insert("converter", GpuSelection::devices(window->GPUIDs_List_MultiGPU_Waifu2xConverter));
    }
    {
        QMutexLocker lock(&window->MultiGPU_QMutex_SrmdNcnnVulkan);
        devices.insert("srmd", GpuSelection::devices(window->GPUIDs_List_MultiGPU_SrmdNcnnVulkan));
    }
    {
        QMutexLocker lock(&window->MultiGPU_QMutex_RealsrNcnnVulkan);
        devices.insert("realsr", GpuSelection::devices(window->GPUIDs_List_MultiGPU_RealsrNcnnVulkan));
    }
    {
        QMutexLocker lock(&window->MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
        devices.insert("realesrgan", GpuSelection::devices(window->GPUIDs_List_MultiGPU_RealESRGAN));
    }
    const QString source = item->text();
    return {
        {"kind", kind}, {"phase", phase}, {"row", row}, {"source", source},
        {"choices", QJsonObject{
            {"widgets", widgets}, {"device_choices", CaffeSettings::capture(ui, nullptr)},
            {"reprocess", reprocess}, {"forced_retry", window->ForceRetryCount},
            {"aspect_mode", int(window->CustRes_AspectRatioMode)}}},
        {"devices", devices},
        {"finish", QJsonObject{
            {"delete_original", ui->checkBox_DelOriginal->isChecked()},
            {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
            {"trash_original", window->QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->isChecked()},
            {"trash_replaced", window->QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()},
            {"output_path_enabled", ui->checkBox_OutPath_isEnabled->isChecked()},
            {"output_directory", window->OutPutFolder_main},
            {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
            {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()},
            {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()}}},
        // Queue preparation owns the resolution token and supplies it later.
        {"resolution", QJsonObject{{"source", source}}}
    };
}
/*
处理图片
*/
QJsonObject MainWindow::Anime4kStillChoices(int rowNum,bool ReProcess_MissingAlphaChannel, QString *error)
{
    const QString original = Table_model_image->item(rowNum, 2)->text();
    const auto resolution = CustRes_lookup(original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        *error = tr("Unable to inspect custom resolution: ") + resolution.error;
        return {};
    }
    const double requestedScale = ui->doubleSpinBox_ScaleRatio_image->value();
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const int width = custom ? resolution.record["width"].toInt() : 0;
    const int height = custom ? resolution.record["height"].toInt() : 0;
    const int denoise = ui->spinBox_DenoiseLevel_image->value();
    const QJsonArray pre{
        ui->checkBox_MedianBlur_Pre_Anime4k->isChecked(),
        ui->checkBox_MeanBlur_Pre_Anime4k->isChecked(), ui->checkBox_CASSharping_Pre_Anime4k->isChecked(),
        ui->checkBox_GaussianBlurWeak_Pre_Anime4k->isChecked(), ui->checkBox_GaussianBlur_Pre_Anime4k->isChecked(),
        ui->checkBox_BilateralFilter_Pre_Anime4k->isChecked(), ui->checkBox_BilateralFilterFaster_Pre_Anime4k->isChecked()};
    const QJsonArray post{
        ui->checkBox_MedianBlur_Post_Anime4k->isChecked(),
        ui->checkBox_MeanBlur_Post_Anime4k->isChecked(), ui->checkBox_CASSharping_Post_Anime4k->isChecked(),
        ui->checkBox_GaussianBlurWeak_Post_Anime4k->isChecked(), ui->checkBox_GaussianBlur_Post_Anime4k->isChecked(),
        ui->checkBox_BilateralFilter_Post_Anime4k->isChecked(), ui->checkBox_BilateralFilterFaster_Post_Anime4k->isChecked()};
    const bool gpuMode = ui->checkBox_GPUMode_Anime4K->isChecked();
    const QJsonObject deviceChoices = CaffeSettings::choices(ui);
    if (!deviceChoices.value("anime_allocate_gpu").isBool()
        || !deviceChoices.value("anime_still").isArray()) {
        *error = tr("Unable to inspect Anime4K device settings.");
        return {};
    }
    const bool allocateGpu = deviceChoices.value("anime_allocate_gpu").toBool();
    const QJsonObject settings{
        {"fast_mode", ui->checkBox_FastMode_Anime4K->isChecked()}, {"gpu_mode", gpuMode},
        {"gpgpu_model", ui->comboBox_GPGPUModel_A4k->currentText()},
        {"opencl_parallel_io", ui->checkBox_OpenCLParallelIO_A4k->isChecked()},
        {"opencl_command_queues", ui->spinBox_OpenCLCommandQueues_A4k->value()},
        {"acnet", ui->checkBox_ACNet_Anime4K->isChecked()}, {"hdn_mode", ui->checkBox_HDNMode_Anime4k->isChecked()},
        {"passes", ui->spinBox_Passes_Anime4K->value()},
        {"push_color_count", ui->spinBox_PushColorCount_Anime4K->value()},
        {"push_color_strength", ui->doubleSpinBox_PushColorStrength_Anime4K->value()},
        {"push_gradient_strength", ui->doubleSpinBox_PushGradientStrength_Anime4K->value()}};
    const QString requestId = QStringLiteral("anime4k-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonArray animeDevices = deviceChoices.value("anime_still").toArray();
    return {
        {"type", "anime4k_still"}, {"id", requestId}, {"original", original},
        {"outcome", StillImageOutcomeOptions()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", requestedScale}, {"custom", custom ? QJsonValue(QJsonArray{width, height}) : QJsonValue(QJsonValue::Null)},
        {"denoise", denoise}, {"settings", settings}, {"allocate_gpu", allocateGpu},
        {"devices", animeDevices}, {"timeout_ms", 120000},
        {"configured_retry_count", ui->spinBox_retry->value()}, {"force_retry_count", ForceRetryCount},
        {"aspect", int(CustRes_AspectRatioMode)}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()}, {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel},
        {"pre_filter_enabled", ui->checkBox_EnablePreProcessing_Anime4k->isChecked()}, {"pre_filter_flags", pre},
        {"post_filter_enabled", ui->checkBox_EnablePostProcessing_Anime4k->isChecked()}, {"post_filter_flags", post}};
}

int MainWindow::Anime4k_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    const QString original = Table_model_image->item(rowNum, 2)->text();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString error;
    const QJsonObject request = Anime4kStillChoices(rowNum, ReProcess_MissingAlphaChannel, &error);
    if (request.isEmpty()) { Image_ProcessingFailed(rowNum, error); return 0; }
    const QString requestId = request.value("id").toString();
    const QJsonObject response = backendClient->runAnime4kStillBlocking(request, 2147483647, {});
    const QJsonObject result = response.value("data").toObject();
    const bool completed = response.value("id").toString() == requestId
        && response.value("ok").toBool()
        && response.value("event").toString() == QStringLiteral("anime4k_still_result")
        && result.value("succeeded").toBool();
    if ((waifu2x_STOP || QProcess_stop) && !completed) {
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
        return 0;
    }
    if (response.value("id").toString() != requestId || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("anime4k_still_result")
        || !result.value("succeeded").toBool()) {
        QString diagnostic = result.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = result.value("message").toString();
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture.") + " " + diagnostic);
        return 0;
    }
    if (result.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
    DisplayStillImageOutcome(rowNum, result);
    return 0;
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
    const QString id = QStringLiteral("anime4k-devices-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = backendClient->runRequestBlocking({
        {"type", "detect_engine_gpus"}, {"id", id}, {"engine", "anime4k"}}, 65000);
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("engine_gpus")
        || !data.value("listing").isString()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to list Anime4K devices: ") + data.value("message").toString());
        return;
    }
    emit Send_TextBrowser_NewMessage(tr("Anime4K device list:\n") + data.value("listing").toString().trimmed()
        + "\n" + data.value("diagnostic").toString().trimmed());
}

void MainWindow::on_lineEdit_GPUs_Anime4k_editingFinished()
{
    const QJsonObject parsed = Anime4kDevices::parse(backendClient, ui->lineEdit_GPUs_Anime4k->text());
    if (!parsed.isEmpty())
        ui->lineEdit_GPUs_Anime4k->setText(parsed.value("normalized").toString());
}

void MainWindow::on_pushButton_VerifyGPUsConfig_Anime4k_clicked()
{
    const QJsonObject parsed = Anime4kDevices::parse(backendClient, ui->lineEdit_GPUs_Anime4k->text());
    if (parsed.isEmpty()) return;
    ui->lineEdit_GPUs_Anime4k->setText(parsed.value("normalized").toString());
    QString VerRes = "";
    const QJsonArray entries = parsed.value("entries").toArray();
    for (int i = 0; i < entries.size(); ++i)
    {
        const QJsonObject entry = entries.at(i).toObject();
        if (entry.value("valid").toBool())
        {
            VerRes.append("GPU [" + QString::number(i, 10) + tr("]: Platform ID:[")
                + entry.value("platform").toString() + "]" + tr(" Device ID:[")
                + entry.value("device").toString() + "]\n\n");
        }
        else
        {
            VerRes.append("Error:[" + entry.value("text").toString() + "]\n\n");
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
//阻断其他线程重置是否强制重试的标记
void MainWindow::isForceRetryClicked_SetTrue_Block_Anime4k()
{
    isForceRetryClicked_QMutex.lock();
    isForceRetryClicked=true;
    Delay_sec_sleep(5);
    isForceRetryClicked_QMutex.unlock();
    emit Send_SetEnable_pushButton_ForceRetry_self();
}
