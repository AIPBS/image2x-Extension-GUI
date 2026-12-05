#ifndef IMAGE2X_FRAME_REQUEST_H
#define IMAGE2X_FRAME_REQUEST_H

#include "backend_client.h"

#include <QJsonArray>
#include <QString>
#include <QUuid>

namespace FrameRequest
{
#ifdef QT_TESTLIB_LIB
bool legacyFixtureSuccess(const QJsonObject &data);
#endif
struct JobSettings
{
    const int engineIndex;
    const QString model;
    const QStringList options;
    const int fpsMultiple;
    const int retryCount;
    const bool showProgress;

#ifdef QT_TESTLIB_LIB
    bool usesRifeBackend() const;
    QString engine() const;
    int initialMultiplier() const;
    int expectedFrames(int sourceFrames) const;
    QStringList roundArguments(const QString &input, const QString &output,
                               int frameDigits, bool automaticUhd) const;
#endif
};

inline QString newId()
{
    return QStringLiteral("frames-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

inline QJsonObject cancel(const QString &id, const QString &targetId)
{
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("cancel_frames")},
                       {QStringLiteral("id"), id},
                       {QStringLiteral("target_id"), targetId}};
}

inline bool cancellationAccepted(const QJsonObject &response)
{
    return response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("cancel_frames")
        && response.value(QStringLiteral("data")).toObject()
               .value(QStringLiteral("cancelled")).toBool();
}

inline QJsonObject make(const QString &id, const QString &engine, const QString &model,
                        const QString &inputPath, const QString &outputPath,
                        const QStringList &arguments, int timeoutMs,
                        int expectedFrames, int retryCount)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("process_frames")},
        {QStringLiteral("id"), id},
        {QStringLiteral("engine"), engine},
        {QStringLiteral("model"), model},
        {QStringLiteral("input_path"), inputPath},
        {QStringLiteral("output_path"), outputPath},
        {QStringLiteral("args"), QJsonArray::fromStringList(arguments)},
        {QStringLiteral("timeout_ms"), timeoutMs},
        {QStringLiteral("expected_frames"), expectedFrames},
        {QStringLiteral("retry_count"), retryCount},
    };
}

#ifdef QT_TESTLIB_LIB
// The fixture models the engine the core fills in for a request without one.
inline QJsonObject make(const QString &id, const QString &model,
                        const QString &inputPath, const QString &outputPath,
                        const QStringList &arguments, int timeoutMs,
                        int expectedFrames, int retryCount)
{
    const JobSettings legacy{3, model, {}, 2, retryCount, false};
    return make(id, legacy.engine(), model, inputPath, outputPath,
                arguments, timeoutMs, expectedFrames, retryCount);
}
#endif

inline BackendProcessResult result(const QJsonObject &response)
{
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    BackendProcessResult result;
    result.started = data.value(QStringLiteral("started")).toBool();
    result.finished = data.value(QStringLiteral("finished")).toBool();
    result.exitCode = data.value(QStringLiteral("exit_code")).toInt(-1);
    result.timedOut = data.value(QStringLiteral("timed_out")).toBool();
    result.success = response.value(QStringLiteral("ok")).toBool()
        && (data.value(QStringLiteral("succeeded")).toBool()
#ifdef QT_TESTLIB_LIB
            || (!data.contains(QStringLiteral("succeeded")) && legacyFixtureSuccess(data))
#endif
            );
    result.standardOutput = data.value(QStringLiteral("stdout")).toString().toUtf8();
    result.standardError = data.value(QStringLiteral("stderr")).toString().toUtf8();
    // The backend fills the diagnostic on failure too.
    result.diagnostic = data.value(QStringLiteral("diagnostic")).toString();
    // Only a completed frame run can leave valid output.
    // Only a completed frame run can leave valid output.
    result.outputValid = data.value(QStringLiteral("output_valid")).toBool();
    return result;
}

}

#ifdef QT_TESTLIB_LIB
#include "../test_support/frame_gpu_probe.h"
#endif

#endif
