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
#include "animation_request.h"
/*
处理apng的主函数
*/

/*
拆分apng
*/
bool MainWindow::APNG_Split2Frames(QString sourceFileFullPath,QString splitFramesFolder, bool *workspaceOwned)
{
    if (workspaceOwned) *workspaceOwned = false;
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "split"}, {"input", sourceFileFullPath}, {"folder", splitFramesFolder}, {"format", "apng"}}, [this] { return waifu2x_STOP || QProcess_stop; });
    if (!response.value("ok").toBool()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to split APNG: ") + response.value("data").toObject().value("message").toString());
        return false;
    }
    return !waifu2x_STOP && !QProcess_stop;
}
/*
组装apng
*/
bool MainWindow::APNG_Frames2APNG(QString sourceFileFullPath,QString scaledFramesFolder,QString resultFileFullPath,bool isOverScaled)
{
    const auto resolution = CustRes_lookup(sourceFileFullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        return false;
    }
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const QMap<QString, QString> size = resolution.record;
    const QJsonObject policy = AnimationRequest::flow(backendClient, {{"action", "geometry"}, {"source", sourceFileFullPath},
        {"scale", int(ui->doubleSpinBox_ScaleRatio_gif->value())}, {"overscaled", isOverScaled}, {"gif", false}, {"aspect", "ignore"},
        {"custom_width", custom ? QJsonValue(size.value("width").toInt()) : QJsonValue()},
        {"custom_height", custom ? QJsonValue(size.value("height").toInt()) : QJsonValue()}});
    if (!policy.value("ok").toBool()) return false;
    const QString geometry = policy.value("data").toObject().value("geometry").toString();
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "assemble_apng"}, {"input", sourceFileFullPath}, {"folder", scaledFramesFolder}, {"output", resultFileFullPath}, {"geometry", geometry}}, [this] { return waifu2x_STOP || QProcess_stop; });
    return response.value("ok").toBool();
}
/*
识别是否是apng
*/
std::optional<bool> MainWindow::APNG_isAnimatedPNG(int rowNum)
{
    QString sourceFileFullPath = Table_model_image->item(rowNum,2)->text();
    const QJsonObject response = AnimationRequest::run(backendClient, {{"operation", "detect"}, {"input", sourceFileFullPath}}, [this] { return waifu2x_STOP || QProcess_stop; });
    const QJsonValue animated = response.value("data").toObject().value("animated");
    if (!response.value("ok").toBool() || !animated.isBool()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect APNG format."));
        return std::nullopt;
    }
    return animated.toBool();
}
