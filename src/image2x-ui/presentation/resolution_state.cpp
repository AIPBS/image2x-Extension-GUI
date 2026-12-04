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
