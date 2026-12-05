#ifndef IMAGE2X_ANIMATION_REQUEST_H
#define IMAGE2X_ANIMATION_REQUEST_H
#include "backend_client.h"
#include "cancellable_request.h"
#include <QUuid>
#include <QDebug>
#include <functional>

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
    const QJsonObject response = CancellableRequest::run(
        client, request, client->requestDeadline(QStringLiteral("animation")), id, stop);
    if (!response.value(QStringLiteral("ok")).toBool())
        qWarning().noquote() << "Animation processing:" << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
    return response;
}

}
#endif
