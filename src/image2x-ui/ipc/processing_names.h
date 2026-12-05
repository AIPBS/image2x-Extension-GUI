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

#endif
