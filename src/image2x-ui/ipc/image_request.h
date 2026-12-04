#ifndef IMAGE2X_IMAGE_REQUEST_H
#define IMAGE2X_IMAGE_REQUEST_H
#include "backend_client.h"
#include "cancellable_request.h"
#include <QDebug>
#include <QUuid>
#include <chrono>
#include <functional>
#include <future>
#include <optional>

namespace ImageRequest {
inline QJsonObject run(BackendClient *client, QJsonObject request, const std::function<bool()> &stop = {})
{
    if (!client) return {};
    const QString id = QStringLiteral("image-media-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    request.insert(QStringLiteral("type"), QStringLiteral("image_media"));
    request.insert(QStringLiteral("id"), id);
    const QJsonObject response = CancellableRequest::run(client, request, 3605000, id, stop);
    if (!response.value(QStringLiteral("ok")).toBool())
        qWarning().noquote() << "Image processing:" << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
    return response;
}
inline QJsonObject inspect(BackendClient *client, const QString &path)
{
    return run(client, {{"action", "inspect"}, {"input_path", path}});
}
inline std::optional<bool> alphaLost(BackendClient *client, const QString &source,
                                     const QString &output)
{
    const QJsonObject result = run(client, {{"action", "check_alpha_loss"},
        {"original_path", source}, {"output_path", output}});
    const QJsonValue value = result.value("data").toObject().value("alpha_lost");
    if (!result.value("ok").toBool()
        || result.value("event").toString() != QStringLiteral("image_media_result")
        || !value.isBool())
        return std::nullopt;
    return value.toBool();
}
inline bool resize(BackendClient *client, const QString &input, const QString &output,
                   int width, int height, const QString &mode)
{
    return run(client, {{"action", "resize"}, {"input_path", input}, {"output_path", output},
                        {"width", width}, {"height", height}, {"aspect", mode}}).value("ok").toBool();
}
inline bool publish(BackendClient *client, const QString &input, const QString &output, const QString &original)
{
    return run(client, {{"action", "publish"}, {"input_path", input}, {"output_path", output},
                        {"original_path", original}}).value("ok").toBool();
}

}
#endif
