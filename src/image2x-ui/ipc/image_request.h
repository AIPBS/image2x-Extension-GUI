#ifndef IMAGE2X_IMAGE_REQUEST_H
#define IMAGE2X_IMAGE_REQUEST_H
#include "backend_client.h"
#include "cancellable_request.h"
#include <QDebug>
#include <QUuid>
#include <chrono>
#include <functional>
#include <future>

namespace ImageRequest {
inline QJsonObject run(BackendClient *client, QJsonObject request, const std::function<bool()> &stop = {})
{
    if (!client) return {};
    const QString id = QStringLiteral("image-media-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    request.insert(QStringLiteral("type"), QStringLiteral("image_media"));
    request.insert(QStringLiteral("id"), id);
    const QJsonObject response = CancellableRequest::run(
        client, request, client->requestDeadline(QStringLiteral("image_media")), id, stop);
    if (!response.value(QStringLiteral("ok")).toBool())
        qWarning().noquote() << "Image processing:" << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
    return response;
}
inline QJsonObject inspect(BackendClient *client, const QString &path)
{
    return run(client, {{"action", "inspect"}, {"input_path", path}});
}
}
#endif
