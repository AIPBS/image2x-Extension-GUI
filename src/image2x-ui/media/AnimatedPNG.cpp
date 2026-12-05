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
