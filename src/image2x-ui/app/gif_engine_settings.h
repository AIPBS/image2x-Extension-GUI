#ifndef IMAGE2X_GIF_ENGINE_SETTINGS_H
#define IMAGE2X_GIF_ENGINE_SETTINGS_H

#include "ui_mainwindow.h"
#include <QJsonObject>

namespace GifEngineSettings {
inline QJsonObject read(const Ui::MainWindow *ui)
{
    QString engine, model, gpu;
    int tile = 0;
    bool tta = false, multi = false;
    switch (ui->comboBox_Engine_GIF->currentIndex()) {
    case 0:
        engine = "waifu2x-ncnn-vulkan";
        model = ui->comboBox_model_vulkan->currentIndex() == 1 ? "waifu2x-cunet"
            : ui->comboBox_ImageStyle->currentIndex() == 0 ? "waifu2x-upconv-anime" : "waifu2x-upconv-photo";
        gpu = ui->comboBox_GPUID->currentText();
        tile = ui->spinBox_TileSize->value();
        tta = ui->checkBox_TTA_vulkan->isChecked();
        multi = ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked()
            && ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex() == 0;
        break;
    case 2:
        engine = "srmd-ncnn-vulkan"; model = "srmd";
        gpu = ui->comboBox_GPUID_srmd->currentText();
        tile = ui->spinBox_TileSize_srmd->value();
        tta = ui->checkBox_TTA_srmd->isChecked();
        multi = ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked();
        break;
    case 5:
        engine = "realsr-ncnn-vulkan";
        model = ui->comboBox_Model_RealsrNCNNVulkan->currentIndex() == 0
            ? "realsr-df2k-jpeg" : "realsr-df2k";
        gpu = ui->comboBox_GPUID_RealsrNCNNVulkan->currentText();
        tile = ui->spinBox_TileSize_RealsrNCNNVulkan->value();
        tta = ui->checkBox_TTA_RealsrNCNNVulkan->isChecked();
        multi = ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked();
        break;
    case 7:
        engine = "realesrgan-ncnn-vulkan";
        model = ui->comboBox_ImageStyle_RealESRGAN->currentIndex() == 0
            ? ui->comboBox_Model_2D_RealESRGAN->currentText()
            : ui->comboBox_Model_3D_RealESRGAN->currentText();
        gpu = ui->comboBox_GPUID_RealESRGAN->currentText();
        tile = ui->spinBox_TileSize_RealESRGAN->value();
        tta = ui->checkBox_TTA_RealESRGAN->isChecked();
        multi = tta;
        break;
    case 8:
        engine = "realcugan-ncnn-vulkan";
        switch (ui->comboBox_ModelVariant_RealCUGAN->currentIndex()) {
        case 0: model = "models-se"; break;
        case 1: model = "models-pro"; break;
        case 2: model = "models-nose"; break;
        default: return {};
        }
        gpu = ui->comboBox_GPUID_RealCUGAN->currentText();
        tile = ui->spinBox_retry->value();
        tta = ui->checkBox_OutPath_isEnabled->isChecked();
        multi = ui->checkBox_OutPath_isEnabled->isChecked();
        break;
    default:
        return {};
    }
    const int count = ui->spinBox_ThreadNum_gif_internal->value();
    return {{"engine", engine}, {"model", model}, {"gpu", gpu == "auto" ? QJsonValue() : QJsonValue(gpu)},
        {"tile", tile}, {"tta", tta}, {"gpu_on_demand", multi},
        {"threads", QString("%1:%1:%1").arg(count)},
        {"always_use_2x", engine == "realcugan-ncnn-vulkan" && ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()}};
}
}
#endif
