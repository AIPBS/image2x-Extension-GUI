#ifndef IMAGE2X_MEDIA_PLANNING_REQUEST_H
#define IMAGE2X_MEDIA_PLANNING_REQUEST_H

#include "backend_client.h"
#include <QJsonObject>
#include <QUuid>

namespace MediaPlanning
{
// One core decision request. The reply either carries the whole decision or the
// reason it was refused, so the caller only has to look at the message.
inline QJsonObject run(const BackendClient *client, const QString &type,
                       QJsonObject payload, QString *diagnostic = nullptr)
{
    if (!client) return {};
    const QString id = QStringLiteral("%1-%2").arg(type,
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    payload.insert(QStringLiteral("type"), type);
    payload.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(
        payload, client->requestDeadline(type));
    if (!response.value("ok").toBool()) {
        if (diagnostic)
            *diagnostic = response.value("data").toObject().value("message").toString();
        return {};
    }
    return response.value("data").toObject();
}

inline QJsonObject retryCount(const BackendClient *client, qint64 requested, qint64 forced,
                              QString *diagnostic)
{
    return run(client, QStringLiteral("media_retry_count"),
        {{"requested", requested}, {"forced", forced}}, diagnostic);
}

inline QJsonObject realcuganOptions(const BackendClient *client, QJsonObject values,
                                    QString *diagnostic)
{
    return run(client, QStringLiteral("realcugan_media_options"), values, diagnostic);
}

// Engine, denoise source and resize mode for one GIF or APNG job.
inline QJsonObject gifPlan(const BackendClient *client, QJsonObject values)
{
    return run(client, QStringLiteral("gif_plan"), values);
}

// The Caffe style owns its model list; the core rejects an invalid selection.
inline QJsonObject caffeSelection(const BackendClient *client, QJsonObject values)
{
    return run(client, QStringLiteral("caffe_selection"), values);
}

inline QJsonObject apngGeometry(const BackendClient *client, qint64 sourceWidth,
                                qint64 sourceHeight, double requestedScale,
                                const QJsonValue &customWidth, const QJsonValue &customHeight,
                                QString *diagnostic)
{
    return run(client, QStringLiteral("apng_geometry"),
        {{"source_width", sourceWidth}, {"source_height", sourceHeight},
         {"requested_scale", requestedScale}, {"custom_width", customWidth},
         {"custom_height", customHeight}}, diagnostic);
}
}
#endif
