#ifndef IMAGE2X_GIF_ENGINE_SETTINGS_H
#define IMAGE2X_GIF_ENGINE_SETTINGS_H

#include "ui_mainwindow.h"
#include "caffe_settings.h"
#include <QJsonArray>
#include <QJsonObject>

namespace GifEngineSettings {
inline QJsonObject read(const Ui::MainWindow *ui, int engineIndex = -1)
{
    QString engine, model, gpu;
    int tile = 0;
    bool tta = false, multi = false;
    QJsonObject caffe;
    switch (engineIndex < 0 ? ui->comboBox_Engine_GIF->currentIndex() : engineIndex) {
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
    case 1:
        engine = "waifu2x-converter"; model = "models_rgb";
        gpu = ui->comboBox_TargetProcessor_converter->currentText();
        tile = ui->spinBox_BlockSize_converter->value();
        tta = ui->checkBox_TTA_converter->isChecked();
        multi = ui->checkBox_MultiGPU_Waifu2xConverter->isChecked();
        break;
    case 2:
        engine = "srmd-ncnn-vulkan"; model = "srmd";
        gpu = ui->comboBox_GPUID_srmd->currentText();
        tile = ui->spinBox_TileSize_srmd->value();
        tta = ui->checkBox_TTA_srmd->isChecked();
        multi = ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked();
        break;
    case 4: {
        const QStringList models2d{"anime_style_art", "anime_style_art_rgb", "cunet", "photo",
            "upconv_7_anime_style_art_rgb", "upconv_7_photo", "upresnet10"};
        const QStringList models3d{"upconv_7_photo", "photo"};
        const bool is2d = ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex() == 0;
        const QStringList &models = is2d ? models2d : models3d;
        const int index = is2d ? ui->comboBox_Model_2D_Waifu2xCaffe->currentIndex()
                               : ui->comboBox_Model_3D_Waifu2xCaffe->currentIndex();
        const QStringList modes{"cpu", "gpu", "cudnn"};
        const int mode = ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex();
        if (index < 0 || index >= models.size() || mode < 0 || mode >= modes.size()) return {};
        engine = "waifu2x-caffe";
        model = models[index];
        tta = ui->checkBox_TTA_Waifu2xCaffe->isChecked();
        caffe = CaffeSettings::read(ui);
        if (caffe.isEmpty()) return {};
        break;
    }
    case 3:
        engine = "anime4k"; model = "anime4k";
        gpu = "auto";
        multi = ui->checkBox_GPUMode_Anime4K->isChecked()
            && ui->checkBox_SpecifyGPU_Anime4k->isChecked();
        if (multi) {
            QString devices = ui->lineEdit_GPUs_Anime4k->text().trimmed();
            devices.remove(" ").remove(QStringLiteral("　"));
            const QStringList entries = devices.split(':', Qt::SkipEmptyParts);
            if (entries.isEmpty()) return {};
            for (const QString &entry : entries) {
                const QStringList pair = entry.split(',');
                bool platformOk = false, deviceOk = false;
                if (pair.size() != 2) return {};
                pair.at(0).toUInt(&platformOk);
                pair.at(1).toUInt(&deviceOk);
                if (!platformOk || !deviceOk) return {};
            }
        }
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
    case 6:
        engine = "srmd-cuda";
        model = "srmd-cuda";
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
    QJsonObject settings{{"engine", engine}, {"model", model}, {"gpu", gpu.isEmpty() || gpu == "auto" ? QJsonValue() : QJsonValue(gpu)},
        {"tile", tile}, {"tta", tta}, {"gpu_on_demand", multi},
        {"threads", QString("%1:%1:%1").arg(count)},
        {"caffe", caffe.isEmpty() ? QJsonValue() : QJsonValue(caffe)},
        {"always_use_2x", engine == "realcugan-ncnn-vulkan" && ui->checkBox_AlwaysUse2x_RealCUGAN->isChecked()}};
    if (engine == "waifu2x-converter") {
        bool valid = false;
        const uint processor = gpu.toUInt(&valid);
        if (gpu != "auto" && !valid) return {};
        settings.insert("converter", QJsonObject{
            {"processor", gpu == "auto" ? QJsonValue() : QJsonValue(double(processor))},
            {"block_size", tile}, {"tta", tta},
            {"disable_gpu", ui->checkBox_DisableGPU_converter->isChecked()},
            {"force_opencl", ui->checkBox_ForceOpenCL_converter->isChecked()}});
    }
    if (engine == "anime4k") {
        if (multi) {
            QString text = ui->lineEdit_GPUs_Anime4k->text().trimmed();
            text.remove(" ").remove(QStringLiteral("　"));
            QStringList entries = text.split(':', Qt::SkipEmptyParts);
            entries.removeDuplicates();
            QJsonArray devices;
            for (const QString &entry : entries) {
                const QStringList pair = entry.split(',');
                devices.append(QJsonObject{{"id", QString::number(pair.at(0).toUInt())},
                    {"tile", double(pair.at(1).toUInt())}});
            }
            settings.insert("devices", devices);
            settings.insert("gpu_on_demand", false);
        }
        const int pre = (ui->checkBox_MedianBlur_Pre_Anime4k->isChecked() ? 1 : 0)
            | (ui->checkBox_MeanBlur_Pre_Anime4k->isChecked() ? 2 : 0)
            | (ui->checkBox_CASSharping_Pre_Anime4k->isChecked() ? 4 : 0)
            | (ui->checkBox_GaussianBlurWeak_Pre_Anime4k->isChecked() ? 8 : 0)
            | (ui->checkBox_GaussianBlur_Pre_Anime4k->isChecked() ? 16 : 0)
            | (ui->checkBox_BilateralFilter_Pre_Anime4k->isChecked() ? 32 : 0)
            | (ui->checkBox_BilateralFilterFaster_Pre_Anime4k->isChecked() ? 64 : 0);
        const int post = (ui->checkBox_MedianBlur_Post_Anime4k->isChecked() ? 1 : 0)
            | (ui->checkBox_MeanBlur_Post_Anime4k->isChecked() ? 2 : 0)
            | (ui->checkBox_CASSharping_Post_Anime4k->isChecked() ? 4 : 0)
            | (ui->checkBox_GaussianBlurWeak_Post_Anime4k->isChecked() ? 8 : 0)
            | (ui->checkBox_GaussianBlur_Post_Anime4k->isChecked() ? 16 : 0)
            | (ui->checkBox_BilateralFilter_Post_Anime4k->isChecked() ? 32 : 0)
            | (ui->checkBox_BilateralFilterFaster_Post_Anime4k->isChecked() ? 64 : 0);
        settings.insert("anime", QJsonObject{
            {"fast_mode", ui->checkBox_FastMode_Anime4K->isChecked()},
            {"gpu_mode", ui->checkBox_GPUMode_Anime4K->isChecked()},
            {"gpgpu_model", ui->comboBox_GPGPUModel_A4k->currentText()},
            {"opencl_parallel_io", ui->checkBox_OpenCLParallelIO_A4k->isChecked()},
            {"opencl_command_queues", ui->spinBox_OpenCLCommandQueues_A4k->value()},
            {"acnet", ui->checkBox_ACNet_Anime4K->isChecked()},
            {"hdn_mode", ui->checkBox_HDNMode_Anime4k->isChecked()},
            {"preserve_alpha", true}, {"passes", ui->spinBox_Passes_Anime4K->value()},
            {"push_color_count", ui->spinBox_PushColorCount_Anime4K->value()},
            {"push_color_strength", ui->doubleSpinBox_PushColorStrength_Anime4K->value()},
            {"push_gradient_strength", ui->doubleSpinBox_PushGradientStrength_Anime4K->value()},
            {"pre_processing_filters", ui->checkBox_EnablePreProcessing_Anime4k->isChecked() ? QJsonValue(pre) : QJsonValue()},
            {"post_processing_filters", ui->checkBox_EnablePostProcessing_Anime4k->isChecked() ? QJsonValue(post) : QJsonValue()},
            {"gpu", QJsonValue()}});
    }
    return settings;
}
}
#endif
