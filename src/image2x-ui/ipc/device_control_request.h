#ifndef IMAGE2X_DEVICE_CONTROL_REQUEST_H
#define IMAGE2X_DEVICE_CONTROL_REQUEST_H

#include "backend_client.h"
#include <QAbstractButton>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QMessageBox>
#include <QString>
#include <QUuid>

namespace DeviceControl
{
// One device rule request; data is empty unless the reply matches its event.
inline QJsonObject run(const BackendClient *client, QJsonObject payload)
{
    if (!client) return {};
    const QString id = QStringLiteral("device-control-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    payload.insert(QStringLiteral("type"), QStringLiteral("device_control"));
    payload.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(payload, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("device_control")
        || !data.value("devices").isArray() || !data.value("notice").isString())
        return {};
    return data;
}

// The core owns the multi-GPU enable rules and the engine version constraint.
inline QJsonObject multiGpu(const BackendClient *client, bool checked, const QJsonArray &devices,
                            const QJsonValue &versionIndex = QJsonValue())
{
    return run(client, {{"action", "multi_gpu"}, {"checked", checked}, {"devices", devices},
                        {"version_index", versionIndex}});
}

inline QJsonObject enable(const BackendClient *client, const QJsonArray &devices, int index,
                          bool checked)
{
    return run(client, {{"action", "enable"}, {"devices", devices}, {"index", index},
                        {"checked", checked}});
}

// Converter rows become numeric IDs, or the rule reports why they cannot.
inline QJsonObject converter(const BackendClient *client, const QJsonArray &devices)
{
    return run(client, {{"action", "converter"}, {"devices", devices}});
}

// Widget device rows keep the shape the engine lists already use.
inline QList<QMap<QString, QString>> rows(const QJsonObject &control)
{
    QList<QMap<QString, QString>> rows;
    for (const QJsonValue &value : control.value("devices").toArray()) {
        const QJsonObject device = value.toObject();
        rows.append(QMap<QString, QString>{
            {QStringLiteral("ID"), device.value("id").toString()},
            {QStringLiteral("TileSize"), device.value("tile").toString()},
            {QStringLiteral("isEnabled"), device.value("enabled").toBool()
                ? QStringLiteral("true") : QStringLiteral("false")}});
    }
    return rows;
}

inline void applyToggle(const QJsonObject &control, QAbstractButton *button)
{
    if (control.value("revert").toBool()) button->setChecked(false);
}

inline void applyDevice(const QJsonObject &control, int index, QAbstractButton *button)
{
    const QJsonArray devices = control.value("devices").toArray();
    if (index < 0 || index >= devices.size()) return;
    button->setChecked(devices.at(index).toObject().value("enabled").toBool());
}

// The rule names stay untranslated; the message shown for each one does not.
inline void showNotice(const QJsonObject &control)
{
    const QString notice = control.value("notice").toString();
    QString title, text;
    QMessageBox::Icon icon = QMessageBox::Information;
    if (notice == QStringLiteral("no_devices")) {
        title = QCoreApplication::translate("MainWindow", "Notification");
        text = QCoreApplication::translate("MainWindow",
            "Please detect available GPU ID before enable Multi-GPU.");
    } else if (notice == QStringLiteral("too_few_devices")) {
        title = QCoreApplication::translate("MainWindow", "Error");
        text = QCoreApplication::translate("MainWindow",
            "Insufficient number of available GPUs.");
        icon = QMessageBox::Warning;
    } else if (notice == QStringLiteral("old_version")) {
        title = QCoreApplication::translate("MainWindow", "Warning");
        text = QCoreApplication::translate("MainWindow",
            "Old versions of Waifu2x-NCNN-Vulkan doesn't support Multi-GPUs when processing Video and GIF.");
        icon = QMessageBox::Warning;
    } else if (notice == QStringLiteral("minimum_devices")) {
        title = QCoreApplication::translate("MainWindow", "Warning");
        text = QCoreApplication::translate("MainWindow", "At least 2 GPUs need to be enabled !!");
        icon = QMessageBox::Warning;
    } else {
        return;
    }
    QMessageBox *message = new QMessageBox();
    message->setWindowTitle(title);
    message->setText(text);
    message->setIcon(icon);
    message->setModal(true);
    message->show();
}
}

namespace Anime4kDevices
{
// Editor cleanup, verification rows and per-pass devices come from one rule.
inline QJsonObject parse(const BackendClient *client, const QString &text)
{
    if (!client) return {};
    const QString id = QStringLiteral("anime4k-devices-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = client->runRequestBlocking({
        {"type", "anime4k_devices"}, {"id", id}, {"text", text}}, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("anime4k_devices")
        || !data.value("normalized").isString() || !data.value("entries").isArray()
        || !data.value("devices").isArray())
        return {};
    return data;
}

inline QJsonArray platforms(const BackendClient *client, const QString &text)
{
    return parse(client, text).value("devices").toArray();
}
}
#endif
