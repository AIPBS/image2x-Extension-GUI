#ifndef IMAGE2X_GPU_DETECTION_REQUEST_H
#define IMAGE2X_GPU_DETECTION_REQUEST_H

#include "backend_client.h"
#include <QJsonArray>
#include <QSet>
#include <QUuid>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <limits>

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
        return backend->runRequestBlocking(request, std::numeric_limits<int>::max());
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
    if (!response.value("ok").toBool()
        || response.value("event").toString() != "engine_gpus") {
        *diagnostic = data.value("message").toString();
        if (diagnostic->isEmpty()) *diagnostic = QStringLiteral("GPU detection did not return a valid result.");
        return false;
    }
    if (!data.value("ids").isArray() || !data.value("diagnostic").isString()) {
        *diagnostic = QStringLiteral("GPU detection returned invalid data.");
        return false;
    }
    QStringList result;
    QSet<int> seen;
    for (const QJsonValue &value : data.value("ids").toArray()) {
        const double number = value.toDouble(-1);
        if (!value.isDouble() || !std::isfinite(number) || number < 0 || number > std::numeric_limits<int>::max()
            || number != double(int(number)) || seen.contains(int(number))) {
            *diagnostic = QStringLiteral("GPU detection returned invalid device IDs.");
            return false;
        }
        const int gpu = int(number);
        seen.insert(gpu);
        result.append(QString::number(gpu));
    }
    *ids = result;
    *diagnostic = data.value("diagnostic").toString();
    if (result.isEmpty() && !diagnostic->isEmpty()) return false;
    return true;
}
}
#endif
