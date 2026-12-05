#ifndef IMAGE2X_VIDEO_PLAN_REQUEST_H
#define IMAGE2X_VIDEO_PLAN_REQUEST_H

#include "backend_client.h"
#include "ui_mainwindow.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QString>
#include <QUuid>

namespace VideoPlan
{
// The core decides the request; a refusal comes back as a code and the UI owns
// the translated text for it.
struct Outcome
{
    QJsonObject request;
    QString code;

    bool ok() const { return !request.isEmpty(); }
};

inline Outcome run(const BackendClient *client, const QString &type, QJsonObject values)
{
    Outcome outcome;
    if (!client) return outcome;
    const QString id = QStringLiteral("%1-%2").arg(type,
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    values.insert(QStringLiteral("type"), type);
    values.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(values, 5000);
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != type)
        return outcome;
    const QJsonObject data = response.value("data").toObject();
    if (data.value("request").isObject())
        outcome.request = data.value("request").toObject();
    else
        outcome.code = data.value("rejection").toString();
    return outcome;
}

inline Outcome upscale(const BackendClient *client, QJsonObject values)
{
    return run(client, QStringLiteral("video_upscale_plan"), values);
}

inline Outcome real(const BackendClient *client, QJsonObject values)
{
    return run(client, QStringLiteral("video_real_plan"), values);
}

inline Outcome completion(const BackendClient *client, QJsonObject values)
{
    return run(client, QStringLiteral("video_completion_plan"), values);
}

inline QJsonObject interpolation(const BackendClient *client, QJsonObject values)
{
    if (!client) return {};
    const QString id = QStringLiteral("video_interpolation_plan-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    values.insert(QStringLiteral("type"), QStringLiteral("video_interpolation_plan"));
    values.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(values, 5000);
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("video_interpolation_plan"))
        return {};
    return response.value("data").toObject().value("settings").toObject();
}

inline QString rejection(const Outcome &outcome)
{
    const QString &code = outcome.code;
    if (code == QStringLiteral("caffe"))
        return QCoreApplication::translate("MainWindow", "Invalid or unsupported Caffe video settings.");
    if (code == QStringLiteral("anime"))
        return QCoreApplication::translate("MainWindow", "Invalid Anime4K device settings.");
    if (code == QStringLiteral("anime_device"))
        return QCoreApplication::translate("MainWindow", "No Anime4K device is configured.");
    if (code == QStringLiteral("gpu"))
        return QCoreApplication::translate("MainWindow", "Invalid video GPU settings.");
    if (code == QStringLiteral("gpu_none"))
        return QCoreApplication::translate("MainWindow", "No video GPU is enabled.");
    if (code == QStringLiteral("processor"))
        return QCoreApplication::translate("MainWindow", "Invalid Converter processor.");
    if (code == QStringLiteral("interpolation"))
        return QCoreApplication::translate("MainWindow", "Invalid frame interpolation settings.");
    return QCoreApplication::translate("MainWindow", "The selected video engine is unavailable.");
}

// The frame-interpolation widgets in their raw form.
inline QJsonObject interpolationValues(const Ui::MainWindow *ui)
{
    return QJsonObject{
        {"engine_index", ui->comboBox_Engine_VFI->currentIndex()},
        {"model_ifrnet", ui->comboBox_Model_IFRNet->currentText()},
        {"model_vfi", ui->comboBox_Model_VFI->currentText()},
        {"multi_gpu", ui->checkBox_MultiGPU_VFI->isChecked()},
        {"gpu_ids", ui->lineEdit_MultiGPU_IDs_VFI->text()},
        {"gpu", ui->comboBox_GPUID_VFI->currentText()},
        {"fps_multiple", ui->spinBox_MultipleOfFPS_VFI->value()},
        {"after_scale", ui->checkBox_VfiAfterScale_VFI->isChecked()},
        {"tta", ui->checkBox_TTA_VFI->isChecked()},
        {"uhd", ui->checkBox_UHD_VFI->isChecked()},
        {"multi_thread", ui->checkBox_MultiThread_VFI->isChecked()},
        {"threads", ui->spinBox_NumOfThreads_VFI->value()},
        {"auto_adjust_threads", ui->checkBox_AutoAdjustNumOfThreads_VFI->isChecked()},
        {"tile", ui->spinBox_TileSize_VFI->value()},
        {"attempts", ui->spinBox_retry->value()},
    };
}

// A whole-video job carries the widgets; the core decides whether it interpolates.
inline QJsonObject interpolationInput(const Ui::MainWindow *ui, int queueRow)
{
    return QJsonObject{
        {"enabled", ui->groupBox_FrameInterpolation->isChecked()},
        {"values", interpolationValues(ui)},
        {"queue_row", queueRow},
    };
}

// Every completion widget in its raw form; the core owns the gating decisions.
inline QJsonObject completionValues(const Ui::MainWindow *ui, const QString &outputDirectory,
                                    int forcedRetry, bool trashOriginal, bool trashReplaced)
{
    return QJsonObject{
        {"video_settings", ui->groupBox_video_settings->isChecked()},
        {"ignore_frame_rate_mode", ui->checkBox_IgnoreFrameRateMode->isChecked()},
        {"video_copy", ui->checkBox_vcodec_copy_2mp4->isChecked()},
        {"audio_copy", ui->checkBox_acodec_copy_2mp4->isChecked()},
        {"video_bitrate", ui->spinBox_bitrate_vid->value()},
        {"video_bitrate_2mp4", ui->spinBox_bitrate_vid_2mp4->value()},
        {"audio_bitrate_2mp4", ui->spinBox_bitrate_audio_2mp4->value()},
        {"extra_2mp4", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_ExCommand_2mp4->text().trimmed()))},
        {"video_encoder", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_encoder_vid->text().trimmed()))},
        {"audio_encoder", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_encoder_audio->text().trimmed()))},
        {"audio_bitrate_kbps", ui->spinBox_bitrate_audio->value()},
        {"pixel_format", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_pixformat->text().trimmed()))},
        {"extra_output", QJsonArray::fromStringList(QProcess::splitCommand(
            ui->lineEdit_ExCommand_output->text().trimmed()))},
        {"audio_denoise", ui->checkBox_AudioDenoise->isChecked()},
        {"audio_denoise_level", ui->doubleSpinBox_AudioDenoiseLevel->value()},
        {"keep_cache", ui->checkBox_KeepVideoCache->isChecked()},
        {"segment", ui->checkBox_ProcessVideoBySegment->isChecked()},
        {"segment_duration", ui->spinBox_SegmentDuration->value()},
        {"delete_original", ui->checkBox_DelOriginal->isChecked()},
        {"replace_original", ui->checkBox_ReplaceOriginalFile->isChecked()},
        {"trash_original", trashOriginal},
        {"trash_replaced", trashReplaced},
        {"output_path", ui->checkBox_OutPath_isEnabled->isChecked()},
        {"output_directory", outputDirectory},
        {"keep_name", ui->checkBox_OutPath_KeepOriginalFileName->isChecked()},
        {"keep_parent", ui->checkBox_KeepParentFolder->isChecked()},
        {"overwrite", ui->checkBox_OutPath_Overwrite->isChecked()},
        {"requested_retry", ui->spinBox_retry->value()},
        {"forced_retry", forcedRetry},
    };
}
}
#endif
