#ifndef IMAGE2X_CAFFE_SETTINGS_H
#define IMAGE2X_CAFFE_SETTINGS_H

#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QJsonObject>
#include <QUuid>

namespace CaffeSettings {
// Capture only widget values on the UI thread; no backend request is made.
inline QJsonObject capture(const Ui::MainWindow *ui, const QString *animeDeviceText = nullptr)
{
    return {
        {"anime_device_text", animeDeviceText ? *animeDeviceText : ui->lineEdit_GPUs_Anime4k->text()},
        {"anime_gpu_mode", ui->checkBox_GPUMode_Anime4K->isChecked()},
        {"anime_specify_gpu", ui->checkBox_SpecifyGPU_Anime4k->isChecked()},
        {"caffe_device_text", ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text()},
        {"caffe_process_index", ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex()},
        {"caffe_multi", ui->checkBox_EnableMultiGPU_Waifu2xCaffe->isChecked()},
        {"caffe_gpu", ui->spinBox_GPUID_Waifu2xCaffe->value()},
        {"caffe_batch", ui->spinBox_BatchSize_Waifu2xCaffe->value()},
        {"caffe_crop", ui->spinBox_SplitSize_Waifu2xCaffe->value()}};
}

inline QJsonObject choices(const Ui::MainWindow *ui, const QString *animeDeviceText = nullptr)
{
    MainWindow *window = qobject_cast<MainWindow *>(ui->comboBox_ProcessMode_Waifu2xCaffe->window());
    if (!window || !window->backendClient) return {};
    const QString id = QStringLiteral("device-choices-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    QJsonObject request = capture(ui, animeDeviceText);
    request.insert("type", "device_choices");
    request.insert("id", id);
    const QJsonObject response = window->backendClient->runRequestBlocking(
        request, window->backendClient->requestDeadline(QStringLiteral("device_choices")));
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("device_choices"))
        return {};
    return response.value("data").toObject();
}

inline QJsonObject read(const Ui::MainWindow *ui)
{
    return choices(ui).value("caffe").toObject().value("settings").toObject();
}
}
#endif
