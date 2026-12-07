#ifndef IMAGE2X_QUEUE_STARTUP_H
#define IMAGE2X_QUEUE_STARTUP_H

#include "backend_client.h"
#include "cancellable_request.h"
#include "gif_engine_settings.h"
#include "ui_mainwindow.h"
#include "video_plan_request.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QFutureWatcher>
#include <QStandardItemModel>
#include <QUuid>
#include <QtConcurrent>
#include <atomic>
#include <functional>
#include <memory>

// The caller captures every input on the UI thread before running this worker.
namespace QueueStartup
{
inline QJsonObject capture(MainWindow *window, const Ui::MainWindow *ui,
                           const QList<QStandardItemModel *> &models)
{
    QJsonArray statuses, counts, paths, imageRows, gifRows;
    for (int phase = 0; phase < models.size(); ++phase) {
        const QStandardItemModel *model = models.at(phase);
        QJsonArray phasePaths;
        counts.append(model->rowCount());
        for (int row = 0; row < model->rowCount(); ++row) {
            const QStandardItem *item = model->item(row, 2);
            const QString path = item ? item->text() : QString();
            statuses.append(model->index(row, 1).data().toString());
            phasePaths.append(path);
            if (phase == 0) imageRows.append(QJsonObject{{"path", path}, {"present", item != nullptr}});
            else if (phase == 1) gifRows.append(QJsonObject{{"path", path}});
        }
        paths.append(phasePaths);
    }
    const int index = ui->comboBox_Engine_GIF->currentIndex();
    const QJsonValue animationRow =
        window->widgetPolicyTable.value("gif_engines").toObject().value(QString::number(index));
    const QJsonObject widgets = GifEngineSettings::captureWidgets(ui, index);
    const QJsonObject deviceChoices = CaffeSettings::capture(ui);
    const auto selection = [ui](int engine) {
        return QJsonObject{{"engine_index", engine},
            {"waifu2x_variant", ui->comboBox_model_vulkan->currentIndex()},
            {"waifu2x_style", ui->comboBox_ImageStyle->currentIndex()},
            {"realsr_model", ui->comboBox_Model_RealsrNCNNVulkan->currentIndex()},
            {"realesrgan_style", ui->comboBox_ImageStyle_RealESRGAN->currentIndex()},
            {"realesrgan_2d", ui->comboBox_Model_2D_RealESRGAN->currentIndex()},
            {"realesrgan_3d", ui->comboBox_Model_3D_RealESRGAN->currentIndex()},
            {"realesrgan_2d_text", ui->comboBox_Model_2D_RealESRGAN->currentText()},
            {"realesrgan_3d_text", ui->comboBox_Model_3D_RealESRGAN->currentText()},
            {"realcugan_variant", ui->comboBox_ModelVariant_RealCUGAN->currentIndex()},
            {"realcugan_variant_text", ui->comboBox_ModelVariant_RealCUGAN->currentText()},
            {"realcugan_scale", qRound(ui->doubleSpinBox_ScaleRatio_image->value())},
            {"realcugan_denoise", ui->comboBox_Denoise_RealCUGAN->currentText()}};
    };
    BackendClient *backend = window->backendClient;
    return {
        {"queue", QJsonObject{{"limit", ui->spinBox_ThreadNum_image->value()},
            {"statuses", statuses}, {"phase_counts", counts}, {"paths", paths},
            {"reprocess_finished", ui->checkBox_ReProcFinFiles->isChecked()},
            {"output", QJsonObject{{"enabled", ui->checkBox_OutPath_isEnabled->isChecked()},
                                   {"path", ui->lineEdit_outputPath->text()}}},
            {"preparation", QJsonObject{
                {"auto_skip", ui->checkBox_AutoSkip_CustomRes->isChecked()},
                {"video_only", ui->checkBox_FrameInterpolationOnly_Video->isChecked()},
                {"video_ratio", ui->doubleSpinBox_ScaleRatio_video->value()},
                {"video_segment", ui->checkBox_ProcessVideoBySegment->isChecked()},
                {"image_engine", ui->comboBox_Engine_Image->currentIndex()},
                {"video_engine", ui->comboBox_Engine_Video->currentIndex()}}}}},
        {"animation", QJsonObject{{"index", index}, {"widgets", widgets},
            {"row_available", animationRow.isObject() && !animationRow.toObject().isEmpty()},
            {"device_choices", deviceChoices}}},
        {"interpolation", VideoPlan::interpolationValues(ui)},
        {"runtime", QJsonObject{
            {"capabilities", QJsonArray::fromStringList(backend->capabilityList())},
            {"has_runtime_records", backend->hasRuntimeRecords()},
            {"has_model_records", backend->hasModelRecords()},
            {"snapshot_ready", backend->runtimeSnapshotReady()},
            {"gif", QJsonObject{}},
            {"video", QJsonObject{
                {"interpolation_enabled", ui->groupBox_FrameInterpolation->isChecked()},
                {"interpolation_only", ui->checkBox_FrameInterpolationOnly_Video->isChecked()},
                {"selection", selection(ui->comboBox_Engine_Video->currentIndex())}}},
            {"image", QJsonObject{{"selection", selection(ui->comboBox_Engine_Image->currentIndex())}}}}},
        {"image_rows", imageRows}, {"gif_rows", gifRows}
    };
}

// The owner retains the future and stop flag until the worker has returned.
inline QFuture<QJsonObject> begin(BackendClient *backend, QJsonObject inputs, QString queueId,
                                  std::shared_ptr<std::atomic_bool> stop)
{
    return QtConcurrent::run([backend, inputs, queueId, stop] {
        if (!backend || (stop && stop->load())) return QJsonObject{{"cancelled", true}};
        const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool accepted = false;
        const QJsonObject response = CancellableRequest::run(backend, {
            {"type", "queue_startup"}, {"id", id}, {"queue_id", queueId}, {"snapshot", inputs}
        }, backend->requestDeadline("queue_startup"), id,
            [stop] { return stop && stop->load(); }, nullptr, &accepted, {}, stop.get());
        if (accepted) return QJsonObject{{"cancelled", true}};
        if (!response.value("ok").toBool() || response.value("id").toString() != id
            || response.value("event").toString() != "queue_startup")
            return QJsonObject{{"error", response.value("data").toObject().value("message")}};
        return response.value("data").toObject();
    });
}

inline void begin(QFutureWatcher<QJsonObject> *watcher, QObject *owner,
                  BackendClient *backend, QJsonObject inputs, std::shared_ptr<std::atomic_bool> stop,
                  const QString &queueId,
                  const std::function<void(const QJsonObject &)> &complete)
{
    const auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = QObject::connect(watcher, &QFutureWatcher<QJsonObject>::finished, owner,
                     [watcher, complete, connection] {
                         QObject::disconnect(*connection);
                         complete(watcher->result());
                     });
    watcher->setFuture(begin(backend, inputs, queueId, stop));
}
}

#endif
