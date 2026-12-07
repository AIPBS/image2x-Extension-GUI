#ifndef IMAGE2X_GIF_ENGINE_SETTINGS_H
#define IMAGE2X_GIF_ENGINE_SETTINGS_H

#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "caffe_settings.h"
#include "engine_identity.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QSpinBox>
#include <QUuid>

namespace GifEngineSettings
{
inline void capture(QWidget *window, const QString &name, QJsonObject *values)
{
    QObject *object = window->findChild<QObject *>(name);
    if (const auto *box = qobject_cast<QComboBox *>(object))
        values->insert(name, QJsonObject{{"index", box->currentIndex()}, {"text", box->currentText()}});
    else if (const auto *box = qobject_cast<QSpinBox *>(object))
        values->insert(name, box->value());
    else if (const auto *box = qobject_cast<QDoubleSpinBox *>(object))
        values->insert(name, box->value());
    else if (const auto *box = qobject_cast<QCheckBox *>(object))
        values->insert(name, box->isChecked());
}

inline void capturePolicy(QWidget *window, const QJsonValue &value, QJsonObject *values)
{
    if (value.isString()) capture(window, value.toString(), values);
    else if (value.isArray()) {
        for (const QJsonValue &child : value.toArray()) capturePolicy(window, child, values);
    } else if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            capturePolicy(window, it.value(), values);
    }
}

// Capture the policy-selected animation widgets on the UI thread.
inline QJsonObject captureWidgets(const Ui::MainWindow *ui, int engineIndex)
{
    const int index = engineIndex < 0 ? ui->comboBox_Engine_GIF->currentIndex() : engineIndex;
    MainWindow *window = qobject_cast<MainWindow *>(ui->comboBox_Engine_GIF->window());
    if (!window) return {};
    const QJsonValue row = window->widgetPolicyTable.value("gif_engines").toObject()
        .value(QString::number(index));
    if (!row.isObject() || row.toObject().isEmpty()) return {};
    QJsonObject widgets;
    capturePolicy(window, row, &widgets);
    const QStringList names{
        "spinBox_ThreadNum_gif_internal", "checkBox_DisableGPU_converter",
        "checkBox_ForceOpenCL_converter", "checkBox_FastMode_Anime4K",
        "checkBox_GPUMode_Anime4K", "comboBox_GPGPUModel_A4k",
        "checkBox_OpenCLParallelIO_A4k", "spinBox_OpenCLCommandQueues_A4k",
        "checkBox_ACNet_Anime4K", "checkBox_HDNMode_Anime4k",
        "spinBox_Passes_Anime4K", "spinBox_PushColorCount_Anime4K",
        "doubleSpinBox_PushColorStrength_Anime4K", "doubleSpinBox_PushGradientStrength_Anime4K",
        "checkBox_EnablePreProcessing_Anime4k", "checkBox_EnablePostProcessing_Anime4k"
    };
    for (const QString &name : names) capture(window, name, &widgets);
    const QStringList filters{"MedianBlur", "MeanBlur", "CASSharping", "GaussianBlurWeak",
        "GaussianBlur", "BilateralFilter", "BilateralFilterFaster"};
    for (const QString &name : filters) {
        capture(window, "checkBox_" + name + "_Pre_Anime4k", &widgets);
        capture(window, "checkBox_" + name + "_Post_Anime4k", &widgets);
    }
    return widgets;
}

inline QJsonObject read(const Ui::MainWindow *ui, int engineIndex,
                        const EngineIdentity::Record &identity,
                        const QJsonObject *deviceChoices = nullptr)
{
    const int index = engineIndex < 0 ? ui->comboBox_Engine_GIF->currentIndex() : engineIndex;
    MainWindow *window = qobject_cast<MainWindow *>(ui->comboBox_Engine_GIF->window());
    if (!window || !window->backendClient) return {};
    const QJsonValue row = window->widgetPolicyTable.value("gif_engines").toObject()
        .value(QString::number(index));
    if (!row.isObject() || row.toObject().isEmpty()) return {};
    const QJsonObject widgets = captureWidgets(ui, index);
    const QJsonObject devices = deviceChoices ? *deviceChoices : CaffeSettings::choices(ui);
    const QString id = QStringLiteral("animation-settings-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = window->backendClient->runRequestBlocking({
        {"type", "animation_settings"}, {"id", id},
        {"request", QJsonObject{{"engine_index", index}, {"engine", identity.engine},
            {"model", identity.model}, {"widgets", widgets},
            {"caffe", devices.value("caffe").toObject().value("settings")},
            {"anime", devices.value("anime").toObject().value("settings")}}}
    }, window->backendClient->requestDeadline(QStringLiteral("animation_settings")));
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("animation_settings"))
        return {};
    return response.value("data").toObject();
}
}
#endif
