#include "runtime_dependencies.h"
#include "../ipc/backend_client.h"

#include <QDebug>
#include <QJsonArray>
#include <QCoreApplication>
#include <QThread>

RuntimeDependencies::RuntimeDependencies(const QString &applicationDirectory, BackendClient *backend)
    : applicationDirectory(applicationDirectory), backend(backend)
{
}

QJsonObject RuntimeDependencies::request(RuntimeEngine engine, const QString &modelRelativePath) const
{
    QString name;
    switch (engine)
    {
    case RuntimeEngine::Waifu2xNcnnVulkan: name = QStringLiteral("waifu2x-ncnn-vulkan"); break;
    case RuntimeEngine::SrmdNcnnVulkan: name = QStringLiteral("srmd-ncnn-vulkan"); break;
    case RuntimeEngine::RealSrNcnnVulkan: name = QStringLiteral("realsr-ncnn-vulkan"); break;
    case RuntimeEngine::RealESRGANNcnnVulkan: name = QStringLiteral("realesrgan-ncnn-vulkan"); break;
    case RuntimeEngine::RealCUGANNcnnVulkan: name = QStringLiteral("realcugan-ncnn-vulkan"); break;
    }
    if (!backend)
    {
        qWarning() << "Runtime backend is unavailable.";
        return {};
    }
    QJsonObject data;
    if (modelRelativePath.isEmpty())
        data = backend->runtimeLayout(name, applicationDirectory);
    else if (QCoreApplication::instance()
             && QThread::currentThread() == QCoreApplication::instance()->thread())
    {
        qWarning() << "Specific model discovery must run outside the UI thread.";
        return {};
    }
    else
    {
        const QJsonObject response = backend->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("runtime_layout")},
            {QStringLiteral("id"), QStringLiteral("runtime-layout")},
            {QStringLiteral("application_directory"), applicationDirectory},
            {QStringLiteral("engine"), name},
            {QStringLiteral("model_relative_path"), modelRelativePath}
        }, 30000);
        if (!response.value(QStringLiteral("ok")).toBool()
            || response.value(QStringLiteral("event")).toString() != QStringLiteral("runtime_layout"))
        {
            qWarning() << "Runtime discovery failed:"
                       << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
            return {};
        }
        data = response.value(QStringLiteral("data")).toObject();
    }
    if (data.isEmpty()) return {};
    if (!data.value(QStringLiteral("runtime_directory")).isString()
        || !data.value(QStringLiteral("model_directory")).isString()
        || !data.value(QStringLiteral("directory")).isString()
        || !data.value(QStringLiteral("executable")).isString()
        || !data.value(QStringLiteral("available")).isBool()
        || !data.value(QStringLiteral("missing")).isArray()
        || !data.value(QStringLiteral("install_instruction")).isString())
    {
        qWarning() << "Runtime backend returned an invalid layout.";
        return {};
    }
    return data;
}

QString RuntimeDependencies::engineDirectory(RuntimeEngine engine) const
{
    return request(engine).value(QStringLiteral("directory")).toString();
}

QString RuntimeDependencies::executable(RuntimeEngine engine) const
{
    return request(engine).value(QStringLiteral("executable")).toString();
}

QString RuntimeDependencies::runtimeDirectory() const
{
    return request(RuntimeEngine::Waifu2xNcnnVulkan).value(QStringLiteral("runtime_directory")).toString();
}

QString RuntimeDependencies::proprietaryModelDirectory() const
{
    return request(RuntimeEngine::Waifu2xNcnnVulkan).value(QStringLiteral("model_directory")).toString();
}

QString RuntimeDependencies::installedModelDirectory() const
{
    return request(RuntimeEngine::RealESRGANNcnnVulkan).value(QStringLiteral("installed_model_directory")).toString();
}

QStringList RuntimeDependencies::missingFiles(RuntimeEngine engine, const QString &modelRelativePath) const
{
    const QJsonObject data = request(engine, modelRelativePath);
    if (data.isEmpty()) return {QStringLiteral("Runtime backend is unavailable.")};
    QStringList missing;
    for (const QJsonValue &value : data.value(QStringLiteral("missing")).toArray())
        missing.append(value.toString());
    return missing;
}

bool RuntimeDependencies::isAvailable(RuntimeEngine engine) const
{
    return request(engine).value(QStringLiteral("available")).toBool();
}

QString RuntimeDependencies::installCommand(RuntimeEngine engine) const
{
    return request(engine).value(QStringLiteral("install_instruction")).toString();
}
