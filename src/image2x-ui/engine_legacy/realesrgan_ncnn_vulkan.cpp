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

/*
    Copyright (C) 2026  AIPEAC

    This file is part of Waifu2x-Extension-GUI Reconstructed.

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

    Based on the original Waifu2x-Extension-GUI by Aaron Feng:
    https://github.com/AaronFeng753/Waifu2x-Extension-GUI
*/

#include "mainwindow.h"
#include "../ipc/gpu_detection_request.h"
#include "gpu_selection_request.h"
#include "ui_mainwindow.h"

int MainWindow::RealESRGAN_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    const QString original = Table_model_image->item(rowNum, 2)->text();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    const auto resolution = CustRes_lookup(original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + resolution.error);
        return 0;
    }
    const bool hasCustom = resolution.status == ResolutionLookup::Status::Found;
    const QJsonValue custom = hasCustom
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_TTA_RealESRGAN->isChecked();
    const QString id = QStringLiteral("realesrgan-image-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject job{
        {"type", "realesrgan_full_job"}, {"id", id}, {"original", original},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", custom},
        {"denoise", ui->spinBox_DenoiseLevel_image->value()},
        {"style_index", ui->comboBox_ImageStyle_RealESRGAN->currentIndex()},
        {"anime_model_index", ui->comboBox_Model_2D_RealESRGAN->currentIndex()},
        {"photo_model_index", ui->comboBox_Model_3D_RealESRGAN->currentIndex()},
        {"tta", multiGpu}, {"gpu", ui->comboBox_GPUID_RealESRGAN->currentText()},
        {"tile", ui->spinBox_TileSize_RealESRGAN->value()},
        {"configured_retry_count", ui->spinBox_retry->value()}, {"force_retry_count", ForceRetryCount},
        {"timeout_ms", 120000},
        {"aspect", Image_AspectMode()}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"reprocessing", ReProcess_MissingAlphaChannel}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(job, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QJsonArray>()](const QString &jobId) mutable {
            if (!multiGpu) return;
            const QString pollId = QStringLiteral("realesrgan-poll-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "waifu_gpu_poll"}, {"id", pollId}, {"job_id", jobId}}, 1000);
            if (poll.value("id").toString() != pollId || !poll.value("ok").toBool()
                || poll.value("event").toString() != QStringLiteral("waifu_gpu_poll")) return;
            const QJsonObject data = poll.value("data").toObject();
            if (!data.value("count").isDouble() || data.value("count").toDouble() != 1) return;
            const QJsonValue generationValue = data.value("generation");
            const double number = generationValue.toDouble(-1);
            if (!generationValue.isDouble() || number < 0 || number > 9007199254740991.0) return;
            const qint64 generation = qint64(number);
            if (double(generation) != number) return;
            if (!allocations.contains(generation)) {
                QJsonArray devices;
                {
                    // The widget list is the engine's device source, not its cursor.
                    QMutexLocker locker(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN);
                }
                QJsonObject selected;
                QString selectionError;
                if (!GpuSelection::next(backendClient, QStringLiteral("realesrgan-ncnn-vulkan"),
                                        devices, &selected, &selectionError)) {
                    qWarning().noquote() << "[image2x] Waifu GPU selection failed:" << selectionError;
                    backendClient->cancelFramesBlocking(jobId);
                    return;
                }
                allocations.insert(generation, QJsonArray{QJsonObject{
                    {"gpu", selected.value("gpu")}, {"tile", selected.value("tile")}}});
            }
            backendClient->runRequestBlocking({
                {"type", "waifu_gpu_reply"}, {"id", QStringLiteral("realesrgan-gpu-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
                {"job_id", jobId}, {"generation", number}, {"devices", allocations.value(generation)}}, 1000);
        });
    const QJsonObject result = response.value("data").toObject();
    const QString output = result.value("output_path").toString();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("realesrgan_still_result") || output.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to process the image: ") + result.value("message").toString());
        return 0;
    }
    if (result.value("retried_alpha").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
    const QString stagingDiagnostic = result.value("diagnostic").toString();
    if (!stagingDiagnostic.isEmpty())
        emit Send_TextBrowser_NewMessage(stagingDiagnostic);
    FinishStillImageOutcome(rowNum, original, output);
    return 0;
}

/*
================================================================================
                    RealESRGAN NCNN Vulkan 检测可用GPU
=================================================================================
*/
/*
点击检测gpu按键时:
*/
void MainWindow::on_pushButton_DetectGPU_RealESRGAN_clicked()
{
    //====
    ui->pushButton_DetectGPUID_srmd->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    Available_GPUID_RealESRGAN_ncnn_vulkan.clear();
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU));
}
/*
检测可用GPU ID中:
*/
int MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("realesrgan-ncnn-vulkan"), &Available_GPUID_RealESRGAN_ncnn_vulkan, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_RealESRGAN_ncnn_vulkan_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_RealESRGAN_ncnn_vulkan.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_RealESRGAN_ncnn_vulkan_DetectGPU_finished();
    return 0;
}
/*
RealESRGAN 块大小调整按钮
*/
void MainWindow::on_pushButton_Add_TileSize_RealESRGAN_clicked()
{
    ui->spinBox_TileSize_RealESRGAN->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealESRGAN->value()));
}

void MainWindow::on_pushButton_Minus_TileSize_RealESRGAN_clicked()
{
    ui->spinBox_TileSize_RealESRGAN->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealESRGAN->value()));
}

void MainWindow::on_checkBox_TTA_RealESRGAN_clicked()
{
}

void MainWindow::on_checkBox_TTA_RealESRGAN_stateChanged(int)
{
}
