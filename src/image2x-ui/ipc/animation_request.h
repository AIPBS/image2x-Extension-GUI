#ifndef IMAGE2X_ANIMATION_REQUEST_H
#define IMAGE2X_ANIMATION_REQUEST_H
#include "backend_client.h"
#include <QUuid>
#include <QDebug>
#include <chrono>
#include <functional>
#include <future>

namespace AnimationRequest {
inline QJsonObject run(BackendClient *client, QJsonObject request,
                       const std::function<bool()> &stop = {})
{
    if (!client) {
        qWarning() << "Animation backend unavailable";
        return {};
    }
    const QString id = QStringLiteral("animation-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    request.insert(QStringLiteral("type"), QStringLiteral("animation"));
    request.insert(QStringLiteral("id"), id);
    auto result = std::async(std::launch::async, [client, request] {
        return client->runRequestBlocking(request, 3605000);
    });
    bool cancelled = false;
    while (result.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready) {
        if (stop && stop() && !cancelled) cancelled = client->cancelFramesBlocking(id);
    }
    const QJsonObject response = result.get();
    if (!response.value(QStringLiteral("ok")).toBool())
        qWarning().noquote() << "Animation processing:" << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
    return response;
}
inline QJsonObject flow(BackendClient *client, QJsonObject request)
{
    if (!client) return {};
    request.insert("type", "animation_flow");
    request.insert("id", QStringLiteral("animation-flow-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    const bool destructive = request.value("action").toString() == "finish"
        && (request.value("delete_original").toBool() || request.value("replace_original").toBool());
    const QJsonObject response = destructive ? client->runDestructiveBlocking(request, 3605000)
                                             : client->runRequestBlocking(request, 3605000);
    if (!response.value("ok").toBool())
        qWarning().noquote() << "Animation workflow:" << response.value("data").toObject().value("message").toString();
    return response;
}

}
#endif
