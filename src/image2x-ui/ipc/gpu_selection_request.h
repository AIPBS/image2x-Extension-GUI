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
    }, 3000);
    const QJsonObject data = response.value("data").toObject();
    const QJsonValue tile = data.value("tile");
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("animation_gpu_selection")
        || data.value("gpu").toString().isEmpty() || !tile.isDouble() || tile.toDouble() < 0) {
        *error = data.value("message").toString();
        if (error->isEmpty()) *error = QStringLiteral("GPU selection failed.");
        return false;
    }
    *selected = data;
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

// Anime4K devices are written as "platform,device" pairs; a malformed pair
// falls back to platform 0 and device 0.
inline QJsonArray anime4kDevices(const QString &configured)
{
    QStringList entries = configured.trimmed().remove(" ").remove(QStringLiteral("　"))
        .split(':', Qt::SkipEmptyParts);
    entries.removeDuplicates();
    entries.removeAll(QString());
    QJsonArray devices;
    for (const QString &entry : entries) {
        QStringList pair = entry.split(',');
        pair.removeAll(QString());
        const bool valid = pair.size() == 2;
        devices.append(QJsonObject{
            {"id", valid ? pair.at(0).trimmed() : QStringLiteral("0")},
            {"tile", valid ? pair.at(1).trimmed() : QStringLiteral("0")},
            {"enabled", true}});
    }
    return devices;
}
}
#endif
