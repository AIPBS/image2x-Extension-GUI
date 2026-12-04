#ifndef IMAGE2X_VIDEO_REQUEST_H
#define IMAGE2X_VIDEO_REQUEST_H

#include "backend_client.h"

#include <QJsonObject>
#include <QUuid>
#include <chrono>
#include <functional>
#include <future>

namespace VideoRequest
{
inline QJsonObject run(BackendClient *client, QJsonObject request, int timeoutMs,
                       const std::function<bool()> &stop = {})
{
    if (!client)
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("data"), QJsonObject{
                               {QStringLiteral("message"), QStringLiteral("Rust backend unavailable.")}}}};
    const QString id = QStringLiteral("video-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    request.insert(QStringLiteral("type"), QStringLiteral("video_media"));
    request.insert(QStringLiteral("id"), id);
    request.insert(QStringLiteral("timeout_ms"), timeoutMs);
    if (!stop)
        return client->runRequestBlocking(request, timeoutMs + 5000);

    // The backend owns the media child until the response, even after Stop.
    auto result = std::async(std::launch::async, [client, request, timeoutMs] {
        return client->runRequestBlocking(request, timeoutMs + 5000);
    });
    bool accepted = false;
    while (result.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready)
    {
        if (stop() && !accepted)
            accepted = client->cancelFramesBlocking(id);
    }
    return result.get();
}

inline bool succeeded(const QJsonObject &response)
{
    return response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("video_media_result");
}

inline QJsonObject probe(BackendClient *client, const QString &input)
{
    return run(client, QJsonObject{{QStringLiteral("action"), QStringLiteral("probe")},
                                  {QStringLiteral("input_path"), input}}, 60000);
}

inline QJsonObject policy(BackendClient *client, QJsonObject request)
{
    if (!client)
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("data"), QJsonObject{
                               {QStringLiteral("message"), QStringLiteral("Rust backend unavailable.")}}}};
    request.insert(QStringLiteral("type"), QStringLiteral("video_policy"));
    request.insert(QStringLiteral("id"), QStringLiteral("video-policy-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces)));
    return client->runRequestBlocking(request, 60000);
}

inline bool policySucceeded(const QJsonObject &response)
{
    return response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("video_policy_result");
}

inline QString multiplyFps(BackendClient *client, const QString &fps, int multiple)
{
    const QJsonObject response = policy(client, QJsonObject{
        {QStringLiteral("action"), QStringLiteral("multiply_fps")},
        {QStringLiteral("fps"), fps},
        {QStringLiteral("multiple"), multiple}
    });
    if (!policySucceeded(response)) return QString();
    return response.value(QStringLiteral("data")).toObject().value(QStringLiteral("fps")).toString();
}
}
#endif
