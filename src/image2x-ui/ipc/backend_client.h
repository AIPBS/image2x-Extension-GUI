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
#include <atomic>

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
    void listModels();
    void sendRequest(const QJsonObject &request) { send(request); }
    void validateRuntime();
    void requestSupporters(const QString &requestId);
    void requestRuntimeSnapshot(const QString &applicationDirectory);
    QJsonObject runtimeLayout(int choice, const QString &applicationDirectory) const;
    QJsonObject componentInventory() const;
    bool runtimeSnapshotReady() const;
    bool hasCapability(const QString &capability) const;
    void requestPromotion(bool firstStart);
    void queueUiProgress(QJsonObject request);
    void requestUiEstimate(quint64 elapsed);
    void invalidateProgressEstimates();
    quint64 progressGeneration() const { return progressGenerationValue; }
    bool requestFileEstimate(QJsonObject request);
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
                                                int retryCount) const;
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
    void runtimeReady();
    void modelsReady();
    void eventReceived(const QJsonObject &event);
    void unavailable(const QString &message);
    void uiProgress(const QJsonObject &data);
    void fileEstimate(const QJsonObject &data);
    void runtimeSnapshotReadyChanged();
    void promotionDecision(const QJsonObject &data);

private slots:
    void connectSocket();
    void readSocket();
    void sendNextUiProgress();
    void sendPendingPromotions();

private:
    void send(const QJsonObject &request);
    void recoverUiProgress();
    QJsonObject runtimeRecord(const QString &engine) const;

    QProcess backendProcess;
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
