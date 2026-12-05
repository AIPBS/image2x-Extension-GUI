#ifndef IMAGE2X_GPU_SELECTION_REQUEST_H
#define IMAGE2X_GPU_SELECTION_REQUEST_H

#include "backend_client.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QUuid>

namespace GpuSelection
{
// The core keeps one round-robin cursor per engine and skips disabled devices.
inline bool next(const BackendClient *client, const QString &engine, const QJsonArray &devices,
                 QJsonObject *selected, QString *error)
{
    *selected = QJsonObject();
    if (!client) {
        *error = QStringLiteral("GPU selection backend is unavailable.");
        return false;
    }
    const QString id = QStringLiteral("gpu-selection-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = client->runRequestBlocking({
        {"type", "animation_gpu_selection"}, {"id", id}, {"engine", engine}, {"gpus", devices}
    }, client->requestDeadline(QStringLiteral("animation_gpu_selection")));
    if (response.value("id").toString() != id || !response.value("ok").toBool()) {
        *error = response.value("data").toObject().value("message").toString();
        return false;
    }
    *selected = response.value("data").toObject();
    return true;
}

inline bool next(const BackendClient *client, const QString &engine, const QJsonArray &devices,
                 QString *gpu, QString *tile, QString *error)
{
    QJsonObject selected;
    if (!next(client, engine, devices, &selected, error)) return false;
    *gpu = selected.value("gpu").toString();
    *tile = QString::number(qint64(selected.value("tile").toDouble()));
    return true;
}

// Widget device rows become the engine's selection input.
inline QJsonArray devices(const QList<QMap<QString, QString>> &entries)
{
    QJsonArray devices;
    for (const auto &entry : entries) {
        devices.append(QJsonObject{{"id", entry.value("ID")},
            {"tile", entry.value("TileSize")},
            {"enabled", entry.value("isEnabled") == QStringLiteral("true")}});
    }
    return devices;
}
}
#endif
