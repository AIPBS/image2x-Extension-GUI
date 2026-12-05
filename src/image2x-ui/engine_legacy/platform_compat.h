/*
    Copyright (C) 2021  Aaron Feng

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU Affero General Public License as published
    by the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Affero General Public License for more details.

    You should have received a copy of the GNU Affero General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

    My Github homepage: https://github.com/AaronFeng753
*/

/*
    Copyright (C) 2026  AIPEAC

    This file is part of Waifu2x-Extension-GUI Reconstructed.

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU Affero General Public License as published
    by the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.


    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Affero General Public License for more details.

    You should have received a copy of the GNU Affero General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

    Based on the original Waifu2x-Extension-GUI by Aaron Feng:
    https://github.com/AaronFeng753/Waifu2x-Extension-GUI

    Cross-platform compatibility header.
    Provides platform detection macros, path resolution, and engine path helpers.
*/

#ifndef PLATFORM_COMPAT_H
#define PLATFORM_COMPAT_H

#include <QString>
#include <QStringList>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QCoreApplication>

inline void StartProcessCommand(QProcess &process, const QString &command)
{
    const QStringList arguments = QProcess::splitCommand(command);
    if (arguments.isEmpty())
    {
        return;
    }
    process.start(arguments.constFirst(), arguments.mid(1));
}

inline void StartProcessCommand(QProcess *process, const QString &command)
{
    if (process != nullptr)
    {
        StartProcessCommand(*process, command);
    }
}

/*
 * Resolve the directory containing an engine runtime and its models.
 */
inline QString resolveEngineDirectory(const QString &baseDir,
                                      const QString &engineName)
{
    const QString configuredRoot = qEnvironmentVariable("IMAGE2X_RUNTIME_DIRECTORY");
    const QString runtimeRoot = configuredRoot.isEmpty()
        ? QDir(baseDir).filePath(QStringLiteral("dependencies/distributable"))
        : configuredRoot;
    const QString packagedEngineDirectory = QDir(runtimeRoot).filePath(engineName);
    if (QDir(packagedEngineDirectory).exists())
    {
        return QDir::toNativeSeparators(packagedEngineDirectory);
    }
    return QDir::toNativeSeparators(QDir(baseDir).filePath(engineName));
}

/*
 * Resolve the full path to an engine executable.
 *
 *   baseDir    - application directory (Current_Path)
 *   engineName - subfolder name, e.g. "rife-ncnn-vulkan"
 *   exeName    - executable name, e.g. "rife-ncnn-vulkan"
 *
 * Returns the native-separator full path.
 */
inline QString resolveEnginePath(const QString &baseDir,
                                 const QString &engineName,
                                 const QString &exeName)
{
    const QString engineDirectory = resolveEngineDirectory(baseDir, engineName);
    return QDir::toNativeSeparators(QDir(engineDirectory).filePath(exeName));
}

/*
 * Resolve the path to a model directory within an engine folder.
 *
 *   baseDir    — application directory (Current_Path)
 *   engineName — subfolder name, e.g. "rife-ncnn-vulkan"
 *   modelDir   — model sub-directory, e.g. "rife-v4.6"
 */
inline QString resolveModelPath(const QString &baseDir,
                                const QString &engineName,
                                const QString &modelDir)
{
    const QString engineDirectory = resolveEngineDirectory(baseDir, engineName);
    return QDir::toNativeSeparators(QDir(engineDirectory).filePath(modelDir));
}

#endif // PLATFORM_COMPAT_H
