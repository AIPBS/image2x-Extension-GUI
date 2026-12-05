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
#include <QJsonArray>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QSet>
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
        fileEstimatePending = false;
        fileEstimateRequestId.clear();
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
            runtimeSnapshot = {};
            capabilities.clear();
            runtimeRecords.clear();
        }
        {
            QMutexLocker locker(&modelMutex);
            modelRecords.clear();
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

#ifdef Q_OS_WIN
    socketPath = QStringLiteral("image2x-core-%1-%2")
        .arg(QCoreApplication::applicationPid())
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
#else
    const QString runtimeDirectory = QStandardPaths::writableLocation(
        QStandardPaths::RuntimeLocation);
    const QString socketDirectory = runtimeDirectory.isEmpty()
        ? QDir::tempPath()
        : runtimeDirectory;
    socketPath = QDir(socketDirectory).filePath(
        QStringLiteral("image2x-core-%1.sock").arg(QCoreApplication::applicationPid()));
    QFile::remove(socketPath);
#endif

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
#ifdef PLATFORM_LINUX
    arguments << QStringLiteral("--app-data-directory")
              << QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
#endif
#ifdef Q_OS_WIN
    arguments << QStringLiteral("--parent-pid") << QString::number(QCoreApplication::applicationPid());
#endif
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
#ifndef Q_OS_WIN
    if (!socketPath.isEmpty())
    {
        QFile::remove(socketPath);
    }
#endif
}

bool BackendClient::isConnected() const
{
    return socket.state() == QLocalSocket::ConnectedState;
}

bool BackendClient::hasRuntimeRecords() const
{
    QMutexLocker locker(&runtimeMutex);
    return !runtimeRecords.isEmpty();
}

bool BackendClient::runtimeAvailable(const QString &engine) const
{
    return runtimeRecord(engine).value(QStringLiteral("available")).toBool();
}

QString BackendClient::runtimeDirectory(const QString &engine) const
{
    return runtimeRecord(engine).value(QStringLiteral("directory")).toString();
}

QString BackendClient::runtimeExecutable(const QString &engine) const
{
    return runtimeRecord(engine).value(QStringLiteral("executable")).toString();
}

QStringList BackendClient::runtimeMissing(const QString &engine) const
{
    QStringList missing;
    const QJsonArray values = runtimeRecord(engine).value(QStringLiteral("missing")).toArray();
    for (const QJsonValue &value : values)
    {
        missing.append(value.toString());
    }
    return missing;
}

bool BackendClient::hasModelRecords() const
{
    QMutexLocker locker(&modelMutex);
    return !modelRecords.isEmpty();
}

bool BackendClient::modelAvailable(const QString &model) const
{
    QMutexLocker locker(&modelMutex);
    return modelRecords.value(model).value(QStringLiteral("available")).toBool();
}

QString BackendClient::modelRoot(const QString &model) const
{
    QMutexLocker locker(&modelMutex);
    return modelRecords.value(model).value(QStringLiteral("root")).toString();
}

QJsonObject BackendClient::runRequestBlocking(const QJsonObject &request, int timeoutMs,
                                             const std::atomic_bool *stopRequested) const
{
    if (socketPath.isEmpty())
    {
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("event"), QStringLiteral("error")},
                           {QStringLiteral("data"),
                            QJsonObject{{QStringLiteral("message"),
                                         QStringLiteral("Rust backend socket is unavailable.")}}}};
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
                                         requestSocket.errorString()}}}};
    }

    requestSocket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    if (!requestSocket.waitForBytesWritten(1000))
    {
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("event"), QStringLiteral("error")},
                           {QStringLiteral("data"),
                            QJsonObject{{QStringLiteral("message"),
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
            deadlineMs = qMin(deadlineMs, timer.elapsed() + 5000);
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

    return QJsonObject{{QStringLiteral("ok"), false},
                       {QStringLiteral("event"), QStringLiteral("error")},
                       {QStringLiteral("data"),
                        QJsonObject{{QStringLiteral("message"),
                                      cancellationObserved
                                          ? QStringLiteral("Rust frame cancellation cleanup was not confirmed; output was retained.")
                                          : QStringLiteral("Rust backend request timed out.")}}}};
}

QJsonObject BackendClient::runDestructiveBlocking(QJsonObject request, int timeoutMs)
{
    const QString identity = QUuid::createUuid().toString(QUuid::WithoutBraces);
    request.insert("id", identity);
    request.insert("operation_id", identity);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const QJsonObject response = runRequestBlocking(request, timeoutMs);
        if (response.value("id").toString() == identity) return response;
        if (attempt == 0 && !restartForRecovery()) break;
    }
    return {{"id", identity}, {"ok", false}, {"event", "error"},
            {"data", QJsonObject{{"message", QStringLiteral("Operation outcome is unknown; do not repeat it. Operation ID: %1").arg(identity)}}}};
}

BackendProcessResult BackendClient::runCommandBlocking(const QString &program,
                                                       const QStringList &arguments,
                                                       const QString &workingDirectory,
                                                       const QString &outputPath,
                                                       int timeoutMs) const
{
    QJsonArray jsonArguments;
    for (const QString &argument : arguments)
    {
        jsonArguments.append(argument);
    }
    QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("run")},
        {QStringLiteral("id"), QStringLiteral("run-%1").arg(QRandomGenerator::global()->generate())},
        {QStringLiteral("program"), program},
        {QStringLiteral("args"), jsonArguments},
        {QStringLiteral("cwd"), workingDirectory},
        {QStringLiteral("timeout_ms"), timeoutMs},
    };
    if (!outputPath.isEmpty())
    {
        request.insert(QStringLiteral("output_path"), outputPath);
    }
    const QJsonObject response = runRequestBlocking(request, timeoutMs + 5000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    BackendProcessResult result;
    result.started = data.value(QStringLiteral("started")).toBool();
    result.finished = data.value(QStringLiteral("finished")).toBool();
    result.exitCode = data.value(QStringLiteral("exit_code")).toInt(-1);
    result.timedOut = data.value(QStringLiteral("timed_out")).toBool();
    result.outputValid = data.value(QStringLiteral("output_valid")).toBool();
    result.success = response.value(QStringLiteral("ok")).toBool()
        && data.value(QStringLiteral("succeeded")).toBool();
    result.standardOutput = data.value(QStringLiteral("stdout")).toString().toUtf8();
    result.standardError = data.value(QStringLiteral("stderr")).toString().toUtf8();
    result.diagnostic = data.value(QStringLiteral("diagnostic")).toString();
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        result.diagnostic = response.value(QStringLiteral("data"))
                                .toObject()
                                .value(QStringLiteral("message"))
                                .toString();
    }
    return result;
}

BackendProcessResult BackendClient::runImageJobBlocking(const QString &engine,
                                                        const QString &model,
                                                        const QString &inputPath,
                                                        const QStringList &arguments,
                                                        const QString &outputPath,
                                                        int timeoutMs) const
{
    QJsonArray jsonArguments;
    for (const QString &argument : arguments)
    {
        jsonArguments.append(argument);
    }
    const QString requestId = QStringLiteral("image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("process_image")},
        {QStringLiteral("id"), requestId},
        {QStringLiteral("engine"), engine},
        {QStringLiteral("model"), model},
        {QStringLiteral("input_path"), inputPath},
        {QStringLiteral("output_path"), outputPath},
        {QStringLiteral("args"), jsonArguments},
        {QStringLiteral("timeout_ms"), timeoutMs},
    };
    bool stopObserved = false;
    bool cancelAccepted = false;
    const QJsonObject response = CancellableRequest::run(
        this, request, timeoutMs + 5000, requestId,
        [this] { return imageJobsStopped.load(); }, &stopObserved, &cancelAccepted);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    BackendProcessResult result;
    result.started = data.value(QStringLiteral("started")).toBool();
    result.finished = data.value(QStringLiteral("finished")).toBool();
    result.exitCode = data.value(QStringLiteral("exit_code")).toInt(-1);
    result.timedOut = data.value(QStringLiteral("timed_out")).toBool();
    result.outputValid = data.value(QStringLiteral("output_valid")).toBool();
    result.success = response.value(QStringLiteral("ok")).toBool()
        && data.value(QStringLiteral("succeeded")).toBool();
    result.standardOutput = data.value(QStringLiteral("stdout")).toString().toUtf8();
    result.standardError = data.value(QStringLiteral("stderr")).toString().toUtf8();
    result.diagnostic = data.value(QStringLiteral("diagnostic")).toString();
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        result.diagnostic = response.value(QStringLiteral("data"))
                                .toObject()
                                .value(QStringLiteral("message"))
                                .toString();
    }
    if (stopObserved && cancelAccepted && result.success) {
        result.success = false;
        result.diagnostic = QStringLiteral("Image cancellation was accepted but the job reported success; outcome is unconfirmed.");
    }
    else if (stopObserved && !cancelAccepted && !result.success) {
        result.diagnostic += QStringLiteral("; image cancellation was not confirmed.");
    }
    if (stopObserved && response.value(QStringLiteral("id")).toString() != requestId)
        result.diagnostic += QStringLiteral("; image process cleanup was not confirmed; output was retained.");
    return result;
}

QJsonObject BackendClient::runCancellableImageRequest(QJsonObject request, int timeoutMs,
                                                       bool *stopObserved, bool *cancelAccepted) const
{
    quint64 generation = anime4kRetryGeneration.load();
    qint64 remaining = qMax(0, request.value(QStringLiteral("retry_count")).toInt()) + qint64(1);
    for (;;) {
        const QString id = QStringLiteral("image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        request.insert(QStringLiteral("id"), id);
        request.insert(QStringLiteral("retry_count"), int(qMin<qint64>(remaining - 1, std::numeric_limits<int>::max())));
        const qint64 perAttempt = qMax<qint64>(1, request.value(QStringLiteral("timeout_ms")).toInt());
        const int wait = int(qMin<qint64>(std::numeric_limits<int>::max(),
            qMax<qint64>(timeoutMs, perAttempt * remaining + 5000 * remaining)));
        bool observed = false, accepted = false;
        const QJsonObject response = CancellableRequest::run(this, request, wait, id,
            [this, generation] { return imageJobsStopped.load() || anime4kRetryGeneration.load() != generation; },
            &observed, &accepted);
        const quint64 nextGeneration = anime4kRetryGeneration.load();
        const bool stopped = imageJobsStopped.load();
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        const bool confirmed = response.value(QStringLiteral("id")).toString() == id
            && response.value(QStringLiteral("ok")).toBool()
            && response.value(QStringLiteral("event")).toString() == QStringLiteral("image_result")
            && data.value(QStringLiteral("finished")).toBool()
            && data.value(QStringLiteral("attempts")).isDouble();
        if (observed && accepted && !stopped && nextGeneration != generation && confirmed
            && !data.value(QStringLiteral("succeeded")).toBool()) {
            const qint64 attempts = data.value(QStringLiteral("attempts")).toInt();
            const quint64 additions = nextGeneration - generation;
            remaining = qBound<qint64>(1, remaining - attempts
                + qint64(qMin<quint64>(additions, quint64(std::numeric_limits<int>::max()))),
                std::numeric_limits<int>::max());
            generation = nextGeneration;
            continue;
        }
        if (stopObserved) *stopObserved = stopped || (observed && accepted);
        if (cancelAccepted) *cancelAccepted = accepted;
        return response;
    }
}

QJsonObject BackendClient::runAnime4kStillBlocking(
    QJsonObject request, int timeoutMs, const std::function<void(const QString &, quint64)> &poll) const
{
    const QString id = request.value(QStringLiteral("id")).toString();
    quint64 generation = anime4kRetryGeneration.load();
    quint64 cycle = 0;
    qint64 remaining = qMax(0, request.value(QStringLiteral("retry_count")).toInt()) + qint64(1);
    for (;;) {
        request.insert(QStringLiteral("retry_count"), int(qMin<qint64>(remaining - 1, std::numeric_limits<int>::max())));
        bool observed = false, accepted = false;
        QJsonObject response = CancellableRequest::run(this, request, timeoutMs, id,
            [this, generation] { return imageJobsStopped.load() || anime4kRetryGeneration.load() != generation; },
            &observed, &accepted, [&] { if (poll) poll(id, cycle); });
        const quint64 next = anime4kRetryGeneration.load();
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        const bool confirmed = response.value(QStringLiteral("id")).toString() == id
            && response.value(QStringLiteral("ok")).toBool()
            && response.value(QStringLiteral("event")).toString() == QStringLiteral("anime4k_still_result")
            && data.value(QStringLiteral("cleanup_confirmed")).toBool()
            && data.value(QStringLiteral("attempts")).isDouble();
        if (observed && accepted && !imageJobsStopped.load() && next != generation
            && confirmed && !data.value(QStringLiteral("succeeded")).toBool()) {
            remaining = qBound<qint64>(1, remaining - data.value(QStringLiteral("attempts")).toInt()
                + qint64(qMin<quint64>(next - generation, quint64(std::numeric_limits<int>::max()))),
                std::numeric_limits<int>::max());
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
    const bool reportedSuccess = result.value(QStringLiteral("succeeded")).toBool()
        || (response.value(QStringLiteral("event")).toString() == QStringLiteral("realesrgan_still_result")
            && !result.value(QStringLiteral("output_path")).toString().isEmpty());
    if (stopObserved && cancelAccepted
        && response.value(QStringLiteral("ok")).toBool()
        && reportedSuccess) {
        response.insert(QStringLiteral("ok"), false);
        response.insert(QStringLiteral("data"), QJsonObject{{QStringLiteral("message"),
            QStringLiteral("Cancellation was accepted but the image job reported success; outcome is unconfirmed.")}});
    }
    return response;
}

BackendProcessResult BackendClient::runImageStagesBlocking(
    const QString &engine,
    const QString &model,
    const QList<BackendImageStage> &stages,
    int timeoutMs,
    int retryCount,
    const QJsonObject &waifu2x,
    int plannedStages,
    const std::function<QMap<QString, QString>()> &gpuAllocator) const
{
    QJsonArray jsonStages;
    for (const BackendImageStage &stage : stages)
    {
        QJsonArray arguments;
        for (const QString &argument : stage.arguments)
        {
            arguments.append(argument);
        }
        jsonStages.append(QJsonObject{
            {QStringLiteral("input_path"), stage.inputPath},
            {QStringLiteral("output_path"), stage.outputPath},
            {QStringLiteral("args"), arguments},
        });
    }
    const QString requestId = QStringLiteral("image-stages-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QJsonObject request{
        {QStringLiteral("type"), QStringLiteral("process_image")},
        {QStringLiteral("id"), requestId},
        {QStringLiteral("engine"), engine},
        {QStringLiteral("model"), model},
        {QStringLiteral("input_path"), stages.isEmpty() ? QString() : stages.first().inputPath},
        {QStringLiteral("output_path"), stages.isEmpty() ? QString() : stages.last().outputPath},
        {QStringLiteral("args"), QJsonArray()},
        {QStringLiteral("stages"), jsonStages},
        {QStringLiteral("retry_count"), retryCount},
        {QStringLiteral("timeout_ms"), timeoutMs},
        {QStringLiteral("srmd_gpu_on_demand"), bool(gpuAllocator)},
    };
    if (!waifu2x.isEmpty()) {
        request = waifu2x;
        request.insert(QStringLiteral("type"), QStringLiteral("process_waifu2x_image"));
        request.insert(QStringLiteral("id"), requestId);
        request.insert(QStringLiteral("retry_count"), retryCount);
        request.insert(QStringLiteral("timeout_ms"), timeoutMs);
    }
    const qint64 maximum = std::numeric_limits<int>::max();
    qint64 waitMs = qMax(1, timeoutMs);
    for (qint64 factor : {qMax<qint64>(1, qMax<qint64>(stages.size(), plannedStages)),
                          qint64(qMax(0, retryCount)) + 1, qint64(gpuAllocator ? 2 : 1)})
        waitMs = waitMs > (maximum - 5000) / factor ? maximum - 5000 : waitMs * factor;
    bool stopObserved = false;
    bool cancelAccepted = false;
    QMap<qint64, QMap<QString, QString>> allocatedDevices;
    auto allocateGpu = [&] {
        if (!gpuAllocator) return;
        const QJsonObject poll = runRequestBlocking({
            {"type", "srmd_gpu_poll"}, {"id", "srmd-gpu-poll"}, {"target_id", requestId}
        }, 1000);
        const QJsonValue stageValue = poll.value("data").toObject().value("stage");
        if (!poll.value("ok").toBool() || !stageValue.isDouble()) return;
        const int stage = stageValue.toInt(-1);
        if (stage < 0 || stage >= stages.size()) return;
        const QJsonValue generationValue = poll.value("data").toObject().value("generation");
        const double generation = generationValue.toDouble(-1);
        if (!generationValue.isDouble() || generation < 1 || generation > 9007199254740991.0
            || double(qint64(generation)) != generation) return;
        const qint64 key = qint64(generation);
        if (!allocatedDevices.contains(key))
            allocatedDevices.insert(key, gpuAllocator());
        const auto device = allocatedDevices.value(key);
        runRequestBlocking({
            {"type", "srmd_gpu_supply"}, {"id", "srmd-gpu-supply"}, {"target_id", requestId},
            {"stage", stage}, {"generation", generation}, {"gpu", device.value("ID")}, {"tile", device.value("TileSize")}
        }, 1000);
    };
    const QJsonObject response = CancellableRequest::run(
        this, request, int(waitMs + 5000), requestId,
        [this] { return imageJobsStopped.load(); }, &stopObserved, &cancelAccepted, allocateGpu);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    BackendProcessResult result;
    result.started = data.value(QStringLiteral("started")).toBool();
    result.finished = data.value(QStringLiteral("finished")).toBool();
    result.exitCode = data.value(QStringLiteral("exit_code")).toInt(-1);
    result.timedOut = data.value(QStringLiteral("timed_out")).toBool();
    result.outputValid = data.value(QStringLiteral("output_valid")).toBool();
    result.success = response.value(QStringLiteral("ok")).toBool()
        && data.value(QStringLiteral("succeeded")).toBool();
    result.standardOutput = data.value(QStringLiteral("stdout")).toString().toUtf8();
    result.standardError = data.value(QStringLiteral("stderr")).toString().toUtf8();
    result.diagnostic = data.value(QStringLiteral("diagnostic")).toString();
    result.imageScale = data.value(QStringLiteral("scale")).toInt();
    result.imageOutput = data.value(QStringLiteral("output_path")).toString();
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        result.diagnostic = response.value(QStringLiteral("data"))
                                .toObject()
                                .value(QStringLiteral("message"))
                                .toString();
    }
    if (stopObserved && cancelAccepted && result.success) {
        result.success = false;
        result.diagnostic = QStringLiteral("Image cancellation was accepted but the job reported success; outcome is unconfirmed.");
    }
    else if (stopObserved && !cancelAccepted && !result.success) {
        result.diagnostic += QStringLiteral("; image cancellation was not confirmed.");
    }
    if (stopObserved && response.value(QStringLiteral("id")).toString() != requestId)
        result.diagnostic += QStringLiteral("; image process cleanup was not confirmed; output was retained.");
    return result;
}

BackendProcessResult BackendClient::runFramesBlocking(
    const QString &model, const QString &inputPath, const QString &outputPath,
    const QStringList &arguments, int timeoutMs, int expectedFrames, int retryCount,
    const QString &requestId, const std::atomic_bool *stopRequested) const
{
    return runFramesBlocking(QString(), model,
        inputPath, outputPath, arguments, timeoutMs, expectedFrames, retryCount,
        requestId, stopRequested);
}

BackendProcessResult BackendClient::runFramesBlocking(
    const QString &engine, const QString &model, const QString &inputPath,
    const QString &outputPath, const QStringList &arguments, int timeoutMs,
    int expectedFrames, int retryCount, const QString &requestId,
    const std::atomic_bool *stopRequested) const
{
    if (QCoreApplication::instance()
        && QThread::currentThread() == QCoreApplication::instance()->thread())
    {
        BackendProcessResult result;
        result.diagnostic = QStringLiteral("Frame processing must run off the UI thread.");
        return result;
    }
    const QJsonObject request = FrameRequest::make(
        requestId.isEmpty() ? FrameRequest::newId() : requestId,
        engine, model, inputPath, outputPath, arguments, timeoutMs, expectedFrames, retryCount);
    const qint64 waitMs = qint64(qMax(1, timeoutMs)) + 5000;
    return FrameRequest::result(runRequestBlocking(
        request, int(qMin(waitMs, qint64(std::numeric_limits<int>::max()))), stopRequested));
}

bool BackendClient::cancelFramesBlocking(const QString &targetId) const
{
    if (targetId.isEmpty() || (QCoreApplication::instance()
        && QThread::currentThread() == QCoreApplication::instance()->thread())) return false;
    // runRequestBlocking creates an independent private socket, so cancellation
    // can be delivered while the original process_frames response is pending.
    return FrameRequest::cancellationAccepted(runRequestBlocking(
        FrameRequest::cancel(FrameRequest::newId(), targetId), 3000));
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
        runtimeSnapshot = {};
        snapshotApplicationDirectory = applicationDirectory;
    }
    runtimeSnapshotId = QStringLiteral("runtime-snapshot-%1").arg(nextRequestId++);
    send({{QStringLiteral("type"), QStringLiteral("runtime_snapshot")},
          {QStringLiteral("id"), runtimeSnapshotId},
          {QStringLiteral("application_directory"), applicationDirectory}});
}

QJsonObject BackendClient::runtimeLayout(int choice, const QString &applicationDirectory) const
{
    QMutexLocker locker(&runtimeMutex);
    if (snapshotApplicationDirectory != applicationDirectory) return {};
    const QString engine = runtimeSnapshot.value(QStringLiteral("choices")).toObject()
                               .value(QString::number(choice)).toString();
    if (engine.isEmpty()) return {};
    return runtimeSnapshot.value(QStringLiteral("layouts")).toObject().value(engine).toObject();
}

QJsonObject BackendClient::componentInventory() const
{
    QMutexLocker locker(&runtimeMutex);
    return runtimeSnapshot.value(QStringLiteral("inventory")).toObject();
}

bool BackendClient::runtimeSnapshotReady() const
{
    QMutexLocker locker(&runtimeMutex);
    return !runtimeSnapshot.isEmpty();
}

bool BackendClient::hasCapability(const QString &capability) const
{
    QMutexLocker locker(&runtimeMutex);
    return capabilities.contains(capability);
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

bool BackendClient::requestFileEstimate(QJsonObject request)
{
    if (!isConnected() || fileEstimatePending)
        return false;
    request.insert(QStringLiteral("type"), QStringLiteral("queue_progress"));
    fileEstimateRequestId = QStringLiteral("file-progress-estimate-%1").arg(nextRequestId++);
    request.insert(QStringLiteral("id"), fileEstimateRequestId);
    fileEstimateGeneration = request.take(QStringLiteral("generation")).toDouble();
    fileEstimatePending = true;
    send(request);
    return true;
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
            const QJsonObject data = event.value(QStringLiteral("data")).toObject();
            const QJsonObject layouts = data.value(QStringLiteral("layouts")).toObject();
            const QJsonObject choices = data.value(QStringLiteral("choices")).toObject();
            const QJsonObject inventory = data.value(QStringLiteral("inventory")).toObject();
            const QJsonValue requiredValue = data.value(QStringLiteral("required_layouts"));
            const QJsonArray required = requiredValue.toArray();
            QSet<QString> seen;
            bool validLayouts = data.value(QStringLiteral("layouts")).isObject()
                && requiredValue.isArray() && !required.isEmpty()
                && layouts.size() >= required.size();
            for (auto it = layouts.constBegin(); it != layouts.constEnd(); ++it)
            {
                const QJsonObject layout = it.value().toObject();
                validLayouts = validLayouts && !it.key().isEmpty() && it.value().isObject()
                    && layout.value(QStringLiteral("directory")).isString()
                    && layout.value(QStringLiteral("executable")).isString()
                    && layout.value(QStringLiteral("runtime_directory")).isString()
                    && layout.value(QStringLiteral("model_directory")).isString()
                    && layout.value(QStringLiteral("available")).isBool()
                    && layout.value(QStringLiteral("missing")).isArray()
                    && layout.value(QStringLiteral("install_instruction")).isString();
            }
            for (const QJsonValue &entry : required)
            {
                const QString engine = entry.toString();
                const QJsonValue layoutValue = layouts.value(engine);
                const QJsonObject layout = layoutValue.toObject();
                validLayouts = validLayouts && entry.isString() && !engine.isEmpty()
                    && !seen.contains(engine) && layoutValue.isObject()
                    && layout.value(QStringLiteral("directory")).isString()
                    && layout.value(QStringLiteral("executable")).isString()
                    && layout.value(QStringLiteral("runtime_directory")).isString()
                    && layout.value(QStringLiteral("model_directory")).isString()
                    && layout.value(QStringLiteral("available")).isBool()
                    && layout.value(QStringLiteral("missing")).isArray()
                    && layout.value(QStringLiteral("install_instruction")).isString();
                seen.insert(engine);
            }
            QSet<QString> mappedEngines;
            validLayouts = validLayouts && data.value(QStringLiteral("choices")).isObject()
                && choices.size() == required.size();
            for (int choice = 0; choice < choices.size(); ++choice)
            {
                const QJsonValue value = choices.value(QString::number(choice));
                const QString engine = value.toString();
                validLayouts = validLayouts && value.isString() && seen.contains(engine)
                    && !mappedEngines.contains(engine);
                mappedEngines.insert(engine);
            }
            if (!event.value(QStringLiteral("ok")).toBool()
                || event.value(QStringLiteral("event")).toString() != QStringLiteral("runtime_snapshot")
                || !validLayouts
                || !inventory.value(QStringLiteral("missing_distributable")).isBool()
                || !inventory.value(QStringLiteral("missing_proprietary")).isBool())
            {
                emit unavailable(QStringLiteral("Runtime discovery failed: ")
                    + data.value(QStringLiteral("message")).toString());
            }
            else
            {
                {
                    QMutexLocker locker(&runtimeMutex);
                    runtimeSnapshot = data;
                }
                emit runtimeSnapshotReadyChanged();
            }
        }
        if (id.startsWith(QStringLiteral("promotion-")))
        {
            if (event.value(QStringLiteral("ok")).toBool()
                && event.value(QStringLiteral("event")).toString() == QStringLiteral("promotion_decision"))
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
                const QString action = data.value(QStringLiteral("action")).toString();
                if (action == QStringLiteral("reset") || action == QStringLiteral("advance")
                    || action == QStringLiteral("complete") || action == QStringLiteral("restore"))
                {
                    acknowledgedCurrent = data.value(QStringLiteral("current")).toInt();
                    acknowledgedTotal = data.value(QStringLiteral("total")).toInt();
                }
                data.insert(QStringLiteral("generation"), request.value(QStringLiteral("generation")));
                emit uiProgress(data);
                sendNextUiProgress();
            }
            else
            {
                const QString message = event.value(QStringLiteral("data")).toObject()
                                            .value(QStringLiteral("message")).toString();
                if (message == QStringLiteral("progress sequence is out of order"))
                {
                    emit unavailable(QStringLiteral("Progress state was lost; restoring queued updates."));
                    recoverUiProgress();
                    continue;
                }
                const QString action = progressRequests.dequeue().value(QStringLiteral("action")).toString();
                emit unavailable(QStringLiteral("Progress update failed (%1): ").arg(action)
                    + message);
                if (action == QStringLiteral("restore"))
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
            if (event.value("ok").toBool() && event.value("event").toString() == "current_progress"
                && data.value("item").isDouble() && data.value("active").isBool() && data.value("total").isDouble()
                && data.value("finished").isDouble() && data.value("elapsed").isDouble()
                && data.value("changed").isBool() && data.value("available").isBool()
                && data.value("eta").isDouble()) {
                QJsonObject snapshot = data;
                snapshot.insert("generation", request.value("generation"));
                currentProgressCheckpoint = snapshot;
                emit currentProgress(snapshot);
                sendNextCurrentProgress();
            } else {
                if (data.value("message").toString() == "current-file progress sequence is out of order") {
                    recoverCurrentProgress(request);
                    continue;
                }
                currentProgressRequests.prepend(request);
                currentProgressFailed = true;
                emit unavailable(QStringLiteral("Current-file progress failed: ") + data.value("message").toString());
            }
        }
        if (fileEstimatePending && id == fileEstimateRequestId)
        {
            fileEstimatePending = false;
            fileEstimateRequestId.clear();
            if (event.value(QStringLiteral("ok")).toBool())
            {
                QJsonObject data = event.value(QStringLiteral("data")).toObject();
                data.insert(QStringLiteral("generation"), fileEstimateGeneration);
                emit fileEstimate(data);
            }
            else
                emit unavailable(QStringLiteral("Unable to estimate file progress: ")
                    + event.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString());
        }
        if (event.value(QStringLiteral("event")).toString() == QStringLiteral("runtime"))
        {
            QMap<QString, QJsonObject> records;
            const QJsonArray values = event.value(QStringLiteral("data"))
                                          .toObject()
                                          .value(QStringLiteral("runtimes"))
                                          .toArray();
            for (const QJsonValue &value : values)
            {
                const QJsonObject record = value.toObject();
                const QString engine = record.value(QStringLiteral("engine")).toString();
                if (!engine.isEmpty())
                {
                    records.insert(engine, record);
                }
            }
            {
                QMutexLocker locker(&runtimeMutex);
                runtimeRecords = records;
            }
            emit runtimeReady();
        }
        if (event.value(QStringLiteral("event")).toString() == QStringLiteral("models"))
        {
            QMap<QString, QJsonObject> records;
            const QJsonArray values = event.value(QStringLiteral("data"))
                                          .toObject()
                                          .value(QStringLiteral("models"))
                                          .toArray();
            for (const QJsonValue &value : values)
            {
                const QJsonObject record = value.toObject();
                const QString name = record.value(QStringLiteral("name")).toString();
                if (!name.isEmpty())
                {
                    records.insert(name, record);
                }
            }
            {
                QMutexLocker locker(&modelMutex);
                modelRecords = records;
            }
            emit modelsReady();
        }
        emit eventReceived(event);
        if (event.value(QStringLiteral("event")).toString() == QStringLiteral("hello")
            && event.value(QStringLiteral("ok")).toBool())
        {
            QSet<QString> values;
            for (const QJsonValue &value : event.value(QStringLiteral("data")).toObject()
                                               .value(QStringLiteral("capabilities")).toArray())
                if (value.isString()) values.insert(value.toString());
            {
                QMutexLocker locker(&runtimeMutex);
                capabilities = values;
            }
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

QJsonObject BackendClient::runtimeRecord(const QString &engine) const
{
    QMutexLocker locker(&runtimeMutex);
    return runtimeRecords.value(engine);
}
