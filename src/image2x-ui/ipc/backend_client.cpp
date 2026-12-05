/*
    Copyright (C) 2026 AIPEAC

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU Affero General Public License as published
    by the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU Affero General Public License for more details.
*/

#include "backend_client.h"
#include "cancellable_request.h"
#include "frame_request.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <limits>
#include <memory>
#include <QWaitCondition>

BackendClient::BackendClient(QObject *parent)
    : QObject(parent)
{
    progressSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
    currentProgressSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
    connect(&backendProcess, &QProcess::started, this, &BackendClient::connectSocket);
    connect(&backendProcess, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this](int, QProcess::ExitStatus) { emit backendStopped(); });
    connect(&backendProcess,
            QOverload<QProcess::ProcessError>::of(&QProcess::errorOccurred),
            this,
            [this](QProcess::ProcessError) {
                emit unavailable(backendProcess.errorString());
            });
    connect(&socket, &QLocalSocket::connected, this, [this] {
        send(QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                         {QStringLiteral("id"), QString::number(nextRequestId++)}});
        sendNextUiProgress();
        sendNextCurrentProgress();
    });
    connect(&socket, &QLocalSocket::disconnected, this, [this] {
        progressInFlight = false;
        currentProgressInFlight = false;
        pendingData.clear();
        if (!progressRequests.isEmpty())
            emit unavailable(QStringLiteral("Progress updates are waiting for the backend."));
        if (backendProcess.state() != QProcess::NotRunning)
            QTimer::singleShot(100, this, &BackendClient::connectSocket);
    });
    connect(&socket, &QLocalSocket::readyRead, this, &BackendClient::readSocket);
    connect(&socket, &QLocalSocket::disconnected, this, [this] {
        {
            QMutexLocker locker(&runtimeMutex);
            runtimeRecordsSeen = false;
            snapshotReady = false;
        }
        {
            QMutexLocker locker(&modelMutex);
            modelRecordsSeen = false;
        }
        runtimeSnapshotId.clear();
        emit runtimeSnapshotReadyChanged();
    });
    connect(&socket,
            &QLocalSocket::errorOccurred,
            this,
            [this](QLocalSocket::LocalSocketError) {
                emit unavailable(socket.errorString());
                if (backendProcess.state() != QProcess::NotRunning)
                    QTimer::singleShot(100, this, &BackendClient::connectSocket);
            });
}

BackendClient::~BackendClient()
{
    stop();
}

bool BackendClient::start(const QString &executablePath, const QString &applicationDirectory)
{
    stopping = false;
    if (!QFileInfo(executablePath).isExecutable())
    {
        emit unavailable(QStringLiteral("Rust backend is unavailable: %1").arg(executablePath));
        return false;
    }
    if (!resolutionJournalDirectory.isValid()) {
        emit unavailable(QStringLiteral("Unable to create the resolution journal directory."));
        return false;
    }

    const QString runtimeDirectory = QStandardPaths::writableLocation(
        QStandardPaths::RuntimeLocation);
    const QString socketDirectory = runtimeDirectory.isEmpty()
        ? QDir::tempPath()
        : runtimeDirectory;
    socketPath = QDir(socketDirectory).filePath(
        QStringLiteral("image2x-core-%1.sock").arg(QCoreApplication::applicationPid()));
    QFile::remove(socketPath);

    const QString dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dataDirectory.isEmpty() || !QDir().mkpath(dataDirectory)) {
        emit unavailable(QStringLiteral("Unable to create the finish-action state directory."));
        return false;
    }
    QStringList arguments{QStringLiteral("--watch-ui-pipe"), QStringLiteral("--socket"), socketPath,
                          QStringLiteral("--application-directory"), applicationDirectory,
                          QStringLiteral("--finish-gate"), QDir(dataDirectory).filePath("finish-action.gate"),
                          QStringLiteral("--resolution-journal"),
                          resolutionJournalDirectory.filePath(QStringLiteral("state.json"))};
    arguments << QStringLiteral("--app-data-directory")
              << QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    backendProcess.start(executablePath, arguments);
    return true;
}

bool BackendClient::restartForRecovery()
{
    const auto restart = [this] {
        if (stopping) return false;
        if (backendProcess.state() != QProcess::NotRunning)
            backendProcess.waitForFinished(0);
        if (backendProcess.state() != QProcess::NotRunning)
            return true;
        if (backendProcess.program().isEmpty()) return false;
        backendProcess.start();
        return backendProcess.waitForStarted(3000);
    };
    if (QThread::currentThread() == thread()) return restart();
    struct Pending {
        QMutex mutex;
        QWaitCondition ready;
        bool done = false;
        bool success = false;
    };
    auto pending = std::make_shared<Pending>();
    if (!QMetaObject::invokeMethod(this, [pending, restart] {
        const bool success = restart();
        QMutexLocker lock(&pending->mutex);
        pending->success = success;
        pending->done = true;
        pending->ready.wakeAll();
    }, Qt::QueuedConnection)) return false;
    QMutexLocker lock(&pending->mutex);
    if (!pending->done) pending->ready.wait(&pending->mutex, 5000);
    return pending->done && pending->success;
}

void BackendClient::stop()
{
    stopping = true;
    socket.abort();
    if (backendProcess.state() != QProcess::NotRunning)
    {
        backendProcess.terminate();
        if (!backendProcess.waitForFinished(1000))
        {
            backendProcess.kill();
            backendProcess.waitForFinished(1000);
        }
    }
    if (!socketPath.isEmpty())
    {
        QFile::remove(socketPath);
    }
}

bool BackendClient::isConnected() const
{
    return socket.state() == QLocalSocket::ConnectedState;
}

bool BackendClient::hasRuntimeRecords() const
{
    QMutexLocker locker(&runtimeMutex);
    return runtimeRecordsSeen;
}

QString BackendClient::runtimeDirectory(const QString &engine) const
{
    // The runtime records live in the core; ask it for this engine's layout.
    QString applicationDirectory;
    {
        QMutexLocker locker(&runtimeMutex);
        applicationDirectory = snapshotApplicationDirectory;
    }
    const QJsonObject response = runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("runtime_layout")},
        {QStringLiteral("id"), QStringLiteral("runtime-directory")},
        {QStringLiteral("application_directory"), applicationDirectory},
        {QStringLiteral("engine"), engine}
    }, requestDeadline(QStringLiteral("runtime_layout")));
    // A refused layout simply has no directory.
    return response.value(QStringLiteral("data")).toObject()
        .value(QStringLiteral("directory")).toString();
}

bool BackendClient::hasModelRecords() const
{
    QMutexLocker locker(&modelMutex);
    return modelRecordsSeen;
}

QJsonObject BackendClient::runRequestBlocking(const QJsonObject &request, int timeoutMs,
                                             const std::atomic_bool *stopRequested) const
{
    if (socketPath.isEmpty())
    {
        const QString failure = QStringLiteral("Rust backend socket is unavailable.");
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("event"), QStringLiteral("error")},
                           {QStringLiteral("data"),
                            QJsonObject{{QStringLiteral("message"), failure},
                                        {QStringLiteral("diagnostic"), failure}}}};
    }

    QLocalSocket requestSocket;
    QElapsedTimer connectionTimer;
    connectionTimer.start();
    while (true)
    {
        requestSocket.abort();
        requestSocket.connectToServer(socketPath);
        if (requestSocket.waitForConnected(100))
            break;
        if (connectionTimer.elapsed() >= 3000)
            break;
        QThread::msleep(20);
    }
    if (requestSocket.state() != QLocalSocket::ConnectedState)
    {
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("event"), QStringLiteral("error")},
                           {QStringLiteral("data"),
                            QJsonObject{{QStringLiteral("message"),
                                         requestSocket.errorString()},
                                        {QStringLiteral("diagnostic"),
                                         requestSocket.errorString()}}}};
    }

    requestSocket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    if (!requestSocket.waitForBytesWritten(1000))
    {
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("event"), QStringLiteral("error")},
                           {QStringLiteral("data"),
                            QJsonObject{{QStringLiteral("message"),
                                         requestSocket.errorString()},
                                        {QStringLiteral("diagnostic"),
                                         requestSocket.errorString()}}}};
    }

    const QString requestId = request.value(QStringLiteral("id")).toString();
    QByteArray pendingData;
    QElapsedTimer timer;
    timer.start();
    qint64 deadlineMs = timeoutMs;
    bool cancellationObserved = false;
    while (timer.elapsed() < deadlineMs)
    {
        if (stopRequested && stopRequested->load() && !cancellationObserved)
        {
            cancellationObserved = true;
            deadlineMs = qMin(deadlineMs, timer.elapsed() + budget.cleanupMs.load());
        }
        const int remainingMs = qMax(1, int(deadlineMs - timer.elapsed()));
        if (!requestSocket.bytesAvailable()
            && !requestSocket.waitForReadyRead(stopRequested ? qMin(200, remainingMs) : remainingMs))
        {
            if (stopRequested && requestSocket.state() == QLocalSocket::ConnectedState)
                continue;
            break;
        }
        pendingData.append(requestSocket.readAll());
        const qsizetype newline = pendingData.indexOf('\n');
        if (newline < 0)
        {
            continue;
        }
        const QJsonDocument document = QJsonDocument::fromJson(
            pendingData.left(newline).trimmed());
        if (!document.isObject())
        {
            break;
        }
        const QJsonObject response = document.object();
        if (response.value(QStringLiteral("id")).toString() == requestId)
        {
            return response;
        }
        pendingData.remove(0, newline + 1);
    }

    const QString failure = cancellationObserved
        ? QStringLiteral("Rust frame cancellation cleanup was not confirmed; output was retained.")
        : QStringLiteral("Rust backend request timed out.");
    return QJsonObject{{QStringLiteral("ok"), false},
                       {QStringLiteral("event"), QStringLiteral("error")},
                       {QStringLiteral("data"),
                        QJsonObject{{QStringLiteral("message"), failure},
                                    {QStringLiteral("diagnostic"), failure}}}};
}

int BackendClient::requestDeadline(const QString &type) const
{
    QMutexLocker locker(&budget.deadlineMutex);
    // Before the handshake the declared overhead is the only wait in hand.
    return budget.deadlines.value(type, budget.overheadMs.load());
}

QJsonObject BackendClient::runDestructiveBlocking(QJsonObject request, int timeoutMs)
{
    const QString identity = QUuid::createUuid().toString(QUuid::WithoutBraces);
    request.insert("id", identity);
    request.insert("operation_id", identity);
    for (int attempt = 0; attempt < budget.destructiveAttempts.load(); ++attempt) {
        const QJsonObject response = runRequestBlocking(request, timeoutMs);
        if (response.value("id").toString() == identity) return response;
        if (attempt == 0 && !restartForRecovery()) break;
    }
    return {{"id", identity}, {"ok", false}, {"event", "error"},
            {"data", QJsonObject{{"message", QStringLiteral("Operation outcome is unknown; do not repeat it. Operation ID: %1").arg(identity)}}}};
}

QJsonObject BackendClient::runAnime4kStillBlocking(
    QJsonObject request, int timeoutMs, const std::function<void(const QString &, quint64)> &poll) const
{
    const QString id = request.value(QStringLiteral("id")).toString();
    quint64 generation = anime4kRetryGeneration.load();
    quint64 cycle = 0;
    // The retries the core derived for this request, minus what earlier runs used.
    qint64 spent = 0;
    for (;;) {
        request.insert(QStringLiteral("spent_retry_count"),
            int(qMin<qint64>(qMax<qint64>(0, spent), std::numeric_limits<int>::max())));
        bool observed = false, accepted = false;
        QJsonObject response = CancellableRequest::run(this, request, timeoutMs, id,
            [this, generation] { return imageJobsStopped.load() || anime4kRetryGeneration.load() != generation; },
            &observed, &accepted, [&] { if (poll) poll(id, cycle); });
        const quint64 next = anime4kRetryGeneration.load();
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        // A failed run the core confirms is the only one a forced retry restarts.
        if (observed && accepted && !imageJobsStopped.load() && next != generation
            && response.value(QStringLiteral("id")).toString() == id
            && response.value(QStringLiteral("ok")).toBool()
            && !data.value(QStringLiteral("succeeded")).toBool()) {
            spent += qint64(data.value(QStringLiteral("attempts")).toInt())
                - qint64(qMin<quint64>(next - generation, quint64(std::numeric_limits<int>::max())));
            generation = next;
            ++cycle;
            continue;
        }
        if (observed && accepted && response.value(QStringLiteral("ok")).toBool()
            && data.value(QStringLiteral("succeeded")).toBool()) {
            response.insert(QStringLiteral("ok"), false);
            response.insert(QStringLiteral("data"), QJsonObject{{QStringLiteral("message"),
                QStringLiteral("Image cancellation was accepted but the job reported success; outcome is unconfirmed.")}});
        }
        return response;
    }
}

QJsonObject BackendClient::runWaifuImageBlocking(
    QJsonObject request, int timeoutMs, const std::function<void(const QString &)> &poll) const
{
    const QString id = request.value(QStringLiteral("id")).toString().isEmpty()
        ? QStringLiteral("waifu-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))
        : request.value(QStringLiteral("id")).toString();
    request.insert(QStringLiteral("id"), id);
    bool stopObserved = false;
    bool cancelAccepted = false;
    QJsonObject response = CancellableRequest::run(
        this, request, timeoutMs, id, [this] { return imageJobsStopped.load(); },
        &stopObserved, &cancelAccepted, [&] { if (poll) poll(id); });
    const QJsonObject result = response.value(QStringLiteral("data")).toObject();
    // A job that reported success after the cancellation was accepted is unconfirmed.
    if (stopObserved && cancelAccepted
        && response.value(QStringLiteral("ok")).toBool()
        && result.value(QStringLiteral("succeeded")).toBool()) {
        response.insert(QStringLiteral("ok"), false);
        response.insert(QStringLiteral("data"), QJsonObject{{QStringLiteral("message"),
            QStringLiteral("Cancellation was accepted but the image job reported success; outcome is unconfirmed.")}});
    }
    return response;
}

bool BackendClient::cancelFramesBlocking(const QString &targetId) const
{
    if (targetId.isEmpty() || (QCoreApplication::instance()
        && QThread::currentThread() == QCoreApplication::instance()->thread())) return false;
    // runRequestBlocking creates an independent private socket, so cancellation
    // can be delivered while the original process_frames response is pending.
    return FrameRequest::cancellationAccepted(runRequestBlocking(
        FrameRequest::cancel(FrameRequest::newId(), targetId), budget.cancelMs.load()));
}

void BackendClient::validateRuntime()
{
    send(QJsonObject{{QStringLiteral("type"), QStringLiteral("validate_runtime")},
                     {QStringLiteral("id"), QString::number(nextRequestId++)}});
}

void BackendClient::listModels()
{
    send(QJsonObject{{QStringLiteral("type"), QStringLiteral("list_models")},
                     {QStringLiteral("id"), QString::number(nextRequestId++)}});
}

void BackendClient::requestSupporters(const QString &requestId)
{
    send(QJsonObject{{QStringLiteral("type"), QStringLiteral("supporters")},
                     {QStringLiteral("id"), requestId}});
}

void BackendClient::requestRuntimeSnapshot(const QString &applicationDirectory)
{
    if (!isConnected())
        return;
    {
        QMutexLocker locker(&runtimeMutex);
        // A refreshed snapshot is not ready until the backend answers.
        snapshotReady = false;
        snapshotApplicationDirectory = applicationDirectory;
    }
    runtimeSnapshotId = QStringLiteral("runtime-snapshot-%1").arg(nextRequestId++);
    send({{QStringLiteral("type"), QStringLiteral("runtime_snapshot")},
          {QStringLiteral("id"), runtimeSnapshotId},
          {QStringLiteral("application_directory"), applicationDirectory}});
}

QJsonObject BackendClient::runtimeLayout(int choice, const QString &applicationDirectory) const
{
    // The core resolves the choice and builds the layout for this directory.
    const QJsonObject response = runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("runtime_layout")},
        {QStringLiteral("id"), QStringLiteral("runtime-layout")},
        {QStringLiteral("application_directory"), applicationDirectory},
        {QStringLiteral("choice"), choice}
    }, requestDeadline(QStringLiteral("runtime_layout")));
    if (!response.value(QStringLiteral("ok")).toBool()) return {};
    return response.value(QStringLiteral("data")).toObject();
}

QJsonObject BackendClient::componentInventory() const
{
    QString applicationDirectory;
    {
        QMutexLocker locker(&runtimeMutex);
        applicationDirectory = snapshotApplicationDirectory;
    }
    const QJsonObject response = runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("runtime_snapshot")},
        {QStringLiteral("id"), QStringLiteral("inventory-snapshot")},
        {QStringLiteral("application_directory"), applicationDirectory}
    }, requestDeadline(QStringLiteral("runtime_snapshot")));
    return response.value(QStringLiteral("data")).toObject()
        .value(QStringLiteral("inventory")).toObject();
}

bool BackendClient::runtimeSnapshotReady() const
{
    QMutexLocker locker(&runtimeMutex);
    return snapshotReady;
}

QStringList BackendClient::capabilityList() const
{
    // The backend owns its capability list; no copy is kept here.
    const QJsonObject response = runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("capabilities")},
        {QStringLiteral("id"), QStringLiteral("capabilities")}
    }, requestDeadline(QStringLiteral("capabilities")));
    QStringList values;
    for (const QJsonValue &value : response.value(QStringLiteral("data")).toObject()
                                       .value(QStringLiteral("capabilities")).toArray())
        values.append(value.toString());
    return values;
}

void BackendClient::requestPromotion(bool firstStart)
{
    pendingPromotions.enqueue(firstStart);
    sendPendingPromotions();
}

void BackendClient::sendPendingPromotions()
{
    while (isConnected() && !pendingPromotions.isEmpty())
        send({{QStringLiteral("type"), QStringLiteral("promotion_decision")},
              {QStringLiteral("id"), QStringLiteral("promotion-%1").arg(nextRequestId++)},
              {QStringLiteral("first_start"), pendingPromotions.dequeue()}});
}

void BackendClient::queueUiProgress(QJsonObject request)
{
    const QString action = request.value(QStringLiteral("action")).toString();
    if (action == QStringLiteral("reset") || action == QStringLiteral("complete"))
        invalidateProgressEstimates();
    const quint64 sequence = ++progressSequence;
    request.insert(QStringLiteral("type"), QStringLiteral("ui_progress"));
    request.insert(QStringLiteral("id"), QStringLiteral("ui-progress-%1").arg(sequence));
    request.insert(QStringLiteral("session"), progressSession);
    request.insert(QStringLiteral("sequence"), double(sequence));
    request.insert(QStringLiteral("generation"), double(progressGenerationValue));
    progressRequests.enqueue(request);
    if (!isConnected())
        emit unavailable(QStringLiteral("Progress updates are waiting for the backend."));
    sendNextUiProgress();
}

void BackendClient::invalidateProgressEstimates()
{
    ++progressGenerationValue;
}

void BackendClient::recoverUiProgress()
{
    // A rejected operation was not applied. Rebase the remaining ordered work
    // onto the last acknowledged snapshot instead of blocking the queue.
    QQueue<QJsonObject> pending = progressRequests;
    progressRequests.clear();
    progressSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
    progressSequence = 0;
    QJsonObject restore{{QStringLiteral("action"), QStringLiteral("restore")},
                        {QStringLiteral("current"), acknowledgedCurrent},
                        {QStringLiteral("finished"), acknowledgedCurrent},
                        {QStringLiteral("total"), acknowledgedTotal},
                        {QStringLiteral("generation"), double(progressGenerationValue)}};
    pending.prepend(restore);
    while (!pending.isEmpty())
    {
        QJsonObject request = pending.dequeue();
        const quint64 sequence = ++progressSequence;
        request.insert(QStringLiteral("type"), QStringLiteral("ui_progress"));
        request.insert(QStringLiteral("id"), QStringLiteral("ui-progress-%1-%2").arg(progressSession).arg(sequence));
        request.insert(QStringLiteral("session"), progressSession);
        request.insert(QStringLiteral("sequence"), double(sequence));
        progressRequests.enqueue(request);
    }
    sendNextUiProgress();
}

void BackendClient::sendNextUiProgress()
{
    if (progressInFlight || progressRequests.isEmpty() || !isConnected())
        return;
    progressInFlight = true;
    send(progressRequests.head());
}

void BackendClient::requestUiEstimate(quint64 elapsed)
{
    if (isConnected() && progressRequests.isEmpty())
        queueUiProgress({{QStringLiteral("action"), QStringLiteral("estimate")},
                         {QStringLiteral("elapsed"), double(elapsed)}});
}

void BackendClient::queueCurrentProgress(QJsonObject request, quint64 generation)
{
    if (currentProgressFailed) {
        if (!currentProgressRecoveryAllowed || request.value("action").toString() != "start") return;
        // The failed job has been stopped; its incomplete progress cannot be reused.
        currentProgressRequests.clear();
        currentProgressRejected = {};
        currentProgressInFlight = false;
        if (currentProgressSpool.isOpen()) currentProgressSpool.close();
        if (!currentProgressSpool.fileName().isEmpty() && QFile::exists(currentProgressSpool.fileName())
            && !currentProgressSpool.remove())
            emit unavailable(QStringLiteral("Unable to remove current-file progress spill queue: ")
                             + currentProgressSpool.errorString());
        currentProgressSpoolRead = 0;
        currentProgressSpoolEnd = 0;
        currentProgressCheckpoint = {};
        currentProgressFailed = false;
        currentProgressSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
        currentProgressSequence = 0;
    }
    const bool spilled = currentProgressSpool.isOpen()
        && currentProgressSpoolRead < currentProgressSpoolEnd;
    if (!spilled && !currentProgressRequests.isEmpty()
        && (!currentProgressInFlight || currentProgressRequests.size() > 1)
        && request.value("action").toString() == "add") {
        QJsonObject &last = currentProgressRequests.last();
        const qint64 amount = qint64(last.value("amount").toInt()) + request.value("amount").toInt();
        if (!last.contains("id") && last.value("action").toString() == "add"
            && last.value("generation").toDouble() == double(generation)
            && amount >= 0 && amount <= std::numeric_limits<int>::max()) {
            last.insert("amount", int(amount));
            return;
        }
    }
    request.insert("generation", double(generation));
    if (spilled || currentProgressRequests.size() >= 4096) {
        if (!currentProgressSpool.isOpen() && !currentProgressSpool.open()) {
            currentProgressRejected = request;
            currentProgressFailed = true;
            currentProgressRecoveryAllowed = false;
            const QString message = QStringLiteral("Current-file progress failed: unable to create the spill queue: ")
                + currentProgressSpool.errorString();
            emit unavailable(message);
            emit currentProgressStorageFailure(message);
            return;
        }
        const QByteArray line = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
        const qint64 end = currentProgressSpoolEnd;
        if (!currentProgressSpool.seek(end) || currentProgressSpool.write(line) != line.size()
            || !currentProgressSpool.flush()) {
            currentProgressRejected = request;
            currentProgressFailed = true;
            currentProgressRecoveryAllowed = false;
            const QString message = QStringLiteral("Current-file progress failed: unable to write the spill queue: ")
                + currentProgressSpool.errorString();
            emit unavailable(message);
            emit currentProgressStorageFailure(message);
            return;
        }
        currentProgressSpoolEnd += line.size();
    } else {
        currentProgressRequests.enqueue(request);
    }
    sendNextCurrentProgress();
}

void BackendClient::sendNextCurrentProgress()
{
    if (currentProgressInFlight || !isConnected() || currentProgressFailed)
        return;
    if (currentProgressRequests.isEmpty() && currentProgressSpool.isOpen()) {
        if (currentProgressSpoolRead < currentProgressSpoolEnd) {
            if (!currentProgressSpool.seek(currentProgressSpoolRead)) {
                currentProgressFailed = true;
                emit unavailable(QStringLiteral("Current-file progress failed: unable to seek the spill queue."));
                return;
            }
            const QByteArray line = currentProgressSpool.readLine();
            const QJsonDocument document = QJsonDocument::fromJson(line);
            if (!line.endsWith('\n') || !document.isObject()) {
                currentProgressFailed = true;
                emit unavailable(QStringLiteral("Current-file progress failed: invalid spill queue."));
                return;
            }
            currentProgressSpoolRead = currentProgressSpool.pos();
            currentProgressRequests.enqueue(document.object());
        }
        if (currentProgressSpoolRead == currentProgressSpoolEnd) {
            currentProgressSpool.close();
            if (!currentProgressSpool.remove())
                emit unavailable(QStringLiteral("Unable to remove current-file progress spill queue: ")
                                 + currentProgressSpool.errorString());
            currentProgressSpoolRead = 0;
            currentProgressSpoolEnd = 0;
        }
    }
    if (currentProgressRequests.isEmpty()) return;
    QJsonObject &request = currentProgressRequests.head();
    if (!request.contains("id")) {
        const quint64 sequence = ++currentProgressSequence;
        request.insert("type", "current_progress");
        request.insert("id", QStringLiteral("current-progress-%1-%2").arg(currentProgressSession).arg(sequence));
        request.insert("session", currentProgressSession);
        request.insert("sequence", double(sequence));
    }
    currentProgressInFlight = true;
    send(request);
}

void BackendClient::recoverCurrentProgress(const QJsonObject &rejected)
{
    QQueue<QJsonObject> pending = currentProgressRequests;
    QJsonObject retry = rejected;
    retry.remove("id");
    retry.remove("session");
    retry.remove("sequence");
    pending.prepend(retry);
    currentProgressRequests.clear();
    currentProgressSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
    currentProgressSequence = 0;
    if (!currentProgressCheckpoint.isEmpty()) {
        QJsonObject restore = currentProgressCheckpoint;
        restore.insert("action", "restore");
        pending.prepend(restore);
    } else if (pending.head().value("action").toString() != "start") {
        currentProgressFailed = true;
        emit unavailable(QStringLiteral("Current-file progress failed: no recovery snapshot."));
        return;
    }
    currentProgressRequests = pending;
    sendNextCurrentProgress();
}

void BackendClient::connectSocket()
{
    if (socket.state() != QLocalSocket::UnconnectedState)
        return;
    socket.connectToServer(socketPath);
}

void BackendClient::readSocket()
{
    pendingData.append(socket.readAll());
    while (true)
    {
        const qsizetype newline = pendingData.indexOf('\n');
        if (newline < 0)
        {
            return;
        }
        const QByteArray line = pendingData.left(newline).trimmed();
        pendingData.remove(0, newline + 1);
        const QJsonDocument document = QJsonDocument::fromJson(line);
        if (!document.isObject())
        {
            emit unavailable(QStringLiteral("Rust backend returned invalid JSON."));
            continue;
        }
        const QJsonObject event = document.object();
        const QString id = event.value(QStringLiteral("id")).toString();
        if (!runtimeSnapshotId.isEmpty() && id == runtimeSnapshotId)
        {
            runtimeSnapshotId.clear();
            // The backend validates its own snapshot before replying.
            if (!event.value(QStringLiteral("ok")).toBool())
            {
                emit unavailable(QStringLiteral("Runtime discovery failed: ")
                    + event.value(QStringLiteral("data")).toObject()
                          .value(QStringLiteral("message")).toString());
            }
            else
            {
                {
                    QMutexLocker locker(&runtimeMutex);
                    snapshotReady = true;
                }
                emit runtimeSnapshotReadyChanged();
            }
        }
        if (id.startsWith(QStringLiteral("promotion-")))
        {
            if (event.value(QStringLiteral("ok")).toBool())
                emit promotionDecision(event.value(QStringLiteral("data")).toObject());
            else
                emit unavailable(QStringLiteral("Unable to decide promotion: ")
                    + event.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        }
        if (progressInFlight && !progressRequests.isEmpty()
            && id == progressRequests.head().value(QStringLiteral("id")).toString())
        {
            progressInFlight = false;
            if (event.value(QStringLiteral("ok")).toBool())
            {
                const QJsonObject request = progressRequests.dequeue();
                QJsonObject data = event.value(QStringLiteral("data")).toObject();
                // The reply carries a snapshot only for the actions that acknowledge one.
                acknowledgedCurrent = data.value(QStringLiteral("current")).toInt(acknowledgedCurrent);
                acknowledgedTotal = data.value(QStringLiteral("total")).toInt(acknowledgedTotal);
                data.insert(QStringLiteral("generation"), request.value(QStringLiteral("generation")));
                emit uiProgress(data);
                sendNextUiProgress();
            }
            else
            {
                const QJsonObject refused = event.value(QStringLiteral("data")).toObject();
                if (refused.value(QStringLiteral("recover")).toBool())
                {
                    emit unavailable(QStringLiteral("Progress state was lost; restoring queued updates."));
                    recoverUiProgress();
                    continue;
                }
                const QJsonObject refusedRequest = progressRequests.dequeue();
                emit unavailable(QStringLiteral("Progress update failed (%1): ")
                        .arg(refusedRequest.value(QStringLiteral("action")).toString())
                    + refused.value(QStringLiteral("message")).toString());
                if (refused.value(QStringLiteral("abandon")).toBool())
                {
                    while (!progressRequests.isEmpty())
                        emit unavailable(QStringLiteral("Progress update failed (%1): backend state could not be restored.")
                            .arg(progressRequests.dequeue().value(QStringLiteral("action")).toString()));
                    progressSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
                    progressSequence = 0;
                    acknowledgedCurrent = 0;
                    acknowledgedTotal = 0;
                }
                else
                    recoverUiProgress();
            }
        }
        if (currentProgressInFlight && !currentProgressRequests.isEmpty()
            && id == currentProgressRequests.head().value("id").toString())
        {
            currentProgressInFlight = false;
            const QJsonObject request = currentProgressRequests.dequeue();
            const QJsonObject data = event.value("data").toObject();
            if (event.value("ok").toBool()) {
                QJsonObject snapshot = data;
                snapshot.insert("generation", request.value("generation"));
                currentProgressCheckpoint = snapshot;
                emit currentProgress(snapshot);
                sendNextCurrentProgress();
            } else {
                if (data.value("recover").toBool()) {
                    recoverCurrentProgress(request);
                    continue;
                }
                currentProgressRequests.prepend(request);
                currentProgressFailed = true;
                emit unavailable(QStringLiteral("Current-file progress failed: ") + data.value("message").toString());
            }
        }
        if (event.value(QStringLiteral("event")).toString() == QStringLiteral("runtime"))
        {
            {
                QMutexLocker locker(&runtimeMutex);
                runtimeRecordsSeen = true;
            }
            emit runtimeReady();
        }
        if (event.value(QStringLiteral("event")).toString() == QStringLiteral("models"))
        {
            {
                QMutexLocker locker(&modelMutex);
                modelRecordsSeen = true;
            }
            emit modelsReady();
        }
        emit eventReceived(event);
        if (event.value(QStringLiteral("event")).toString() == QStringLiteral("hello")
            && event.value(QStringLiteral("ok")).toBool())
        {
            // The backend states its own waiting policy in the handshake.
            const QJsonObject declared = event.value(QStringLiteral("data")).toObject()
                                             .value(QStringLiteral("budget")).toObject();
            budget.overheadMs.store(declared.value(QStringLiteral("overhead_ms")).toInt());
            budget.cancelMs.store(declared.value(QStringLiteral("cancel_ms")).toInt());
            budget.cleanupMs.store(declared.value(QStringLiteral("cleanup_ms")).toInt());
            budget.gpuPollMs.store(declared.value(QStringLiteral("gpu_poll_ms")).toInt());
            budget.destructiveAttempts.store(
                declared.value(QStringLiteral("destructive_attempts")).toInt());
            const QJsonObject deadlines = declared.value(QStringLiteral("deadlines")).toObject();
            QMutexLocker locker(&budget.deadlineMutex);
            budget.deadlines.clear();
            for (auto it = deadlines.constBegin(); it != deadlines.constEnd(); ++it)
                budget.deadlines.insert(it.key(), it.value().toInt());
            emit ready();
            sendPendingPromotions();
        }
    }
}

void BackendClient::send(const QJsonObject &request)
{
    if (!isConnected())
    {
        return;
    }
    const QByteArray line = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    socket.write(line);
    socket.flush();
}
