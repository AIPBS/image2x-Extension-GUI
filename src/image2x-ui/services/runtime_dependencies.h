#ifndef RUNTIME_DEPENDENCIES_H
#define RUNTIME_DEPENDENCIES_H

#include <QString>
#include <QStringList>
#include <QJsonObject>

class BackendClient;

enum class RuntimeEngine {
    Waifu2xNcnnVulkan = 0,
    SrmdNcnnVulkan = 1,
    RealSrNcnnVulkan = 2,
    RealESRGANNcnnVulkan = 3,
    RealCUGANNcnnVulkan = 4,
};

class RuntimeDependencies
{
public:
    explicit RuntimeDependencies(const QString &applicationDirectory, BackendClient *backend = nullptr);

    QString engineDirectory(RuntimeEngine engine) const;
    QString executable(RuntimeEngine engine) const;
    QString runtimeDirectory() const;
    QString proprietaryModelDirectory() const;
    QString installedModelDirectory() const;
    QStringList missingFiles(RuntimeEngine engine,
                             const QString &modelRelativePath = QString()) const;
    bool isAvailable(RuntimeEngine engine) const;
    QString installCommand(RuntimeEngine engine) const;

private:
    QString applicationDirectory;
    BackendClient *backend;
    QJsonObject request(RuntimeEngine engine, const QString &modelRelativePath = QString()) const;
};

#endif // RUNTIME_DEPENDENCIES_H
