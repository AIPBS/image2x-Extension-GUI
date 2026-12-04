/*
    Copyright (C) 2026 AIPEAC
    SPDX-License-Identifier: AGPL-3.0-or-later
*/
#include "mainwindow.h"
#include <QHash>
#include <QUuid>

// Called under the resolution lock; a failed original UI action is rolled back.
bool MainWindow::CustRes_reconcile(QString *error)
{
    if (resolutionPending.isEmpty()) {
        *error = tr("Resolution backend state is unavailable; the current file list has been retained.");
        return false;
    }
    const auto exchange = [this](const QJsonObject &request) {
        QJsonObject response;
        for (int attempt = 0; attempt < 3; ++attempt) {
            response = backendClient->runRequestBlocking(request, 3000);
            if (response.value("id") == request.value("id")) return response;
            if (attempt < 2) backendClient->restartForRecovery();
        }
        return response;
    };
    if (resolutionRollback.isEmpty()) {
        const QJsonObject response = exchange(resolutionPending);
        const QJsonObject data = response.value("data").toObject();
        if (response.value("id") != resolutionPending.value("id")) {
            *error = tr("Unable to confirm the previous resolution operation. The file list has been retained.");
            return false;
        }
        if (!response.value("ok").toBool()) {
            *error = tr("Resolution backend state cannot be recovered. The file list has been retained.");
            return false;
        }
        if (response.value("event").toString() != "resolution_state"
            || data.value("session").toString() != resolutionSession
            || !data.value("revision").isDouble() || !data.value("applied").isBool()) {
            *error = tr("Invalid recovery response. The file list has been retained.");
            return false;
        }
        if (!data.value("applied").toBool()) {
            if (!data.value("message").isString() || data.value("message").toString().isEmpty()) {
                *error = tr("Invalid recovery response. The file list has been retained.");
                return false;
            }
            resolutionPending = {};
            resolutionOutcomeUnknown = false;
            return true;
        }
        const QString action = resolutionPending.value("action").toString();
        if (action == "temporary_remove") {
            resolutionPending = {};
            resolutionOutcomeUnknown = false;
            return true;
        }
        const QString rollbackId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        resolutionRollback = {{"type", "resolution_state"}, {"id", rollbackId},
            {"operation_id", rollbackId}, {"session", resolutionSession}};
        if (action == "temporary_set") {
            resolutionRollback.insert("action", "temporary_remove");
            resolutionRollback.insert("owner", resolutionPending.value("owner"));
            resolutionRollback.insert("fullpath", resolutionPending.value("record").toObject().value("fullpath"));
        } else if (data.value("previous_records").isArray()) {
            resolutionRollback.insert("action", "restore");
            resolutionRollback.insert("revision", data.value("revision"));
            resolutionRollback.insert("records", data.value("previous_records"));
        } else {
            resolutionRollback = {};
            *error = tr("Invalid recovery response. The file list has been retained.");
            return false;
        }
    }
    const QJsonObject response = exchange(resolutionRollback);
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id") != resolutionRollback.value("id") || !response.value("ok").toBool()
        || response.value("event").toString() != "resolution_state"
        || data.value("session").toString() != resolutionSession
        || !data.value("applied").isBool() || !data.value("applied").toBool()) {
        *error = tr("Unable to reconcile the previous resolution operation. The file list has been retained.");
        return false;
    }
    resolutionPending = {};
    resolutionRollback = {};
    resolutionOutcomeUnknown = false;
    return true;
}

// Serialize requests so an unknown mutation cannot be followed by a stale read.
bool MainWindow::CustRes_request(const QJsonObject &operation, bool mutation,
                                 QJsonObject *data, QString *error)
{
    QMutexLocker lock(&resolutionStateMutex);
    if (resolutionOutcomeUnknown) {
        if (!backendClient || !CustRes_reconcile(error)) return false;
    }
    if (!backendClient) {
        *error = tr("Rust backend is unavailable.");
        return false;
    }
    if (mutation && resolutionSession.isEmpty()) {
        *error = tr("Resolution backend session is unavailable.");
        return false;
    }
    QJsonObject request = operation;
    request.insert("type", "resolution_state");
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    request.insert("id", requestId);
    if (!resolutionSession.isEmpty()) request.insert("session", resolutionSession);
    if (mutation) request.insert("operation_id", requestId);
    bool uncertain = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const QJsonObject response = backendClient->runRequestBlocking(request, 3000);
        *data = response.value("data").toObject();
        const bool identified = response.value("id").toString() == requestId;
        if (identified && !response.value("ok").toBool()
            && response.value("event").toString() == "error"
            && data->value("message").isString() && !data->value("message").toString().isEmpty()) {
            const QString message = data->value("message").toString();
            if (message == "resolution session changed" || message == "resolution state is poisoned") {
                resolutionOutcomeUnknown = true;
                *error = tr("Resolution backend state is unavailable; the current file list can no longer be trusted.");
            } else if (!mutation) {
                *error = message.isEmpty() ? tr("Rust backend rejected the resolution request.") : message;
            } else {
                uncertain = true;
                if (attempt < 2) backendClient->restartForRecovery();
                continue;
            }
            return false;
        }
        const QString session = data->value("session").toString();
        if (identified && response.value("ok").toBool()
            && response.value("event").toString() == "resolution_state"
            && data->value("revision").isDouble() && !session.isEmpty()
            && (!mutation || data->value("applied").isBool())) {
            if (!resolutionSession.isEmpty() && resolutionSession != session) {
                resolutionOutcomeUnknown = true;
                *error = tr("Resolution backend restarted; the current file list can no longer be trusted.");
                return false;
            }
            resolutionSession = session;
            if (mutation && !data->value("applied").toBool()) {
                if (!data->value("message").isString() || data->value("message").toString().isEmpty()) {
                    uncertain = true;
                    continue;
                }
                *error = data->value("message").toString();
                return false;
            }
            return true;
        }
        uncertain = true;
        if (attempt < 2) backendClient->restartForRecovery();
    }
    if (mutation && uncertain) {
        resolutionOutcomeUnknown = true;
        resolutionPending = request;
        *error = tr("Resolution operation outcome is unknown. The current file list has been retained.");
    } else {
        *error = data->value("message").toString();
        if (error->isEmpty()) *error = tr("Invalid response from Rust backend.");
    }
    return false;
}

bool MainWindow::CustRes_mutate(const QJsonObject &operation, QString *error)
{
    bool needsSession;
    {
        QMutexLocker lock(&resolutionStateMutex);
        needsSession = resolutionSession.isEmpty();
    }
    if (needsSession) {
        QJsonObject snapshot;
        if (!CustRes_snapshot(&snapshot, error)) return false;
    }
    QJsonObject data;
    return CustRes_request(operation, true, &data, error);
}

bool MainWindow::CustRes_snapshot(QJsonObject *snapshot, QString *error)
{
    if (!CustRes_request({{"action", "snapshot"}}, false, snapshot, error))
        return false;
    if (!snapshot->value("records").isArray()) {
        *error = tr("Invalid response from Rust backend.");
        return false;
    }
    return true;
}

void MainWindow::CustRes_renderPaths(const QJsonArray &records, bool cancel)
{
    QHash<QString, QString> dimensions;
    for (const auto &value : records) {
        const auto record = value.toObject();
        dimensions.insert(record.value("fullpath").toString(), cancel ? QString()
            : record.value("width").toString() + "x" + record.value("height").toString());
    }
    const QList<QStandardItemModel *> models{Table_model_image, Table_model_gif, Table_model_video};
    for (auto *model : models) {
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto it = dimensions.constFind(model->index(row, 2).data().toString());
            if (it != dimensions.cend()) model->setItem(row, 3, new QStandardItem(*it));
        }
    }
}

// Each job owns its token until removal is confirmed on the job's thread.
struct TemporaryOwner {
    QString token;
    bool cleanupPending = false;
};
static thread_local QHash<const MainWindow *, QHash<QString, TemporaryOwner>> temporaryOwners;

bool MainWindow::CustRes_setTemporary(const QMap<QString, QString> &record, QString *error)
{
    const QString path = record.value("fullpath");
    auto &owners = temporaryOwners[this];
    if (owners.contains(path)) {
        *error = tr("Temporary resolution is already active.");
        return false;
    }
    const QString owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!CustRes_mutate({{"action", "temporary_set"}, {"owner", owner},
        {"record", QJsonObject{{"fullpath", record.value("fullpath")},
            {"height", record.value("height")}, {"width", record.value("width")}}}}, error))
        return false;
    owners.insert(path, {owner, false});
    return true;
}

bool MainWindow::CustRes_removeTemporary(const QString &path, QString *error)
{
    auto &owners = temporaryOwners[this];
    auto owner = owners.find(path);
    if (owner == owners.end()) {
        *error = tr("Temporary resolution owner is unavailable.");
        return false;
    }
    owner->cleanupPending = true;
    if (!CustRes_mutate({{"action", "temporary_remove"}, {"owner", owner->token},
                         {"fullpath", path}}, error)) {
        return false;
    }
    owners.remove(path);
    if (owners.isEmpty()) temporaryOwners.remove(this);
    return true;
}

ResolutionLookup MainWindow::CustRes_lookup(const QString &path)
{
    ResolutionLookup result;
    const auto owners = temporaryOwners.constFind(this);
    if (owners != temporaryOwners.cend()) {
        const auto owner = owners->constFind(path);
        if (owner != owners->cend() && owner->cleanupPending) {
            if (!CustRes_removeTemporary(path, &result.error))
                return result;
        }
    }
    QJsonObject data;
    const QString owner = temporaryOwners.value(this).value(path).token;
    QJsonObject request{{"action", "lookup"}, {"fullpath", path}};
    if (!owner.isEmpty()) request.insert("owner", owner);
    if (!CustRes_request(request, false,
                         &data, &result.error))
        return result;
    const QJsonValue value = data.value("record");
    if (value.isNull()) {
        result.status = ResolutionLookup::Status::Absent;
        return result;
    }
    const QJsonObject record = value.toObject();
    if (!value.isObject() || !record.value("fullpath").isString()
        || !record.value("height").isString() || !record.value("width").isString()
        || record.value("fullpath").toString() != path) {
        result.error = tr("Invalid response from Rust backend.");
        return result;
    }
    result.status = ResolutionLookup::Status::Found;
    result.record = {{"fullpath", path}, {"height", record.value("height").toString()},
                     {"width", record.value("width").toString()}};
    return result;
}
