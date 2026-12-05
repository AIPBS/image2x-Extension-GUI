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

void MainWindow::Image_ProcessingFailed(int rowNum, const QString &reason)
{
    emit Send_TextBrowser_NewMessage(reason + tr(" The original file was retained: ")
                                    + Table_model_image->item(rowNum,2)->text());
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
    emit Send_progressbar_Add();
}
/*
读取图片和GIF的分辨率
*/
/*
根据保存的格式判断是否要启用 质量等级 调整
*/
void MainWindow::on_comboBox_ImageSaveFormat_currentIndexChanged(int)
{
    // The core names the formats that take a quality level.
    LoadWidgetPolicy();
    const QJsonObject row = widgetPolicyTable.value(QStringLiteral("image_save_format")).toObject();
    if (row.isEmpty()) return;
    const bool quality = row.value(QStringLiteral("quality_formats")).toArray()
        .contains(ui->comboBox_ImageSaveFormat->currentText());
    ui->spinBox_ImageQualityLevel->setEnabled(quality);
    if (!quality)
        ui->spinBox_ImageQualityLevel->setValue(row.value(QStringLiteral("locked_quality")).toInt());
}
