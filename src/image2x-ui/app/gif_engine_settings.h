#ifndef IMAGE2X_GIF_ENGINE_SETTINGS_H
#define IMAGE2X_GIF_ENGINE_SETTINGS_H

#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "caffe_settings.h"
#include "engine_identity.h"
#include <QCheckBox>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QSpinBox>

namespace GifEngineSettings
{
// The widget policy is one cached table on the owning window; a job reads the
// row for its selector and never asks the backend again.
inline QJsonObject policyRow(const Ui::MainWindow *ui, int index)
{
    if (!ui || !ui->comboBox_Engine_GIF) return {};
    MainWindow *window = qobject_cast<MainWindow *>(ui->comboBox_Engine_GIF->window());
    if (!window) return {};
    return window->widgetPolicyTable.value(QStringLiteral("gif_engines")).toObject()
        .value(QString::number(index)).toObject();
}

inline QWidget *owner(const Ui::MainWindow *ui)
{
    return ui->comboBox_Engine_GIF->window();
}

inline QComboBox *combo(const Ui::MainWindow *ui, const QString &name)
{
    return name.isEmpty() ? nullptr : owner(ui)->findChild<QComboBox *>(name);
}

inline QSpinBox *spin(const Ui::MainWindow *ui, const QString &name)
{
    return name.isEmpty() ? nullptr : owner(ui)->findChild<QSpinBox *>(name);
}

inline QCheckBox *check(const Ui::MainWindow *ui, const QString &name)
{
    return name.isEmpty() ? nullptr : owner(ui)->findChild<QCheckBox *>(name);
}

// The table or text entry the selector widget chooses, with its fallback.
inline QString selectedKey(const Ui::MainWindow *ui, const QJsonObject &model,
                           const QJsonObject &entries)
{
    const QString select = model.value(QStringLiteral("select_widget")).toString();
    if (select.isEmpty()) return QStringLiteral("0");
    QComboBox *box = combo(ui, select);
    const QString key = QString::number(box ? box->currentIndex() : 0);
    if (entries.contains(key)) return key;
    const QStringList keys = entries.keys();
    if (keys.isEmpty()) return QString();
    const bool last = model.value(QStringLiteral("select_fallback")).toString()
        == QStringLiteral("last");
    return last ? keys.last() : keys.first();
}

inline bool rowModel(const Ui::MainWindow *ui, const EngineIdentity::Record &identity,
                     const QJsonObject &model, QString *result)
{
    const QString kind = model.value(QStringLiteral("kind")).toString();
    if (kind == QStringLiteral("identity")) {
        *result = identity.model;
        return true;
    }
    if (kind == QStringLiteral("text")) {
        const QJsonObject widgets = model.value(QStringLiteral("text_widgets")).toObject();
        const QString name = widgets.value(selectedKey(ui, model, widgets)).toString();
        QComboBox *box = combo(ui, name);
        *result = box ? box->currentText() : QString();
        return true;
    }
    if (kind != QStringLiteral("table")) return false;
    const QJsonObject tables = model.value(QStringLiteral("tables")).toObject();
    const QString key = selectedKey(ui, model, tables);
    if (key.isEmpty()) return false;
    QString indexName = model.value(QStringLiteral("index_widget")).toString();
    if (indexName.isEmpty())
        indexName = model.value(QStringLiteral("index_widgets")).toObject().value(key).toString();
    const QJsonArray models = tables.value(key).toArray();
    QComboBox *box = combo(ui, indexName);
    const int index = box ? box->currentIndex() : 0;
    if (index >= 0 && index < models.size()) {
        *result = models.at(index).toString();
        return true;
    }
    if (model.value(QStringLiteral("index_fallback")).toString() == QStringLiteral("last")
        && !models.isEmpty()) {
        *result = models.last().toString();
        return true;
    }
    return false;
}

inline QString fieldText(const Ui::MainWindow *ui, const QJsonValue &field,
                         const QString &fallback)
{
    if (field.isUndefined()) return fallback;
    const QJsonObject entry = field.toObject();
    const QString name = entry.value(QStringLiteral("widget")).toString();
    if (name.isEmpty()) return entry.value(QStringLiteral("value")).toString(fallback);
    QComboBox *box = combo(ui, name);
    return box ? box->currentText() : fallback;
}

inline int fieldNumber(const Ui::MainWindow *ui, const QJsonValue &field, int fallback)
{
    if (field.isUndefined()) return fallback;
    const QJsonObject entry = field.toObject();
    const QString name = entry.value(QStringLiteral("widget")).toString();
    if (name.isEmpty()) return entry.value(QStringLiteral("value")).toInt(fallback);
    QSpinBox *box = spin(ui, name);
    return box ? box->value() : fallback;
}

inline bool fieldChecked(const Ui::MainWindow *ui, const QJsonValue &field, bool fallback)
{
    if (field.isUndefined()) return fallback;
    const QJsonObject entry = field.toObject();
    const QString name = entry.value(QStringLiteral("widget")).toString();
    if (name.isEmpty()) return entry.value(QStringLiteral("value")).toBool(fallback);
    QCheckBox *box = check(ui, name);
    return box ? box->isChecked() : fallback;
}

// A toggle row, optionally gated by another control.
inline bool fieldMulti(const Ui::MainWindow *ui, const QJsonValue &field)
{
    if (field.isUndefined()) return false;
    const QJsonObject entry = field.toObject();
    const QString name = entry.value(QStringLiteral("widget")).toString();
    if (name.isEmpty()) return entry.value(QStringLiteral("value")).toBool();
    QCheckBox *box = check(ui, name);
    if (!box || !box->isChecked()) return false;
    const QJsonObject requirements = entry.value(QStringLiteral("requires")).toObject();
    if (requirements.isEmpty()) return true;
    const QString required = requirements.value(QStringLiteral("widget")).toString();
    if (!requirements.contains(QStringLiteral("value")))
        return check(ui, required) && check(ui, required)->isChecked();
    QComboBox *version = combo(ui, required);
    return version && version->currentIndex() == requirements.value(QStringLiteral("value")).toInt();
}

// The converter row validates its processor and adds its own settings block.
inline bool converterSettings(const Ui::MainWindow *ui, const QString &gpu, int tile, bool tta,
                              QJsonObject *settings)
{
    bool valid = false;
    const uint processor = gpu.toUInt(&valid);
    if (gpu != QStringLiteral("auto") && !valid) return false;
    settings->insert(QStringLiteral("converter"), QJsonObject{
        {"processor", gpu == QStringLiteral("auto") ? QJsonValue() : QJsonValue(double(processor))},
        {"block_size", tile}, {"tta", tta},
        {"disable_gpu", ui->checkBox_DisableGPU_converter->isChecked()},
        {"force_opencl", ui->checkBox_ForceOpenCL_converter->isChecked()}});
    return true;
}

// The Anime4K row validates its device list and adds its filter settings.
inline bool animeSettings(const Ui::MainWindow *ui, bool multi, QJsonObject *settings)
{
    if (multi) {
        QString text = ui->lineEdit_GPUs_Anime4k->text().trimmed();
        text.remove(" ").remove(QStringLiteral("　"));
        const QStringList raw = text.split(':', Qt::SkipEmptyParts);
        if (raw.isEmpty()) return false;
        for (const QString &entry : raw) {
            QStringList pair = entry.split(',');
            pair.removeAll(QString());
            bool platformOk = false, deviceOk = false;
            if (pair.size() != 2) return false;
            pair.at(0).toUInt(&platformOk);
            pair.at(1).toUInt(&deviceOk);
            if (!platformOk || !deviceOk) return false;
        }
        QStringList entries = raw;
        entries.removeDuplicates();
        QJsonArray devices;
        for (const QString &entry : entries) {
            const QStringList pair = entry.split(',');
            devices.append(QJsonObject{{"id", QString::number(pair.at(0).toUInt())},
                {"tile", double(pair.at(1).toUInt())}});
        }
        settings->insert(QStringLiteral("devices"), devices);
        settings->insert(QStringLiteral("gpu_on_demand"), false);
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
    settings->insert(QStringLiteral("anime"), QJsonObject{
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
    return true;
}

inline QJsonObject read(const Ui::MainWindow *ui, int engineIndex,
                        const EngineIdentity::Record &identity)
{
    const int index = engineIndex < 0 ? ui->comboBox_Engine_GIF->currentIndex() : engineIndex;
    const QJsonObject row = policyRow(ui, index);
    if (row.isEmpty()) return {};
    QString model;
    if (!rowModel(ui, identity, row.value(QStringLiteral("model")).toObject(), &model)) return {};
    const QString gpu = fieldText(ui, row.value(QStringLiteral("gpu")), QString());
    const int tile = fieldNumber(ui, row.value(QStringLiteral("tile")), 0);
    const bool tta = fieldChecked(ui, row.value(QStringLiteral("tta")), false);
    const bool multi = fieldMulti(ui, row.value(QStringLiteral("multi")));
    const QString alwaysName = row.value(QStringLiteral("always_use_2x")).toString();
    QCheckBox *alwaysUse2x = check(ui, alwaysName);
    const int count = ui->spinBox_ThreadNum_gif_internal->value();
    QJsonObject settings{{"engine", identity.engine}, {"model", model}, {"gpu", gpu.isEmpty() || gpu == "auto" ? QJsonValue() : QJsonValue(gpu)},
        {"tile", tile}, {"tta", tta}, {"gpu_on_demand", multi},
        {"threads", QString("%1:%1:%1").arg(count)},
        {"caffe", QJsonValue()},
        {"always_use_2x", alwaysUse2x && alwaysUse2x->isChecked()}};
    const QString block = row.value(QStringLiteral("block")).toString();
    if (block == QStringLiteral("converter")
        && !converterSettings(ui, gpu, tile, tta, &settings)) return {};
    if (block == QStringLiteral("caffe")) {
        const QJsonObject caffe = CaffeSettings::read(ui);
        if (caffe.isEmpty()) return {};
        settings.insert(QStringLiteral("caffe"), caffe);
    }
    if (block == QStringLiteral("anime4k") && !animeSettings(ui, multi, &settings)) return {};
    return settings;
}
}
#endif
