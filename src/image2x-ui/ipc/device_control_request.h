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
#include <QTimer>
#include <QUuid>
#include <functional>

namespace DeviceControl
{
inline void verify(BackendClient *client, QObject *owner, const QString &kind,
                   const QString &text, const std::function<void(const QJsonObject &)> &done)
{
    if (!client || !client->isConnected()) {
        done({});
        return;
    }
    const QString id = QStringLiteral("verify-devices-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    auto *timer = new QTimer(owner);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, timer, [client, timer, done] {
        QObject::disconnect(client, nullptr, timer, nullptr);
        done({});
        timer->deleteLater();
    });
    QObject::connect(client, &BackendClient::eventReceived, timer,
        [client, timer, id, done](const QJsonObject &response) {
            if (response.value("id").toString() != id) return;
            QObject::disconnect(client, nullptr, timer, nullptr);
            timer->stop();
            done(response.value("ok").toBool()
                 && response.value("event").toString() == QStringLiteral("verify_devices")
                 && response.value("data").isObject()
                ? response.value("data").toObject() : QJsonObject());
            timer->deleteLater();
        });
    timer->start(client->requestDeadline(QStringLiteral("verify_devices")));
    client->sendRequest({{"type", "verify_devices"}, {"id", id}, {"kind", kind}, {"text", text}});
}

// One device rule request; data is empty when the rule refuses the change.
inline QJsonObject run(const BackendClient *client, QJsonObject payload)
{
    if (!client) return {};
    const QString id = QStringLiteral("device-control-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    payload.insert(QStringLiteral("type"), QStringLiteral("device_control"));
    payload.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(
        payload, client->requestDeadline(QStringLiteral("device_control")));
    if (response.value("id").toString() != id || !response.value("ok").toBool())
        return {};
    return response.value("data").toObject();
}

// The core owns the multi-GPU enable rules and the engine version constraint.
// Converter processors use their own notices, so the toggle says which it is.
inline QJsonObject multiGpu(const BackendClient *client, bool checked, const QJsonArray &devices,
                            const QJsonValue &versionIndex = QJsonValue(),
                            bool processor = false)
{
    return run(client, {{"action", "multi_gpu"}, {"checked", checked}, {"devices", devices},
                        {"version_index", versionIndex}, {"processor", processor}});
}

inline QJsonObject enable(const BackendClient *client, const QJsonArray &devices, int index,
                          bool checked, bool processor = false)
{
    return run(client, {{"action", "enable"}, {"devices", devices}, {"index", index},
                        {"checked", checked}, {"processor", processor}});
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
    } else if (notice == QStringLiteral("no_processors")) {
        title = QCoreApplication::translate("MainWindow", "Notification");
        text = QCoreApplication::translate("MainWindow",
            "Please dump processor list before enable Multi-Processor.");
    } else if (notice == QStringLiteral("too_few_devices")) {
        title = QCoreApplication::translate("MainWindow", "Error");
        text = QCoreApplication::translate("MainWindow",
            "Insufficient number of available GPUs.");
        icon = QMessageBox::Warning;
    } else if (notice == QStringLiteral("too_few_processors")) {
        title = QCoreApplication::translate("MainWindow", "Error");
        text = QCoreApplication::translate("MainWindow",
            "Insufficient number of available Processors.");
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
    } else if (notice == QStringLiteral("minimum_processors")) {
        title = QCoreApplication::translate("MainWindow", "Warning");
        text = QCoreApplication::translate("MainWindow",
            "At least 2 Processors need to be enabled !!");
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
        {"type", "anime4k_devices"}, {"id", id}, {"text", text}},
        client->requestDeadline(QStringLiteral("anime4k_devices")));
    if (response.value("id").toString() != id || !response.value("ok").toBool())
        return {};
    return response.value("data").toObject();
}

inline QJsonArray platforms(const BackendClient *client, const QString &text)
{
    return parse(client, text).value("devices").toArray();
}
}
#endif
