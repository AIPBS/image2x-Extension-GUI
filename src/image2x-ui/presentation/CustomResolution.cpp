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
#include <QHash>
#include <QJsonDocument>
#include <QPersistentModelIndex>
#include <QSet>
#include <QTimer>
#include <optional>

static std::optional<bool> dimensionProbeIsVideo(
    BackendClient *backend, const QString &path, const QString &imageExtensions, QString *error)
{
    if (!backend) {
        *error = MainWindow::tr("Rust backend is unavailable.");
        return std::nullopt;
    }
    const QJsonObject response = backend->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("resolution_probe_kind")},
        {QStringLiteral("id"), QStringLiteral("resolution-probe-kind")},
        {QStringLiteral("path"), path},
        {QStringLiteral("image_extensions"), imageExtensions}
    }, 3000);
    const QJsonObject data = response.value(QStringLiteral("data")).toObject();
    const QString kind = data.value(QStringLiteral("kind")).toString();
    if (!response.value(QStringLiteral("ok")).toBool()
        || response.value(QStringLiteral("event")).toString() != QStringLiteral("resolution_probe_kind")
        || (kind != QStringLiteral("image") && kind != QStringLiteral("video"))) {
        *error = data.value(QStringLiteral("message")).toString();
        if (error->isEmpty()) *error = MainWindow::tr("Invalid response from Rust backend.");
        return std::nullopt;
    }
    return kind == QStringLiteral("video");
}

static QHash<QString, QMap<QString, QString>> resolutionSnapshot(
    const QList<QMap<QString, QString>> &entries)
{
    QHash<QString, QMap<QString, QString>> result;
    result.reserve(entries.size());
    for (const auto &entry : entries) {
        const QString path = entry.value("fullpath");
        if (!result.contains(path))
            result.insert(path, entry);
    }
    return result;
}

int MainWindow::CustRes_SetCustRes()
{
    return CustRes_RequestSelection(false);
}

int MainWindow::CustRes_CancelCustRes()
{
    return CustRes_RequestSelection(true);
}

int MainWindow::CustRes_RequestSelection(bool cancel)
{
    // A later request invalidates an earlier reply, including a pending apply.
    const quint64 generation = property("resolutionGeneration").toULongLong() + 1;
    setProperty("resolutionGeneration", QVariant::fromValue(generation));
    if (!backendClient || backendClient->socketName().isEmpty()) {
        QMessageBox::warning(this, tr("Error"), tr("Rust backend is unavailable."));
        return 0;
    }
    QStandardItemModel *models[] = {Table_model_image, Table_model_gif, Table_model_video};
    const bool applyAll = ui->checkBox_custres_isAll->isChecked() && EnableApply2All_CustRes;
    const auto previous = resolutionSnapshot(Custom_resolution_list);
    QJsonArray counts;
    QList<QList<QPersistentModelIndex>> indexes;
    QList<QList<QString>> paths;
    for (QStandardItemModel *model : models) {
        counts.append(model->rowCount());
        QList<QPersistentModelIndex> modelIndexes;
        QList<QString> modelPaths;
        for (int row = 0; row < model->rowCount(); ++row) {
            const QPersistentModelIndex index(model->index(row, 2));
            const QString path = index.data().toString();
            modelIndexes.append(index);
            modelPaths.append(path);
        }
        indexes.append(modelIndexes);
        paths.append(modelPaths);
    }
    const QJsonObject request{{"type", "resolution_selection"}, {"id", "resolution-selection"},
        {"apply_all", applyAll},
        {"counts", counts}, {"selected", QJsonArray{curRow_image, curRow_gif, curRow_video}},
        {"cancel", cancel}, {"height", ui->spinBox_CustRes_height->value()},
        {"width", ui->spinBox_CustRes_width->value()}};
    auto *socket = new QLocalSocket(this);
    auto *timer = new QTimer(socket);
    timer->setSingleShot(true);
    if (applyAll) {
        // These connections live only as long as the pending request socket.
        for (QStandardItemModel *model : models) {
            const auto changed = [socket] { socket->setProperty("resolutionRowsChanged", true); };
            connect(model, &QAbstractItemModel::rowsAboutToBeInserted, socket, changed);
            connect(model, &QAbstractItemModel::rowsAboutToBeRemoved, socket, changed);
            connect(model, &QAbstractItemModel::rowsAboutToBeMoved, socket, changed);
            connect(model, &QAbstractItemModel::modelAboutToBeReset, socket, changed);
            connect(model, &QAbstractItemModel::layoutAboutToBeChanged, socket, changed);
        }
    }
    // Socket and timer are children of the window and are destroyed with it.
    const auto finish = [this, socket, timer, generation](const QString &error) {
        timer->stop();
        socket->disconnect();
        socket->abort();
        socket->deleteLater();
        if (!error.isEmpty() && property("resolutionGeneration").toULongLong() == generation)
            QMessageBox::warning(this, tr("Error"), error);
    };
    connect(timer, &QTimer::timeout, socket, [finish] {
        finish(tr("Rust backend request timed out."));
    });
    connect(socket, &QLocalSocket::connected, socket, [socket, request] {
        socket->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(socket, &QLocalSocket::errorOccurred, socket, [socket, finish](QLocalSocket::LocalSocketError) {
        finish(socket->errorString());
    });
    connect(socket, &QLocalSocket::readyRead, socket,
            [this, socket, finish, generation, indexes, paths, previous, cancel] {
        if (!socket->canReadLine()) return;
        const QJsonDocument document = QJsonDocument::fromJson(socket->readLine());
        const QJsonObject response = document.object();
        const QJsonObject data = response.value("data").toObject();
        if (property("resolutionGeneration").toULongLong() != generation) {
            finish(QString());
            return;
        }
        if (!ui->pushButton_CustRes_cancel->isEnabled()
            || socket->property("resolutionRowsChanged").toBool()) {
            finish(tr("Items changed before the resolution could be applied."));
            return;
        }
        if (!document.isObject() || !response.value("ok").toBool()
            || response.value("id").toString() != "resolution-selection"
            || response.value("event").toString() != "resolution_selection"
            || !data.value("actions").isArray() || !data.value("cancel").isBool()
            || data.value("cancel").toBool() != cancel || !data.value("corrected").isBool()) {
            QString error = data.value("message").toString();
            finish(error.isEmpty() ? tr("Invalid response from Rust backend.") : error);
            return;
        }
        const QJsonArray actions = data.value("actions").toArray();
        const auto current = resolutionSnapshot(Custom_resolution_list);
        QSet<QString> targets;
        for (const QJsonValue &value : actions) {
            const QJsonObject action = value.toObject();
            const int kind = action.value("kind").toInt(-1);
            const int row = action.value("row").toInt(-1);
            if (!value.isObject() || kind < 0 || kind >= indexes.size() || row < 0
                || row >= indexes.at(kind).size() || !action.value("height").isDouble()
                || !action.value("width").isDouble() || action.value("height").toInt(-1) < 0
                || action.value("width").toInt(-1) < 0 || paths.at(kind).at(row).isEmpty()
                || !indexes.at(kind).at(row).isValid()
                || indexes.at(kind).at(row).data().toString() != paths.at(kind).at(row)
                || current.value(paths.at(kind).at(row)) != previous.value(paths.at(kind).at(row))) {
                finish(tr("Items changed before the resolution could be applied."));
                return;
            }
            targets.insert(paths.at(kind).at(row));
        }
        if (data.value("corrected").toBool()) {
            auto *message = new QMessageBox(QMessageBox::Warning, tr("Warning"),
                tr("When setting a custom resolution for a video, neither the height value nor the width value can be odd.\n\nTherefore, the custom resolution for video has been automatically corrected by this software."),
                QMessageBox::Ok, this);
            message->setAttribute(Qt::WA_DeleteOnClose);
            message->show();
        }
        QList<QMap<QString, QString>> retained;
        retained.reserve(Custom_resolution_list.size());
        for (const auto &entry : Custom_resolution_list) {
            if (!targets.contains(entry.value("fullpath")))
                retained.append(entry);
        }
        QHash<QString, QMap<QString, QString>> replacements;
        if (!cancel) {
            for (const QJsonValue &value : actions) {
                const QJsonObject action = value.toObject();
                const QString path = paths.at(action.value("kind").toInt()).at(action.value("row").toInt());
                replacements.insert(path, {{"fullpath", path},
                    {"height", QString::number(action.value("height").toInt())},
                    {"width", QString::number(action.value("width").toInt())}});
            }
            QSet<QString> appended;
            for (const QJsonValue &value : actions) {
                const QJsonObject action = value.toObject();
                const QString path = paths.at(action.value("kind").toInt()).at(action.value("row").toInt());
                if (!appended.contains(path)) {
                    retained.append(replacements.value(path));
                    appended.insert(path);
                }
            }
        }
        Custom_resolution_list.swap(retained);
        for (const QJsonValue &value : actions) {
            const QJsonObject action = value.toObject();
            const int kind = action.value("kind").toInt();
            const int originalRow = action.value("row").toInt();
            const int row = indexes.at(kind).at(originalRow).row();
            if (cancel) {
                if (kind == 0) Table_image_CustRes_Cancel_rowNumInt(row);
                else if (kind == 1) Table_gif_CustRes_Cancel_rowNumInt(row);
                else Table_video_CustRes_Cancel_rowNumInt(row);
            } else {
                const QString height = QString::number(action.value("height").toInt());
                const QString width = QString::number(action.value("width").toInt());
                if (kind == 0) Table_image_CustRes_rowNumInt_HeightQString_WidthQString(row, height, width);
                else if (kind == 1) Table_gif_CustRes_rowNumInt_HeightQString_WidthQString(row, height, width);
                else Table_video_CustRes_rowNumInt_HeightQString_WidthQString(row, height, width);
            }
        }
        finish(QString());
    });
    timer->start(3000);
    socket->connectToServer(backendClient->socketName());
    return 0;
}

void MainWindow::CustRes_remove(QString fullpath)
{
    for(int i=0; i<Custom_resolution_list.size(); i++)
    {
        QMap<QString, QString> map_res = Custom_resolution_list.at(i);
        if(map_res["fullpath"]==fullpath)
        {
            Custom_resolution_list.removeAll(map_res);
        }
    }
}

bool MainWindow::CustRes_isContained(QString fullpath)
{
    for(int i=0; i<Custom_resolution_list.size(); i++)
    {
        QMap<QString, QString> map_res = Custom_resolution_list.at(i);
        if(map_res["fullpath"]==fullpath)
        {
            return true;
        }
    }
    return false;
}

QMap<QString, QString> MainWindow::CustRes_getResMap(QString fullpath)
{
    for(int i=0; i<Custom_resolution_list.size(); i++)
    {
        QMap<QString, QString> map_res = Custom_resolution_list.at(i);
        if(map_res["fullpath"]==fullpath)
        {
            return map_res;
        }
    }
    QMap<QString, QString> empty;
    empty.clear();
    return empty;
}

int MainWindow::CustRes_CalNewScaleRatio(QString fullpath,int Height_new,int width_new)
{
    int original_height = 0;
    int original_width = 0;
    QString probeError;
    const auto isVideo = dimensionProbeIsVideo(backendClient, fullpath, ui->Ext_image->text(), &probeError);
    if (!isVideo) {
        emit Send_TextBrowser_NewMessage(probeError);
        return 0;
    }
    if (!*isVideo)
    {
        //是图片或动态图
        const auto res_map = Image_Gif_Read_Resolution(fullpath);
        if (!res_map) return 0;
        original_height = res_map->value("height");
        original_width = res_map->value("width");
    }
    else//不是图片&动态图就是视频了
    {
        QMap<QString,int> res_map = video_get_Resolution(fullpath);
        original_height = res_map["height"];
        original_width = res_map["width"];
    }
    //获取失败
    if(original_height<=0||original_width<=0)
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+fullpath+tr("] [Unable to get resolution.]"));
        return 0;
    }
    if (!backendClient) {
        emit Send_TextBrowser_NewMessage(tr("Rust backend is unavailable."));
        return 0;
    }
    const QJsonObject request{{"type", "scale_resolution"}, {"id", "scale-resolution"},
        {"original_height", original_height}, {"original_width", original_width},
        {"height", Height_new}, {"width", width_new}, {"video", false}};
    const QJsonObject response = backendClient->runRequestBlocking(request, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("event").toString() != "scale_resolution"
        || !data.value("ratio").isDouble() || data.value("ratio").toInt() < 1) {
        emit Send_TextBrowser_NewMessage(tr("Unable to calculate scale ratio: ") + data.value("message").toString());
        return 0;
    }
    return data.value("ratio").toInt();
}

QMap<QString, QString> MainWindow::DoubleScaleRatio_Cal_NewScaleRatio_NewHW(QString fullpath,double ScaleRatio_double)
{
    QMap<QString, QString> Res_map;
    //===========
    int original_height = 0;
    int original_width = 0;
    //===================== 判断文件类型,获取分辨率 =============================
    QString probeError;
    const auto isVideo = dimensionProbeIsVideo(backendClient, fullpath, ui->Ext_image->text(), &probeError);
    if (!isVideo) {
        emit Send_TextBrowser_NewMessage(probeError);
        return {};
    }
    if (!*isVideo)
    {
        //是图片或动态图
        const auto res_map = Image_Gif_Read_Resolution(fullpath);
        if (!res_map) return {};
        original_height = res_map->value("height");
        original_width = res_map->value("width");
    }
    else//不是图片&动态图就是视频了
    {
        QMap<QString,int> res_map = video_get_Resolution(fullpath);
        original_height = res_map["height"];
        original_width = res_map["width"];
    }
    //获取失败
    if(original_height<=0||original_width<=0)
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+fullpath+tr("] [Unable to get resolution.]"));
        Res_map.clear();
        return Res_map;
    }
    if (!backendClient) {
        emit Send_TextBrowser_NewMessage(tr("Rust backend is unavailable."));
        return {};
    }
    const QJsonObject request{{"type", "scale_resolution"}, {"id", "scale-resolution"},
        {"original_height", original_height}, {"original_width", original_width},
        {"scale", ScaleRatio_double}, {"video", *isVideo}};
    const QJsonObject response = backendClient->runRequestBlocking(request, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("event").toString() != "scale_resolution"
        || !data.value("height").isDouble() || !data.value("width").isDouble()
        || !data.value("ratio").isDouble() || data.value("ratio").toInt() < 1) {
        emit Send_TextBrowser_NewMessage(tr("Unable to calculate scale ratio: ") + data.value("message").toString());
        return {};
    }
    Res_map["Height_new"] = QString::number(data.value("height").toInt());
    Res_map["width_new"] = QString::number(data.value("width").toInt());
    Res_map["ScaleRatio"] = QString::number(data.value("ratio").toInt());
    return Res_map;
}
