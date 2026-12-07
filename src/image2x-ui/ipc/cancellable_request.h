#ifndef IMAGE2X_CANCELLABLE_REQUEST_H
#define IMAGE2X_CANCELLABLE_REQUEST_H

#include "backend_client.h"
#include <chrono>
#include <functional>
#include <future>

namespace CancellableRequest {
inline QJsonObject run(const BackendClient *client, const QJsonObject &request, int timeoutMs,
                       const QString &id, const std::function<bool()> &stop,
                       bool *stopObserved = nullptr, bool *cancelAccepted = nullptr,
                       const std::function<void()> &tick = {},
                       const std::atomic_bool *abortBeforeSend = nullptr)
{
    auto result = std::async(std::launch::async, [client, request, timeoutMs, abortBeforeSend] {
        return client->runRequestBlocking(request, timeoutMs, nullptr, abortBeforeSend);
    });
    bool accepted = false;
    while (result.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready) {
        if (stop && stop() && !accepted) {
            if (stopObserved) *stopObserved = true;
            accepted = client->cancelFramesBlocking(id);
        }
        if (tick && !accepted && !(stop && stop())) tick();
    }
    if (cancelAccepted) *cancelAccepted = accepted;
    // Cancellation acceptance is not cleanup confirmation; wait for the original response.
    return result.get();
}
}
#endif
