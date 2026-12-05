#ifndef IMAGE2X_GPU_DETECTION_REQUEST_H
#define IMAGE2X_GPU_DETECTION_REQUEST_H

#include "backend_client.h"
#include <QJsonArray>
#include <QUuid>
#include <chrono>
#include <functional>
#include <future>

namespace GpuDetectionRequest {
inline bool run(BackendClient *backend, const QString &engine, QStringList *ids, QString *diagnostic,
                const std::function<bool()> &stop)
{
    if (!backend) {
        *diagnostic = QStringLiteral("GPU detection backend is unavailable.");
        return false;
    }
    if (stop && stop()) {
        *diagnostic = QStringLiteral("GPU detection was interrupted.");
        return false;
    }
    const QString id = QStringLiteral("gpu-detection-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {"type", "detect_engine_gpus"}, {"id", id}, {"engine", engine}
    };
    // The request worker remains alive until the backend finishes or disconnects.
    auto future = std::async(std::launch::async, [backend, request, id, stop] {
        if (stop && stop())
            return QJsonObject{{"id", id}, {"ok", false}, {"event", "error"},
                               {"data", QJsonObject{{"message", QStringLiteral("GPU detection was interrupted.")}}}};
        return backend->runRequestBlocking(request, backend->requestDeadline(QStringLiteral("detect_engine_gpus")));
    });
    bool stopped = false;
    while (future.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready) {
        if (!stopped && stop && stop()) {
            stopped = true;
            backend->cancelFramesBlocking(id);
        }
    }
    const QJsonObject response = future.get();
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != id) {
        *diagnostic = QStringLiteral("GPU detection outcome and cleanup could not be confirmed.");
        const QString detail = data.value("message").toString();
        if (!detail.isEmpty()) *diagnostic += QStringLiteral(" ") + detail;
        return false;
    }
    if (stopped || (stop && stop())) {
        *diagnostic = data.value("message").toString();
        if (diagnostic->isEmpty()) *diagnostic = QStringLiteral("GPU detection was interrupted.");
        return false;
    }
    if (!response.value("ok").toBool()) {
        *diagnostic = data.value("message").toString();
        return false;
    }
    QStringList result;
    for (const QJsonValue &value : data.value("ids").toArray())
        result.append(QString::number(value.toInt()));
    *ids = result;
    *diagnostic = data.value("diagnostic").toString();
    return true;
}
}
#endif
