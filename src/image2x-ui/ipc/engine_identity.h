#ifndef IMAGE2X_ENGINE_IDENTITY_H
#define IMAGE2X_ENGINE_IDENTITY_H

#include "backend_client.h"
#include <QUuid>

namespace EngineIdentity
{
// Workload names accepted by the core resolver. Selector indexes are combo-box
// positions; the core owns the index-to-engine mapping.
struct Record
{
    QString workload;
    QString engine;
    QString model;
    QString directory;
    QString executable;

    bool isValid() const { return !engine.isEmpty() && !model.isEmpty(); }
};

inline Record resolve(const BackendClient *client, const QString &workload, int index)
{
    if (!client) return {};
    const QString id = QStringLiteral("engine-identity-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = client->runRequestBlocking({
        {"type", "engine_identity"}, {"id", id}, {"workload", workload}, {"index", index}
    }, client->requestDeadline(QStringLiteral("engine_identity")));
    if (response.value("id").toString() != id || !response.value("ok").toBool())
        return {};
    const QJsonObject data = response.value("data").toObject();
    Record record;
    record.workload = data.value("workload").toString();
    record.engine = data.value("engine").toString();
    record.model = data.value("model").toString();
    record.directory = data.value("directory").toString();
    record.executable = data.value("executable").toString();
    return record;
}
}
#endif
