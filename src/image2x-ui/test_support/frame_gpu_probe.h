#ifndef IMAGE2X_FRAME_GPU_PROBE_H
#define IMAGE2X_FRAME_GPU_PROBE_H

#include "engine_test_runner.h"
#ifdef QT_TESTLIB_LIB
#include "../ipc/frame_request.h"
#include <QFileInfo>
#include <QImageReader>
#endif
#include <QDir>
#include <QImage>
#include <QTemporaryDir>

namespace FrameGpuProbe
{
class Inputs
{
public:
    explicit Inputs(const QString &directoryTemplate = QDir::tempPath() + QStringLiteral("/image2x-frame-gpu-XXXXXX"))
        : directory(directoryTemplate)
    {
    }

    bool prepare()
    {
        if (!directory.isValid())
        {
            error = QStringLiteral("Could not create temporary frame-GPU probe directory: %1")
                .arg(directory.errorString());
            return false;
        }
        QImage first(32, 32, QImage::Format_RGB32);
        QImage second(32, 32, QImage::Format_RGB32);
        first.fill(Qt::white);
        second.fill(Qt::black);
        if (!first.save(input0(), "PNG") || !second.save(input1(), "PNG")
            || !EngineTestRunner::isValidImage(input0()) || !EngineTestRunner::isValidImage(input1()))
        {
            error = QStringLiteral("Could not save valid PNG inputs for frame-GPU detection.");
            return false;
        }
        error.clear();
        return true;
    }

    QString input0() const { return directory.filePath(QStringLiteral("frame0.png")); }
    QString input1() const { return directory.filePath(QStringLiteral("frame1.png")); }
    QString output() const { return directory.filePath(QStringLiteral("result.png")); }
    QString diagnostic() const { return error; }

private:
    QTemporaryDir directory;
    QString error;
};

struct Mapping
{
    QString engine;
    QString model;
    int tileSize = 0;
};

inline Mapping mapping(int engineIndex)
{
    switch (engineIndex)
    {
        case 0: return {QStringLiteral("rife-ncnn-vulkan"), QStringLiteral("rife-v2.4"), 0};
        case 1: return {QStringLiteral("cain-ncnn-vulkan"), QStringLiteral("cain"), 0};
        case 2: return {QStringLiteral("dain-ncnn-vulkan"), QStringLiteral("best"), 128};
        case 3: return {QStringLiteral("ifrnet-ncnn-vulkan"), QStringLiteral("IFRNet_Vimeo90K"), 0};
        default: return {};
    }
}

inline EngineTestRequest request(const Mapping &mapping, const QString &executable,
                                 const QString &directory, const QString &input0,
                                 const QString &input1, const QString &output, int gpuId)
{
    EngineTestRequest request;
    request.name = mapping.engine + QStringLiteral(" GPU %1").arg(gpuId);
    request.executable = executable;
    request.workingDirectory = directory;
    request.outputPath = output;
    request.timeoutMs = 60000;
    request.device = EngineTestDevice::HardwareGpu;
    request.arguments = QStringList{QStringLiteral("-0"), input0, QStringLiteral("-1"), input1,
                         QStringLiteral("-o"), output, QStringLiteral("-g"), QString::number(gpuId),
                         QStringLiteral("-j"), QStringLiteral("1:1:1"),
                         QStringLiteral("-m"), mapping.model};
    if (mapping.tileSize > 0)
        request.arguments.append({QStringLiteral("-t"), QString::number(mapping.tileSize)});
    return request;
}

inline bool accepted(int gpuId, const EngineTestResult &result, const QString &output)
{
    return gpuId >= 0 && result.passed && result.started && result.finished
        && result.exitCode == 0 && result.outputValid && result.deviceAccepted
        && !result.deviceName.isEmpty() && !EngineTestRunner::isSoftwareDevice(result.deviceName)
        && EngineTestRunner::isValidImage(output);
}
}

#ifdef QT_TESTLIB_LIB
// Legacy fixture behavior only; production policy lives in Rust.
namespace FrameRequest {
inline bool legacyFixtureSuccess(const QJsonObject &data)
{
    return data.value("started").toBool() && data.value("finished").toBool()
        && data.value("exit_code").toInt(-1) == 0 && !data.value("timed_out").toBool()
        && data.value("output_valid").toBool();
}

inline QString modelForEngine(int index, const QString &model)
{
    return index == 1 ? QStringLiteral("cain") : index == 2 ? QStringLiteral("best") : model;
}

inline bool JobSettings::usesRifeBackend() const { return engineIndex == 0; }

inline QString JobSettings::engine() const
{
    switch (engineIndex) {
    case 0: return QStringLiteral("rife-ncnn-vulkan");
    case 1: return QStringLiteral("cain-ncnn-vulkan");
    case 2: return QStringLiteral("dain-ncnn-vulkan");
    case 3: return QStringLiteral("ifrnet-ncnn-vulkan");
    default: return {};
    }
}

inline int JobSettings::initialMultiplier() const { return engineIndex == 2 ? fpsMultiple : 2; }
inline int JobSettings::expectedFrames(int sourceFrames) const { return sourceFrames * initialMultiplier(); }

inline QStringList JobSettings::roundArguments(const QString &input, const QString &output,
                                               int frameDigits, bool automaticUhd) const
{
    QStringList args{QStringLiteral("-i"), input, QStringLiteral("-o"), output,
                     QStringLiteral("-f"), QStringLiteral("%0") + QString::number(frameDigits) + QStringLiteral("d.png")};
    args.append(options);
    if (usesRifeBackend() && automaticUhd && !args.contains(QStringLiteral("-u")))
        args.append(QStringLiteral("-u"));
    return args;
}

inline bool validOutput(const QString &directory, int expectedFrames)
{
    const QFileInfoList frames = QDir(directory).entryInfoList(QDir::Files);
    if (expectedFrames <= 0 || frames.size() != expectedFrames) return false;
    for (const QFileInfo &frame : frames) {
        QImageReader reader(frame.absoluteFilePath());
        if (frame.size() <= 0 || reader.read().isNull()) return false;
    }
    return true;
}
}
#endif

#endif
