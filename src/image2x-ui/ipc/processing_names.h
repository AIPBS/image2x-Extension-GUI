/*
    Copyright (C) 2026 AIPEAC
    SPDX-License-Identifier: AGPL-3.0-or-later
*/
#ifndef IMAGE2X_PROCESSING_NAMES_H
#define IMAGE2X_PROCESSING_NAMES_H

#include "backend_client.h"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

class ProcessingClipReservation
{
public:
    explicit ProcessingClipReservation(const QString &path) : path_(path) {
        const QStringList parts = QFileInfo(path).fileName().split('_');
        if (parts.size() == 3) owner_ = parts.at(1).toUtf8();
    }
    ~ProcessingClipReservation() {
        // Remove only our marker and an otherwise empty reserved directory.
        if (markerOwned() && entries().size() == 1
            && QFile::remove(QDir(path_).filePath(".image2x-owner"))
            && QDir().rmdir(path_)) return;
        if (QDir(path_).exists())
            qDebug() << "Clip directory retained:" << path_;
    }
    ProcessingClipReservation(const ProcessingClipReservation &) = delete;
    ProcessingClipReservation &operator=(const ProcessingClipReservation &) = delete;
    bool isEmptyReserved(const QString &path) const {
        if (path != path_ || !QDir(path_).exists()) return false;
        if (!markerOwned()) return true;
        return entries().size() == 1;
    }
private:
    QStringList entries() const {
        return QDir(path_).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    }
    bool markerOwned() const {
        if (owner_.isEmpty() || QFileInfo(path_).isSymLink()) return false;
        const QString marker = QDir(path_).filePath(".image2x-owner");
        if (QFileInfo(marker).isSymLink()) return false;
        QFile file(marker);
        return file.open(QIODevice::ReadOnly) && file.readAll() == owner_;
    }
    QString path_;
    QByteArray owner_;
};

inline bool processingImageNames(BackendClient *backend, const QString &input, const QString &source,
                                 int scale, int denoise, bool custom, int width, int height,
                                 QJsonObject *names, bool omitDenoise = false)
{
    if (!backend || !names) return false;
    const QJsonObject response = backend->runRequestBlocking({
        {"type", "file_operation"}, {"id", "image-names"}, {"operation", "image_names"},
        {"path", input}, {"source", source}, {"scale", scale}, {"denoise", omitDenoise ? QJsonValue() : QJsonValue(denoise)},
        {"width", custom ? QJsonValue(width) : QJsonValue()},
        {"height", custom ? QJsonValue(height) : QJsonValue()}
    }, 5000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("event").toString() != "file_operation"
        || !data.value("base_name").isString() || !data.value("extension").isString()
        || !data.value("directory").isString() || !data.value("output").isString()
        || (custom && !data.value("custom_output").isString())) {
        qWarning() << "Unable to plan image file names:" << data.value("message").toString();
        return false;
    }
    *names = data;
    return true;
}

inline bool processingVideoNames(BackendClient *backend, const QString &path, QJsonObject *names)
{
    if (!backend || !names) return false;
    const QJsonObject response = backend->runRequestBlocking({
        {"type", "file_operation"}, {"id", "video-names"}, {"operation", "video_names"}, {"path", path}
    }, 5000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("id").toString() != "video-names"
        || response.value("event").toString() != "file_operation"
        || !data.value("base_name").isString() || !data.value("directory").isString()
        || !data.value("extension").isString() || !data.value("audio").isString()
        || !data.value("split").isString() || !data.value("scaled").isString()
        || !data.value("config").isString() || !data.value("pre").isString()
        || !data.value("vfi_config").isString() || !data.value("vfi_output").isString()
        || !data.value("rtx_output").isString() || !data.value("maxine_output").isString()
        || !data.value("post").isString() || !data.value("marker").isString()
        || !data.value("cfr").isString()
        || data.value("pre").toString().isEmpty() || data.value("post").toString().isEmpty()
        || data.value("marker").toString().isEmpty() || data.value("cfr").toString().isEmpty()
        || data.value("audio").toString().isEmpty() || data.value("split").toString().isEmpty()
        || data.value("scaled").toString().isEmpty() || data.value("config").toString().isEmpty()
        || data.value("vfi_config").toString().isEmpty() || data.value("vfi_output").toString().isEmpty()
        || data.value("rtx_output").toString().isEmpty() || data.value("maxine_output").toString().isEmpty()) {
        qWarning() << "Unable to plan video file names:" << data.value("message").toString();
        return false;
    }
    *names = data;
    return true;
}

inline bool processingVideoOutput(BackendClient *backend, const QString &source,
                                  const QString &dimensions, const QJsonValue &denoise,
                                  QString *output)
{
    if (!backend || !output) return false;
    const QJsonObject response = backend->runRequestBlocking({
        {"type", "file_operation"}, {"id", "video-output-name"},
        {"operation", "video_output_name"}, {"path", source},
        {"dimensions", dimensions}, {"denoise", denoise}
    }, 5000);
    const QJsonValue value = response.value("data").toObject().value("path");
    if (!response.value("ok").toBool() || response.value("id").toString() != "video-output-name"
        || response.value("event").toString() != "file_operation"
        || !value.isString() || value.toString().isEmpty()) return false;
    *output = value.toString();
    return true;
}

inline bool processingVideoClips(BackendClient *backend, const QString &source, const QString &token,
                                 QString *path, QString *name)
{
    if (!backend || !path || !name) return false;
    const QString identity = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QJsonObject request{
        {"type", "file_operation"}, {"id", identity}, {"operation", "video_clip_name"},
        {"path", source}, {"token", token}, {"reservation", identity}
    };
    QJsonObject response;
    for (int attempt = 0; attempt < 2; ++attempt) {
        response = backend->runRequestBlocking(request, 5000);
        if (response.value("id").toString() == identity) break;
    }
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("id").toString() != identity
        || response.value("event").toString() != "file_operation"
        || !data.value("path").isString() || data.value("path").toString().isEmpty()
        || !data.value("name").isString() || data.value("name").toString().isEmpty()) {
        qWarning() << "Unable to plan video clips:" << data.value("message").toString();
        return false;
    }
    *path = data.value("path").toString();
    *name = data.value("name").toString();
    return true;
}
#endif
