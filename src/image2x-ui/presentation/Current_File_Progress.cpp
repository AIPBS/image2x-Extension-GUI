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

#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QDebug>
#include <limits>

namespace {
struct ProducerFrame { const MainWindow *owner; quint64 item; QString name; int total; };
thread_local QList<ProducerFrame> progressFrames;
thread_local QList<int> progressScopes;
}

quint64 MainWindow::CurrentFileProducerId() const
{
    return !progressFrames.isEmpty() && progressFrames.last().owner == this
        ? progressFrames.last().item : 0;
}

int MainWindow::EnterCurrentFileScope() const
{
    progressScopes.append(progressFrames.size());
    return progressFrames.size();
}

void MainWindow::RestoreCurrentFileScope(int depth)
{
    while (progressFrames.size() > depth && progressFrames.last().owner == this)
        ReportCurrentFileStop();
    if (!progressScopes.isEmpty()) progressScopes.removeLast();
}

bool MainWindow::CurrentFileRelevant(quint64 item)
{
    QMutexLocker lock(&currentFileParentsMutex);
    quint64 current = currentFileSelected.load();
    while (current) {
        if (current == item) return true;
        current = currentFileParents.value(current);
    }
    return false;
}

void MainWindow::ReportCurrentFileStart(QString name, int total)
{
    const quint64 parent = CurrentFileProducerId();
    const quint64 item = ++currentFileIssued;
    {
        QMutexLocker lock(&currentFileParentsMutex);
        currentFileParents.insert(item, parent);
    }
    progressFrames.append({this, item, name, total});
    currentFileSelected = item;
    emit CurrentFileStartReported(name, total, item, parent);
}

void MainWindow::ReportCurrentFileStop()
{
    const quint64 item = CurrentFileProducerId();
    if (!item) return;
    if (!progressScopes.isEmpty() && progressFrames.size() <= progressScopes.last()) return;
    progressFrames.removeLast();
    const quint64 parent = CurrentFileProducerId();
    const QString parentName = parent ? progressFrames.last().name : QString();
    const int parentTotal = parent ? progressFrames.last().total : 0;
    quint64 expected = item;
    currentFileSelected.compare_exchange_strong(expected, parent);
    emit CurrentFileStopReported(item, parent, parentName, parentTotal);
}

void MainWindow::ReportCurrentFileAdd()
{
    const quint64 item = CurrentFileProducerId();
    if (item) emit CurrentFileAddReported(item);
}

void MainWindow::ReportCurrentFileAddDuration(int amount)
{
    const quint64 item = CurrentFileProducerId();
    if (item) emit CurrentFileDurationReported(amount, item);
}

void MainWindow::ReportCurrentFileSet(int finished)
{
    const quint64 item = CurrentFileProducerId();
    if (item) emit CurrentFileSetReported(finished, item);
}

/*
开始处理当前文件
*/
void MainWindow::CurrentFileProgress_Start(QString FileName,int FrameNum, quint64 item, quint64 parent)
{
    if (!CurrentFileRelevant(item)) return;
    currentFileQueuedItems.insert(item);
    backendClient->queueCurrentProgress({{"action", "start"}, {"total", FrameNum},
                                          {"parent", double(parent)}}, item);
    if (item != currentFileSelected.load()) return;
    currentFileGeneration = item;
    ui->groupBox_CurrentFile->setTitle(tr("Current File:")+" "+FileName);
    //=================================
    ui->progressBar_CurrentFile->setRange(0,FrameNum);
    ui->progressBar_CurrentFile->setValue(0);
    //=================================
    ui->label_FrameProgress_CurrentFile->setText("0/"+QString::number(FrameNum,10));
    ui->label_TimeRemain_CurrentFile->setText(tr("Time remaining:NULL"));
    ui->label_TimeCost_CurrentFile->setText(tr("Time taken:NULL"));
    ui->label_ETA_CurrentFile->setText(tr("ETA:NULL"));
    //=================================
    //=================================
    ui->groupBox_CurrentFile->setVisible(1);
    //=================================
    isStart_CurrentFile = true;
    return;
}
/*
停止处理当前文件
*/
void MainWindow::CurrentFileProgress_Stop(quint64 item, quint64 parent, QString parentName, int parentTotal)
{
    if (!currentFileQueuedItems.remove(item)) return;
    if (parent && CurrentFileRelevant(parent)) {
        backendClient->queueCurrentProgress({{"action", "resume"}}, parent);
        if (currentFileSelected.load() == parent) {
            currentFileGeneration = parent;
            ui->groupBox_CurrentFile->setTitle(tr("Current File:") + " " + parentName);
            ui->progressBar_CurrentFile->setRange(0, parentTotal);
            ui->groupBox_CurrentFile->setVisible(true);
            isStart_CurrentFile = true;
        }
        return;
    }
    if (currentFileSelected.load() != 0) return;
    currentFileGeneration = 0;
    backendClient->queueCurrentProgress({{"action", "stop"}}, item);
    ui->groupBox_CurrentFile->setVisible(0);
    isStart_CurrentFile = false;
    return;
}

void MainWindow::CurrentFileProgress_ForceStop()
{
    currentFileGeneration = ++currentFileIssued;
    currentFileSelected = 0;
    currentFileQueuedItems.clear();
    backendClient->queueCurrentProgress({{"action", "stop"}, {"force", true}}, currentFileGeneration);
    ui->groupBox_CurrentFile->setVisible(false);
    isStart_CurrentFile = false;
}
/*
进度条 进度+1
*/
void MainWindow::CurrentFileProgress_progressbar_Add(quint64 item)
{
    if (!currentFileQueuedItems.contains(item) || !CurrentFileRelevant(item)) return;
    backendClient->queueCurrentProgress({{"action", "add"}, {"amount", 1}}, item);
}
/*
进度条 进度+片段時長
*/
void MainWindow::CurrentFileProgress_progressbar_Add_SegmentDuration(int SegmentDuration, quint64 item)
{
    if (!currentFileQueuedItems.contains(item) || !CurrentFileRelevant(item)) return;
    backendClient->queueCurrentProgress({{"action", "add"}, {"amount", SegmentDuration}}, item);
}
/*
进度条 进度+片段時長
*/
void MainWindow::CurrentFileProgress_progressbar_SetFinishedValue(int FinishedValue, quint64 item)
{
    if (!currentFileQueuedItems.contains(item) || !CurrentFileRelevant(item)) return;
    backendClient->queueCurrentProgress({{"action", "set"}, {"finished", FinishedValue}}, item);
}
/*
监视文件夹内文件数量
*/
QFuture<void> MainWindow::StartFileProgressWatch(QString path, QString source, int total)
{
    const quint64 item = CurrentFileProducerId();
    QMutexLocker locker(&fileWatchMutex);
    if (fileWatchClosing) return {};
    for (int i = fileWatchFutures.size() - 1; i >= 0; --i)
        if (fileWatchFutures.at(i).isFinished()) fileWatchFutures.removeAt(i);
    const quint64 generation = ++fileWatchGeneration;
    // The future owns the request loop; the core owns timing and watch state.
    QFuture<void> future = QtConcurrent::run([this, path, source, total, generation, item] {
        const auto request = [this, generation, total](const QString &operation, const QString &path = QString()) {
            return backendClient->runRequestBlocking({
                {"type", "progress_watch"}, {"id", "progress-watch"},
                {"operation", operation}, {"generation", double(generation)}, {"path", path},
                {"total", total}
            }, 8000);
        };
        if (!FileProgressWatch_isEnabled || fileWatchGeneration != generation) return;
        const QJsonObject started = request("start", path);
        if (!started.value("ok").toBool()) {
            qWarning().noquote() << "Unable to start progress watch:" << started.value("data").toObject().value("message").toString();
            return;
        }
        if (!started.value("data").toObject().value("active").toBool()) return;
        while (FileProgressWatch_isEnabled && fileWatchGeneration == generation)
        {
            const QJsonObject response = request("next");
            const QJsonObject data = response.value("data").toObject();
            if (!response.value("ok").toBool()) {
                qWarning().noquote() << "Unable to scan progress folder:" << data.value("message").toString();
                break;
            }
            if (!data.value("active").toBool()) break;
            const QString action = data.value("action").toString();
            if (!data.value("count").isDouble() || data.value("count").toInt(-1) < 0
                || !data.value("total").isDouble()
                || (action != "progress" && action != "log" && action != "none")) {
                qWarning() << "Invalid progress watch response.";
                break;
            }
            const int count = data.value("count").toInt();
            const int expectedTotal = data.value("total").toInt();
            QMetaObject::invokeMethod(this, [this, generation, item, source, expectedTotal, count, action] {
                if (!FileProgressWatch_isEnabled || fileWatchGeneration != generation) return;
                if (action == "progress") {
                    if (isStart_CurrentFile) CurrentFileProgress_progressbar_SetFinishedValue(count, item);
                } else if (action == "log") {
                    emit Send_TextBrowser_NewMessage(tr("File name:[")+source+tr("]  Scale progress:[")+QString::number(count,10)+"/"+QString::number(expectedTotal,10)+tr("] Frames"));
                }
            }, Qt::QueuedConnection);
        }
        request("cancel");
    });
    fileWatchFutures.append(future);
    return future;
}
