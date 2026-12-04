/*
    Copyright (C) 2026 AIPEAC
    SPDX-License-Identifier: AGPL-3.0-or-later
*/
#ifndef IMAGE2X_PROCESSING_NAMES_H
#define IMAGE2X_PROCESSING_NAMES_H

#include "backend_client.h"
#include <QDebug>

inline bool processingImageNames(BackendClient *backend, const QString &input, const QString &source,
                                 int scale, int denoise, bool custom, int width, int height,
                                 QJsonObject *names)
{
    if (!backend || !names) return false;
    const QJsonObject response = backend->runRequestBlocking({
        {"type", "file_operation"}, {"id", "image-names"}, {"operation", "image_names"},
        {"path", input}, {"source", source}, {"scale", scale}, {"denoise", denoise},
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
