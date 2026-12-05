#ifndef IMAGE2X_MEDIA_PLANNING_REQUEST_H
#define IMAGE2X_MEDIA_PLANNING_REQUEST_H

#include "backend_client.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QUuid>

namespace MediaPlanning
{
// One core decision request; data is empty unless the reply matches its event.
inline QJsonObject run(const BackendClient *client, const QString &type, const QString &event,
                       QJsonObject payload)
{
    if (!client) return {};
    const QString id = QStringLiteral("%1-%2").arg(type,
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    payload.insert(QStringLiteral("type"), type);
    payload.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(payload, 5000);
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != event)
        return QJsonObject{{"message", data.value("message").toString()}};
    return data;
}

inline QJsonObject retryCount(const BackendClient *client, qint64 requested, qint64 forced,
                              QString *diagnostic)
{
    const QJsonObject data = run(client, QStringLiteral("media_retry_count"),
        QStringLiteral("media_retry_count"),
        {{"requested", requested}, {"forced", forced}});
    if (!data.value("retry_count").isDouble()) {
        *diagnostic = data.value("message").toString();
        return {};
    }
    return data;
}

inline QJsonArray videoOutputOptions(const BackendClient *client, const QJsonObject &settings,
                                     QString *diagnostic)
{
    const QJsonObject data = run(client, QStringLiteral("video_output_options"),
        QStringLiteral("video_output_options"), settings);
    if (!data.value("options").isArray()) {
        *diagnostic = data.value("message").toString();
        return {};
    }
    return data.value("options").toArray();
}

inline QJsonObject realcuganOptions(const BackendClient *client, QJsonObject values,
                                    QString *diagnostic)
{
    const QJsonObject data = run(client, QStringLiteral("realcugan_media_options"),
        QStringLiteral("realcugan_media_options"), values);
    if (!data.value("options").isArray() || !data.value("model").isString()) {
        *diagnostic = data.value("message").toString();
        return {};
    }
    return data;
}

inline QJsonObject apngGeometry(const BackendClient *client, qint64 sourceWidth,
                                qint64 sourceHeight, double requestedScale,
                                const QJsonValue &customWidth, const QJsonValue &customHeight,
                                QString *diagnostic)
{
    const QJsonObject data = run(client, QStringLiteral("apng_geometry"),
        QStringLiteral("apng_geometry"),
        {{"source_width", sourceWidth}, {"source_height", sourceHeight},
         {"requested_scale", requestedScale}, {"custom_width", customWidth},
         {"custom_height", customHeight}});
    if (!data.value("scale").isDouble() || !data.value("resize_mode").isString()
        || !data.value("width").isDouble() || !data.value("height").isDouble()) {
        *diagnostic = data.value("message").toString();
        return {};
    }
    return data;
}
}
#endif
