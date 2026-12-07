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
#include "gpu_selection_request.h"
#include "ui_mainwindow.h"

QJsonObject MainWindow::RealEsrganStillChoices(int rowNum,bool ReProcess_MissingAlphaChannel, QString *error)
{
    const QString original = Table_model_image->item(rowNum, 2)->text();
    const auto resolution = CustRes_lookup(original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        *error = tr("Unable to inspect custom resolution: ") + resolution.error;
        return {};
    }
    const bool hasCustom = resolution.status == ResolutionLookup::Status::Found;
    const QJsonValue custom = hasCustom
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_TTA_RealESRGAN->isChecked();
    QJsonArray devices;
    if (multiGpu) {
        QMutexLocker lock(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
        devices = GpuSelection::devices(GPUIDs_List_MultiGPU_RealESRGAN);
    }
    const QString id = QStringLiteral("realesrgan-image-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    return {
        {"type", "realesrgan_full_job"}, {"id", id}, {"original", original},
        {"outcome", StillImageOutcomeOptions()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", custom},
        {"denoise", ui->spinBox_DenoiseLevel_image->value()},
        {"style_index", ui->comboBox_ImageStyle_RealESRGAN->currentIndex()},
        {"anime_model_index", ui->comboBox_Model_2D_RealESRGAN->currentIndex()},
        {"photo_model_index", ui->comboBox_Model_3D_RealESRGAN->currentIndex()},
        {"tta", multiGpu}, {"devices", devices}, {"gpu", ui->comboBox_GPUID_RealESRGAN->currentText()},
        {"tile", ui->spinBox_TileSize_RealESRGAN->value()},
        {"configured_retry_count", ui->spinBox_retry->value()}, {"force_retry_count", ForceRetryCount},
        {"timeout_ms", 120000},
        {"aspect", int(CustRes_AspectRatioMode)}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"reprocessing", ReProcess_MissingAlphaChannel}
    };
}

int MainWindow::RealESRGAN_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    const QString original = Table_model_image->item(rowNum, 2)->text();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    QString error;
    const QJsonObject job = RealEsrganStillChoices(rowNum, ReProcess_MissingAlphaChannel, &error);
    if (job.isEmpty()) { Image_ProcessingFailed(rowNum, error); return 0; }
    const QString id = job.value("id").toString();
    const QJsonObject response = backendClient->runWaifuImageBlocking(job, 2147483647, {});
    const QJsonObject result = response.value("data").toObject();
    const QString output = result.value("output_path").toString();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("realesrgan_still_result") || output.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to process the image: ") + result.value("message").toString());
        return 0;
    }
    if (result.value("retried_alpha").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
    DisplayStillImageOutcome(rowNum, result);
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
