#ifndef IMAGE2X_CAFFE_SETTINGS_H
#define IMAGE2X_CAFFE_SETTINGS_H

#include "ui_mainwindow.h"
#include <QJsonArray>
#include <QJsonObject>

namespace CaffeSettings {
inline QJsonObject read(const Ui::MainWindow *ui)
{
    const QStringList modes{"cpu", "gpu", "cudnn"};
    const int mode = ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex();
    if (mode < 0 || mode >= modes.size()) return {};
    QJsonArray devices;
    if (ui->checkBox_EnableMultiGPU_Waifu2xCaffe->isChecked()) {
        if (mode == 0) return {};
        QString config = ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text();
        config.replace("：", ":").replace("，", ",").remove(" ").remove("　");
        QStringList entries = config.split(':', Qt::SkipEmptyParts);
        entries.removeDuplicates();
        if (entries.isEmpty()) return {};
        for (const QString &entry : entries) {
            const QStringList values = entry.split(',');
            if (values.size() != 3) return {};
            bool gpuOk, batchOk, cropOk;
            const uint gpu = values[0].toUInt(&gpuOk);
            const uint batch = values[1].toUInt(&batchOk);
            const uint crop = values[2].toUInt(&cropOk);
            if (!gpuOk || !batchOk || !cropOk || batch == 0 || crop == 0) return {};
            devices.append(QJsonObject{{"gpu", double(gpu)}, {"batch", double(batch)}, {"crop", double(crop)}});
        }
    }
    return {{"process", modes[mode]}, {"gpu", ui->spinBox_GPUID_Waifu2xCaffe->value()},
        {"batch", ui->spinBox_BatchSize_Waifu2xCaffe->value()},
        {"crop", ui->spinBox_SplitSize_Waifu2xCaffe->value()}, {"devices", devices}};
}
}
#endif
