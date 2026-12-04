#ifndef IMAGE2X_IMAGE_REQUEST_H
#define IMAGE2X_IMAGE_REQUEST_H
#include "backend_client.h"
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
    auto future = std::async(std::launch::async, [client, request] { return client->runRequestBlocking(request, 3605000); });
    bool cancelled = false;
    while (future.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready)
        if (stop && stop() && !cancelled) cancelled = client->cancelFramesBlocking(id);
    const QJsonObject response = future.get();
    if (!response.value(QStringLiteral("ok")).toBool())
        qWarning().noquote() << "Image processing:" << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
    return response;
}
inline QString aspect(Qt::AspectRatioMode mode)
{
    return mode == Qt::IgnoreAspectRatio ? QStringLiteral("ignore")
        : mode == Qt::KeepAspectRatio ? QStringLiteral("fit") : QStringLiteral("expand");
}
inline QJsonObject inspect(BackendClient *client, const QString &path)
{
    return run(client, {{"action", "inspect"}, {"input_path", path}});
}
inline std::optional<bool> alpha(BackendClient *client, const QString &path)
{
    const QJsonObject result = inspect(client, path);
    const QJsonValue value = result.value("data").toObject().value("alpha");
    if (!result.value("ok").toBool()
        || result.value("event").toString() != QStringLiteral("image_media_result")
        || !value.isBool())
        return std::nullopt;
    return value.toBool();
}
inline std::optional<bool> alphaLost(BackendClient *client, const QString &source,
                                     const QString &output)
{
    const auto original = alpha(client, source);
    if (!original) return std::nullopt;
    if (!*original) return false;
    const auto result = alpha(client, output);
    if (!result) return std::nullopt;
    return !*result;
}
inline bool resize(BackendClient *client, const QString &input, const QString &output,
                   int width, int height, Qt::AspectRatioMode mode)
{
    return run(client, {{"action", "resize"}, {"input_path", input}, {"output_path", output},
                        {"width", width}, {"height", height}, {"aspect", aspect(mode)}}).value("ok").toBool();
}
inline bool publish(BackendClient *client, const QString &input, const QString &output, const QString &original)
{
    return run(client, {{"action", "publish"}, {"input_path", input}, {"output_path", output},
                        {"original_path", original}}).value("ok").toBool();
}

}
#endif
