#ifndef IMAGE2X_FRAME_REQUEST_H
#define IMAGE2X_FRAME_REQUEST_H

#include "backend_client.h"

#include <QJsonArray>
#include <QUuid>

namespace FrameRequest
{
#ifdef QT_TESTLIB_LIB
bool legacyFixtureSuccess(const QJsonObject &data);
#endif
inline bool retryCount(BackendClient *backend, int attempts, bool autoAdjust,
                       bool multiThread, int *count, QString *error)
{
    const QJsonObject response = backend->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_frame_retries")},
        {QStringLiteral("id"), QStringLiteral("frame-retries")},
        {QStringLiteral("attempts"), attempts},
        {QStringLiteral("auto_adjust"), autoAdjust},
        {QStringLiteral("multi_thread"), multiThread}
    }, 3000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || !data.value(QStringLiteral("retry_count")).isDouble())
    {
        *error = data.value(QStringLiteral("message")).toString();
        if (error->isEmpty()) *error = QStringLiteral("Invalid retry planning response.");
        return false;
    }
    *count = data.value(QStringLiteral("retry_count")).toInt(-1);
    return true;
}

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

inline QJsonObject plan(BackendClient *client, const JobSettings &settings,
                        const QString &input, const QString &output,
                        int sourceFrames, int targetFrames, bool automaticUhd)
{
    if (!client) return {};
    const QJsonObject response = client->runRequestBlocking({
        {"type", "plan_frames"}, {"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"engine_index", settings.engineIndex}, {"model", settings.model},
        {"options", QJsonArray::fromStringList(settings.options)},
        {"fps_multiple", settings.fpsMultiple}, {"source_frames", sourceFrames},
        {"target_frames", targetFrames}, {"automatic_uhd", automaticUhd},
        {"input_path", input}, {"output_path", output}
    }, 3000);
    if (!response.value("ok").toBool() || response.value("event").toString() != "frame_plan")
        return {};
    return response.value("data").toObject();
}

inline QString newId()
{
    return QStringLiteral("frames-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

// The core owns the IFRNet argv and the automatic-UHD decision; the caller
// supplies the inspected frame dimensions and the widget values.
inline QJsonObject config(const BackendClient *client, QJsonObject values)
{
    if (!client) return {};
    const QString id = QStringLiteral("frame-config-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    values.insert(QStringLiteral("type"), QStringLiteral("frame_config"));
    values.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(values, 3000);
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("frame_config"))
        return {};
    return response.value("data").toObject();
}

// One entry per doubling pass, with the exact source and output folders.
inline QJsonArray rounds(const BackendClient *client, QJsonObject values)
{
    if (!client) return {};
    const QString id = QStringLiteral("frame-rounds-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    values.insert(QStringLiteral("type"), QStringLiteral("frame_rounds"));
    values.insert(QStringLiteral("id"), id);
    const QJsonObject response = client->runRequestBlocking(values, 3000);
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("frame_rounds"))
        return {};
    return response.value("data").toObject().value("rounds").toArray();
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
    QJsonObject request{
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
    if (engine.isNull()) request.remove(QStringLiteral("engine"));
    return request;
}

inline QJsonObject make(const QString &id, const QString &model,
                        const QString &inputPath, const QString &outputPath,
                        const QStringList &arguments, int timeoutMs,
                        int expectedFrames, int retryCount)
{
#ifdef QT_TESTLIB_LIB
    const JobSettings legacy{3, model, {}, 2, retryCount, false};
    return make(id, legacy.engine(), model, inputPath, outputPath,
                arguments, timeoutMs, expectedFrames, retryCount);
#else
    return make(id, QString(), model, inputPath, outputPath,
                arguments, timeoutMs, expectedFrames, retryCount);
#endif
}

inline BackendProcessResult result(const QJsonObject &response)
{
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    BackendProcessResult result;
    result.started = data.value(QStringLiteral("started")).toBool();
    result.finished = data.value(QStringLiteral("finished")).toBool();
    result.exitCode = data.value(QStringLiteral("exit_code")).toInt(-1);
    result.timedOut = data.value(QStringLiteral("timed_out")).toBool();
    result.outputValid = data.value(QStringLiteral("output_valid")).toBool();
    result.success = response.value(QStringLiteral("ok")).toBool()
        && response.value(QStringLiteral("event")).toString() == QStringLiteral("process_frames")
        && (data.value(QStringLiteral("succeeded")).toBool()
#ifdef QT_TESTLIB_LIB
            || (!data.contains(QStringLiteral("succeeded")) && legacyFixtureSuccess(data))
#endif
            );
    result.standardOutput = data.value(QStringLiteral("stdout")).toString().toUtf8();
    result.standardError = data.value(QStringLiteral("stderr")).toString().toUtf8();
    result.diagnostic = data.value(QStringLiteral("diagnostic")).toString();
    if (!response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("process_frames"))
    {
        result.outputValid = false;
        const QString message = data.value(QStringLiteral("message")).toString();
        if (!message.isEmpty()) result.diagnostic = message;
        if (result.diagnostic.isEmpty())
            result.diagnostic = QStringLiteral("Invalid Rust frame-processing response.");
    }
    return result;
}

}

#ifdef QT_TESTLIB_LIB
#include "../test_support/frame_gpu_probe.h"
#endif

#endif
