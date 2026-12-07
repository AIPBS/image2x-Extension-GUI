/*
    Copyright (C) 2026 AIPEAC
    SPDX-License-Identifier: AGPL-3.0-or-later
*/
#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <memory>
#include <new>
#include <QItemSelectionModel>

void MainWindow::Table_StageLoadedQueue(const QJsonArray &rows, const QJsonArray &resolutions, const QString &path)
{
    const auto fail = [this](const QString &reason) {
        emit Send_TextBrowser_NewMessage(tr("Unable to load file list: ") + reason);
        Table_Read_Saved_Table_Filelist_Finished(QString());
    };
    QJsonObject state;
    QString stateError;
    if (!CustRes_snapshot(&state, &stateError)) {
        fail(stateError);
        return;
    }
    std::unique_ptr<QStandardItemModel> models[3];
    int resolutionIndex = 0;
    try {
        for (auto &model : models) model = std::make_unique<QStandardItemModel>();
        const QString titles[]{tr("Image File Name"), tr("Animated Image File Name"), tr("Video File Name")};
        for (int i = 0; i < 3; ++i) {
            models[i]->setColumnCount(4);
            models[i]->setHeaderData(0, Qt::Horizontal, titles[i]);
            models[i]->setHeaderData(1, Qt::Horizontal, tr("Status"));
            models[i]->setHeaderData(2, Qt::Horizontal, tr("Full Path"));
            models[i]->setHeaderData(3, Qt::Horizontal, tr("Custom resolution(Width x Height)"));
        }
        for (const QJsonValue &value : rows) {
            if (queueRestoreTimer.elapsed() >= 40000) {
                fail(tr("Request timed out."));
                return;
            }
            if (!value.isObject()) {
                fail(tr("Invalid file-list entry."));
                return;
            }
            const QJsonObject row = value.toObject();
            const QString kind = row.value("kind").toString();
            const int category = kind == "image" ? 0 : kind == "gif" ? 1 : kind == "video" ? 2 : -1;
            if (category < 0 || !row.value("index").isDouble()
                || row.value("index").toInt(-1) != models[category]->rowCount()
                || !row.value("name").isString() || !row.value("status").isString()
                || !row.value("path").isString() || !row.value("resolution").isString()
                || !row.value("height").isString() || !row.value("width").isString()
                || !row.value("failed").isBool() || !row.value("has_resolution").isBool()
                || row.value("failed").toBool() != (row.value("status").toString() == "Failed")
                || row.value("has_resolution").toBool() != !row.value("resolution").toString().isEmpty()) {
                fail(tr("Invalid file-list entry."));
                return;
            }
            const QString source = row.value("path").toString();
            const QString height = row.value("height").toString();
            const QString width = row.value("width").toString();
            if (source.trimmed().isEmpty() || source.contains(QChar::Null)) {
                fail(tr("Invalid file-list path."));
                return;
            }
            if (row.value("has_resolution").toBool()) {
                bool widthValid = false, heightValid = false;
                const int widthValue = width.toInt(&widthValid);
                const int heightValue = height.toInt(&heightValid);
                if (!widthValid || !heightValid || widthValue <= 0 || heightValue <= 0) {
                    fail(tr("Invalid custom resolution."));
                    return;
                }
            }
            QString displayResolution;
            if (row.value("has_resolution").toBool()) {
                displayResolution = width + "x" + height;
                if (resolutionIndex >= resolutions.size()) {
                    fail(tr("Invalid custom resolution response."));
                    return;
                }
                const QJsonValue value = resolutions.at(resolutionIndex++);
                const QJsonObject record = value.toObject();
                if (!value.isObject() || !record.value("fullpath").isString()
                    || !record.value("height").isString() || !record.value("width").isString()
                    || record.value("fullpath").toString() != source
                    || record.value("height").toString() != height
                    || record.value("width").toString() != width) {
                    fail(tr("Invalid custom resolution response."));
                    return;
                }
            }
            models[category]->appendRow({
                new QStandardItem(row.value("name").toString()),
                new QStandardItem(row.value("status").toString()),
                new QStandardItem(source), new QStandardItem(displayResolution)
            });
        }
        if (resolutionIndex != resolutions.size()) {
            fail(tr("Invalid custom resolution response."));
            return;
        }
        if (queueRestoreTimer.elapsed() >= 40000) {
            fail(tr("Request timed out."));
            return;
        }

    } catch (const std::bad_alloc &) {
        fail(tr("Not enough memory to load the file list."));
        return;
    }
    const QJsonObject current = Table_QueueSnapshot(path);
    if (current.isEmpty()) {
        fail(tr("The file list changed while loading."));
        return;
    }
    // Keep the original models and selection until all replacement views attach.
    QStandardItemModel *previous[]{Table_model_image, Table_model_gif, Table_model_video};
    QTableView *views[]{ui->tableView_image, ui->tableView_gif, ui->tableView_video};
    QItemSelection selections[3];
    QModelIndex current[3];
    int horizontal[3], vertical[3];
    try {
        for (int i = 0; i < 3; ++i) {
            selections[i] = views[i]->selectionModel()->selection();
            current[i] = views[i]->currentIndex();
            horizontal[i] = views[i]->horizontalScrollBar()->value();
            vertical[i] = views[i]->verticalScrollBar()->value();
        }
    } catch (const std::bad_alloc &) {
        fail(tr("Not enough memory to load the file list."));
        return;
    }
    ui_tableViews_setUpdatesEnabled(false);
    bool attached = true;
    try {
        for (int i = 0; i < 3; ++i) {
            models[i]->setParent(this);
            views[i]->setModel(models[i].get());
            if (queueRestoreTimer.elapsed() >= 40000) {
                attached = false;
                break;
            }
        }
    } catch (const std::bad_alloc &) {
        attached = false;
    }
    if (attached) {
        attached = CustRes_mutate({{"action", "restore_queue"}, {"revision", state.value("revision")},
                                   {"records", resolutions}, {"rows", rows},
                                   {"baseline", queueRestoreBaseline}, {"current", current}}, &stateError);
    }
    if (!attached) {
        for (int i = 0; i < 3; ++i) {
            if (views[i]->model() != previous[i]) views[i]->setModel(previous[i]);
            views[i]->selectionModel()->select(selections[i], QItemSelectionModel::ClearAndSelect);
            views[i]->selectionModel()->setCurrentIndex(current[i], QItemSelectionModel::NoUpdate);
            views[i]->horizontalScrollBar()->setValue(horizontal[i]);
            views[i]->verticalScrollBar()->setValue(vertical[i]);
        }
        ui_tableViews_setUpdatesEnabled(true);
        fail(stateError.isEmpty() ? tr("Unable to attach the file list.")
            : stateError == QStringLiteral("The file list changed while loading.")
                ? tr("The file list changed while loading.") : stateError);
        return;
    }
    Table_model_image = models[0].release();
    Table_model_gif = models[1].release();
    Table_model_video = models[2].release();
    QJsonArray displayRecords;
    for (int i = resolutions.size() - 1; i >= 0; --i)
        displayRecords.append(resolutions.at(i));
    CustRes_renderPaths(displayRecords, false);
    curRow_image = curRow_gif = curRow_video = -1;
    for (QStandardItemModel *model : previous) delete model;
    for (const QJsonValue &value : rows) {
        const QJsonObject row = value.toObject();
        if (row.value("failed").toBool())
            emit Send_TextBrowser_NewMessage(tr("[Failed]--[") + row.value("path").toString() + "]");
    }
    Table_Read_Saved_Table_Filelist_Finished(path);
}
