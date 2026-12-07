#include "mainwindow.h"
#include <QJsonArray>
#include "ui_mainwindow.h"
#include "gif_engine_settings.h"
#include "caffe_settings.h"
#include "video_plan_request.h"

QJsonObject pictureSnapshot(MainWindow *window, const Ui::MainWindow *ui,
                            const QString &kind, int phase, int row, bool reprocess);

QJsonObject MainWindow::QueueAnimationSnapshot()
{
    const int index = ui->comboBox_Engine_GIF->currentIndex();
    const QJsonObject widgets = GifEngineSettings::captureWidgets(ui, index);
    const QJsonObject devices = CaffeSettings::capture(ui);
    return {{"index", index}, {"widgets", widgets}, {"device_choices", devices}};
}

QJsonObject MainWindow::QueueJobChoices(const QString &worker, int phase, int row,
                                        int engine, int animationIndex, QString *error)
{
    if (worker == "apng-image" || worker == "apng-animation")
        return AnimationRawChoices(row, true, worker == "apng-image", animationIndex);
    if (phase == 0) {
        if (worker == "realcugan-ncnn-vulkan-image") return RealcuganStillRawChoices(row, false);
        return pictureSnapshot(this, ui, worker, phase, row, false);
    }
    if (worker == "realcugan-ncnn-vulkan-gif") {
        return AnimationRawChoices(row, false, false, animationIndex);
    }
    if (worker == "video-waifu-srmd-whole" || worker == "video-waifu-srmd-segmented")
        return VideoUpscaleChoices(row, engine);
    if (worker == "video-real-ncnn") return VideoRealChoices(row, engine);
    if (worker == "video-interpolation") return VideoInterpolationChoices(row);
    *error = tr("Unable to prepare the queued file.");
    return {};
}

void MainWindow::DisplayQueueJobResult(const QJsonObject &event)
{
    const int phase = event.value("phase").toInt();
    const int row = event.value("row").toInt();
    const QString worker = event.value("worker").toString();
    const QJsonObject response = event.value("response").toObject();
    const QJsonObject data = response.value("data").toObject();
    const bool cancelled = event.value("cancelled").toBool();
    const QString jobId = event.value("job_id").toString();
    const bool idMatches = !jobId.isEmpty() && response.value("id").toString() == jobId;
    QString expectedEvent;
    if (worker == "waifu2x-ncnn-vulkan-image") expectedEvent = "waifu2x_image_result";
    else if (worker == "anime4k-image" || worker == "waifu2x-converter-image") expectedEvent = "anime4k_still_result";
    else if (worker == "srmd-ncnn-vulkan-image" || worker == "srmd-cuda-image" || worker == "waifu2x-caffe-image") expectedEvent = "srmd_image_result";
    else if (worker == "realsr-ncnn-vulkan-image" || worker == "realcugan-ncnn-vulkan-image") expectedEvent = "real_image_result";
    else if (worker == "realesrgan-ncnn-vulkan-image") expectedEvent = "realesrgan_still_result";
    else if (worker == "apng-image" || worker == "apng-animation") expectedEvent = "apng_result";
    else if (worker == "realcugan-ncnn-vulkan-gif") expectedEvent = "gif_result";
    else if (worker == "video-real-ncnn") expectedEvent = "video_real_result";
    else if (worker == "video-interpolation") expectedEvent = "video_interpolation_result";
    else if (worker == "video-waifu-srmd-whole" || worker == "video-waifu-srmd-segmented") expectedEvent = "video_upscale_result";
    const bool correctEvent = !expectedEvent.isEmpty() && response.value("event").toString() == expectedEvent;
    if (!event.value("uhd_reported").toBool() && data.value("automatic_uhd").toBool())
        emit Send_TextBrowser_NewMessage(tr("UHD input detected, UHD Mode is automatically enabled."));
    const bool picture = phase == 0 && worker != QStringLiteral("apng-image");
    if (picture && response.value("ok").toBool() && correctEvent && idMatches
        && data.value("succeeded").toBool()) {
        const QString original = Table_model_image->item(row, 2)->text();
        if (data.value("alpha_reprocessed").toBool() || data.value("retried_alpha").toBool()) {
            const QString prefix = tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original;
            const bool advice = worker != "anime4k-image" && worker != "waifu2x-converter-image"
                && worker != "realesrgan-ncnn-vulkan-image";
            emit Send_TextBrowser_NewMessage(prefix + (advice
                ? tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings].")
                : QStringLiteral("].")));
        }
        DisplayStillImageOutcome(row, data);
        return;
    }
    if (picture) {
        if (cancelled && (worker == "anime4k-image" || worker == "waifu2x-converter-image")) {
            emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(row, "Interrupted");
            return;
        }
        QString diagnostic = data.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = data.value("message").toString();
        QString message;
        if (data.value("code").toString() == QStringLiteral("custom_resolution")) {
            const bool read = worker == "realsr-ncnn-vulkan-image"
                || worker == "srmd-ncnn-vulkan-image" || worker == "srmd-cuda-image"
                || worker == "waifu2x-caffe-image";
            message = (read ? tr("Unable to read custom resolution: ")
                            : tr("Unable to inspect custom resolution: ")) + diagnostic;
        } else if (data.value("code").toString() == QStringLiteral("distinct_gpu_ids")) {
            message = tr("Enter distinct numeric Real-CUGAN GPU IDs.");
        } else if (diagnostic == QStringLiteral("Invalid Converter block size.")) {
            message = tr("Invalid Converter block size.");
        } else if (diagnostic == QStringLiteral("Invalid Converter processor.")) {
            message = tr("Invalid Converter processor.");
        } else if (diagnostic == QStringLiteral("No Converter processor is enabled.")) {
            message = tr("No Converter processor is enabled.");
        } else if (diagnostic == QStringLiteral("Invalid Caffe GPU settings.")) {
            message = tr("Invalid Caffe GPU settings.");
        } else if (diagnostic == QStringLiteral("Invalid Caffe model or processor.")) {
            message = tr("Invalid Caffe model or processor.");
        } else if (worker == "realesrgan-ncnn-vulkan-image") {
            message = tr("Unable to process the image: ") + diagnostic;
        } else if (worker == "anime4k-image" || worker == "waifu2x-converter-image") {
            message = tr("Unable to scale the picture.") + " " + diagnostic;
        } else {
            message = tr("Unable to scale the picture: ") + diagnostic;
        }
        Image_ProcessingFailed(row, message);
        return;
    }
    for (const QString &field : {QStringLiteral("warning"), QStringLiteral("audio_warning"),
                                  QStringLiteral("recovery_notice")}) {
        const QString message = data.value(field).toString();
        if (!message.isEmpty()) emit Send_TextBrowser_NewMessage(message);
    }
    if (phase == 2) {
        const QString cache = data.value("cache_path").toString();
        if (!cache.isEmpty()) emit Send_TextBrowser_NewMessage(tr("Video cache retained at: ") + cache);
        const QString workspace = data.value("recovery_workspace").toString();
        if (!workspace.isEmpty() && workspace != cache)
            emit Send_TextBrowser_NewMessage(tr("Video recovery data retained at: ") + workspace);
        const QString recovery = data.value("recovery").toString();
        if (!recovery.isEmpty())
            emit Send_TextBrowser_NewMessage(tr("Video recovery path reported: ") + recovery);
        for (const QJsonValue &value : data.value("previous_outputs").toArray()) {
            if (value.isString() && !value.toString().isEmpty())
                emit Send_TextBrowser_NewMessage(tr("Previous output path reported: ") + value.toString());
        }
    }
    QString diagnostic = data.value("diagnostic").toString();
    if (diagnostic.isEmpty()) diagnostic = data.value("message").toString();
    if (data.value("code").toString() == QStringLiteral("custom_resolution")) {
        if (worker.startsWith("apng-")) {
            const QStandardItemModel *model = phase == 0 ? Table_model_image : Table_model_gif;
            const QStandardItem *item = model->item(row, 2);
            diagnostic = tr("Unable to inspect APNG or custom resolution: ")
                + (item ? item->text() : QString());
        } else if (phase == 1) {
            diagnostic = tr("Unable to inspect custom resolution: ") + diagnostic;
        }
    }
    if (phase == 2 && QStringList{"caffe", "anime", "anime_device", "gpu", "gpu_none",
                                  "processor", "interpolation", "engine"}.contains(diagnostic)) {
        VideoPlan::Outcome rejection;
        rejection.code = diagnostic;
        diagnostic = VideoPlan::rejection(rejection);
    }
    if (data.value("code").toString() == QStringLiteral("distinct_gpu_ids"))
        diagnostic = tr("Enter distinct numeric Real-CUGAN GPU IDs.");
    if (diagnostic == QStringLiteral("no enabled Real-CUGAN GPU"))
        diagnostic = tr("No Real-CUGAN GPU is enabled.");
    if (!picture && worker.startsWith("apng-") && diagnostic == QStringLiteral("invalid animation engine"))
        diagnostic = tr("The selected APNG engine is unavailable on Linux.");
    else if (!picture && diagnostic == QStringLiteral("The selected APNG engine is unavailable on Linux."))
        diagnostic = tr("The selected APNG engine is unavailable on Linux.");
    else if (!picture && diagnostic.startsWith(QStringLiteral("invalid Converter processor settings:"))) {
        diagnostic = diagnostic.endsWith(QStringLiteral("no_device"))
            ? tr("No Converter processor is enabled.")
            : tr("Invalid Converter processor settings.");
    } else if (!picture && (diagnostic == QStringLiteral("invalid GIF engine settings")
                            || diagnostic == QStringLiteral("Invalid GIF engine settings."))) {
        diagnostic = tr("Invalid GIF engine settings.");
    }
    const QString status = data.value("status").toString();
    const QJsonValue classification = data.value("classification");
    const bool classified = classification.isUndefined()
        || (classification.isObject()
            && classification.toObject().value("success").toBool()
            && classification.toObject().value("status").toString() == status);
    const bool finished = response.value("ok").toBool() && correctEvent && idMatches && !cancelled
        && classified
        && (status == QStringLiteral("Finished")
            || status == QStringLiteral("Finished, original file deleted"))
        && !data.value("output_path").toString().isEmpty();
    if (phase == 2 && cancelled)
        emit Send_TextBrowser_NewMessage(tr("Stop was accepted; see the diagnostic for cleanup and retained data."));
    if (phase == 2 && response.value("ok").toBool() && !finished)
        diagnostic = tr("The video outcome could not be confirmed; inspect the output before retrying.");
    if (phase == 2 && !jobId.isEmpty() && !idMatches)
        diagnostic = tr("Video outcome and cleanup could not be confirmed: ")
            + (diagnostic.isEmpty() ? tr("The backend did not return a terminal result.") : diagnostic);
    if (diagnostic.isEmpty() && !finished) {
        if (worker.startsWith("apng-")) diagnostic = tr("APNG processing failed.");
        else if (phase == 1) diagnostic = tr("GIF processing failed or its outcome could not be confirmed.");
        else if (phase == 2) diagnostic = tr("Video processing failed.");
        else diagnostic = tr("Unable to scale the picture.");
    }
    if (!diagnostic.isEmpty()) {
        if (finished && worker.startsWith("apng-")) {
            const QStandardItemModel *model = phase == 0 ? Table_model_image : Table_model_gif;
            const QStandardItem *item = model->item(row, 2);
            emit Send_TextBrowser_NewMessage(diagnostic + " [" + (item ? item->text() : QString()) + "]");
        } else {
            emit Send_TextBrowser_NewMessage(diagnostic);
        }
    }
    const bool interrupted = cancelled;
    const QString rendered = finished ? status : interrupted ? QStringLiteral("Interrupted")
                                                      : QStringLiteral("Failed");
    if (phase == 0) emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(row, rendered);
    else if (phase == 1) emit Send_Table_gif_ChangeStatus_rowNumInt_statusQString(row, rendered);
    else emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(row, rendered);
    if (!(interrupted && phase == 2)) emit Send_progressbar_Add();
}
