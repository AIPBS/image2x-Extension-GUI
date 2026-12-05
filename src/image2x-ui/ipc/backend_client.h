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

#ifndef IMAGE2X_BACKEND_CLIENT_H
#define IMAGE2X_BACKEND_CLIENT_H

#include <QJsonObject>
#include <QList>
#include <QLocalSocket>
#include <QMap>
#include <QMutex>
#include <QProcess>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <atomic>
#include <functional>

struct BackendProcessResult
{
    bool started = false;
    bool finished = false;
    int exitCode = -1;
    bool timedOut = false;
    bool outputValid = false;
    bool success = false;
    QByteArray standardOutput;
    QByteArray standardError;
    QString diagnostic;
    int imageScale = 0;
    QString imageOutput;

    bool succeeded() const
    {
        return success;
    }
};

struct BackendImageStage
{
    QString inputPath;
    QString outputPath;
    QStringList arguments;
};

class BackendClient final : public QObject
{
    Q_OBJECT

public:
    explicit BackendClient(QObject *parent = nullptr);
    ~BackendClient() override;

    bool start(const QString &executablePath, const QString &applicationDirectory);
    void stop();
    bool restartForRecovery();
    void listModels();
    void sendRequest(const QJsonObject &request) { send(request); }
    void validateRuntime();
    void requestSupporters(const QString &requestId);
    void requestRuntimeSnapshot(const QString &applicationDirectory);
    QJsonObject runtimeLayout(int choice, const QString &applicationDirectory) const;
    QJsonObject componentInventory() const;
    bool runtimeSnapshotReady() const;
    bool hasCapability(const QString &capability) const;
    QStringList capabilityList() const;
    void requestPromotion(bool firstStart);
    void queueUiProgress(QJsonObject request);
    void requestUiEstimate(quint64 elapsed);
    void invalidateProgressEstimates();
    quint64 progressGeneration() const { return progressGenerationValue; }
    bool requestFileEstimate(QJsonObject request);
    void queueCurrentProgress(QJsonObject request, quint64 generation);
    void allowCurrentProgressRecovery() { currentProgressRecoveryAllowed = true; }
    bool isConnected() const;
    QString socketName() const { return socketPath; }
    bool hasRuntimeRecords() const;
    bool runtimeAvailable(const QString &engine) const;
    QString runtimeDirectory(const QString &engine) const;
    QString runtimeExecutable(const QString &engine) const;
    QStringList runtimeMissing(const QString &engine) const;
    bool hasModelRecords() const;
    bool modelAvailable(const QString &model) const;
    QString modelRoot(const QString &model) const;
    QJsonObject runRequestBlocking(const QJsonObject &request, int timeoutMs,
                                  const std::atomic_bool *stopRequested = nullptr) const;
    QJsonObject runDestructiveBlocking(QJsonObject request, int timeoutMs);
    BackendProcessResult runCommandBlocking(const QString &program,
                                            const QStringList &arguments,
                                            const QString &workingDirectory,
                                            const QString &outputPath,
                                            int timeoutMs) const;
    BackendProcessResult runImageJobBlocking(const QString &engine,
                                             const QString &model,
                                             const QString &inputPath,
                                             const QStringList &arguments,
                                             const QString &outputPath,
                                             int timeoutMs) const;
    BackendProcessResult runImageStagesBlocking(const QString &engine,
                                                const QString &model,
                                                const QList<BackendImageStage> &stages,
                                                int timeoutMs,
                                                int retryCount,
                                                const QJsonObject &waifu2x = QJsonObject(),
                                                int plannedStages = 0,
                                                const std::function<QMap<QString, QString>()> &gpuAllocator = {}) const;
    void setImageJobsStopped(bool stopped) { imageJobsStopped.store(stopped); }
    void forceRetryAnime4k() { anime4kRetryGeneration.fetch_add(1); }
    QJsonObject runCancellableImageRequest(QJsonObject request, int timeoutMs,
                                           bool *stopObserved, bool *cancelAccepted) const;
    QJsonObject runWaifuImageBlocking(QJsonObject request, int timeoutMs,
                                      const std::function<void(const QString &)> &poll) const;
    QJsonObject runAnime4kStillBlocking(QJsonObject request, int timeoutMs,
                                       const std::function<void(const QString &, quint64)> &poll) const;
    BackendProcessResult runFramesBlocking(const QString &model,
                                          const QString &inputPath,
                                          const QString &outputPath,
                                          const QStringList &arguments,
                                          int timeoutMs,
                                          int expectedFrames,
                                          int retryCount,
                                          const QString &requestId = QString(),
                                          const std::atomic_bool *stopRequested = nullptr) const;
    bool cancelFramesBlocking(const QString &targetId) const;
    BackendProcessResult runFramesBlocking(const QString &engine,
                                          const QString &model,
                                          const QString &inputPath,
                                          const QString &outputPath,
                                          const QStringList &arguments,
                                          int timeoutMs,
                                          int expectedFrames,
                                          int retryCount,
                                          const QString &requestId = QString(),
                                          const std::atomic_bool *stopRequested = nullptr) const;

signals:
    void ready();
    void backendStopped();
    void runtimeReady();
    void modelsReady();
    void eventReceived(const QJsonObject &event);
    void unavailable(const QString &message);
    void uiProgress(const QJsonObject &data);
    void fileEstimate(const QJsonObject &data);
    void currentProgress(const QJsonObject &data);
    void currentProgressStorageFailure(const QString &message);
    void runtimeSnapshotReadyChanged();
    void promotionDecision(const QJsonObject &data);

private slots:
    void connectSocket();
    void readSocket();
    void sendNextUiProgress();
    void sendPendingPromotions();

private:
    std::atomic_bool imageJobsStopped{false};
    std::atomic<quint64> anime4kRetryGeneration{0};
    void send(const QJsonObject &request);
    void recoverUiProgress();
    void sendNextCurrentProgress();
    void recoverCurrentProgress(const QJsonObject &rejected);
    QJsonObject runtimeRecord(const QString &engine) const;

    QProcess backendProcess;
    bool stopping = false;
    // The private journal survives backend restarts but not the owning UI session.
    QTemporaryDir resolutionJournalDirectory;
    QLocalSocket socket;
    QString socketPath;
    QByteArray pendingData;
    quint64 nextRequestId = 1;
    QString progressSession;
    quint64 progressSequence = 0;
    quint64 progressGenerationValue = 0;
    int acknowledgedCurrent = 0;
    int acknowledgedTotal = 0;
    QQueue<QJsonObject> progressRequests;
    bool progressInFlight = false;
    bool fileEstimatePending = false;
    double fileEstimateGeneration = 0;
    QString fileEstimateRequestId;
    QString currentProgressSession;
    quint64 currentProgressSequence = 0;
    QQueue<QJsonObject> currentProgressRequests;
    bool currentProgressInFlight = false;
    bool currentProgressFailed = false;
    bool currentProgressRecoveryAllowed = true;
    QJsonObject currentProgressCheckpoint;
    // The client owns the private spill file until all queued updates are acknowledged.
    QTemporaryFile currentProgressSpool;
    qint64 currentProgressSpoolRead = 0;
    qint64 currentProgressSpoolEnd = 0;
    QJsonObject currentProgressRejected;
    mutable QMutex runtimeMutex;
    QMap<QString, QJsonObject> runtimeRecords;
    QJsonObject runtimeSnapshot;
    QSet<QString> capabilities;
    QString snapshotApplicationDirectory;
    QString runtimeSnapshotId;
    QQueue<bool> pendingPromotions;
    mutable QMutex modelMutex;
    QMap<QString, QJsonObject> modelRecords;
};

#endif
