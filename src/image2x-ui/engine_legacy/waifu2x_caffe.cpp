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
#include "device_control_request.h"

int MainWindow::Waifu2x_Caffe_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    return SRMD_Linux_Image(rowNum, ReProcess_MissingAlphaChannel, QStringLiteral("waifu2x-caffe"));
}
//判断是否启用了caffe引擎
bool MainWindow::isWaifu2xCaffeEnabled()
{
    LoadWidgetPolicy();
    // The core names the Caffe selector and whether its style widgets show.
    const QJsonObject caffe = widgetPolicyTable.value(QStringLiteral("caffe_style")).toObject();
    const bool selected = AnyEngineSelected(caffe.value(QStringLiteral("engine_index")).toInt(-1));
    const bool visible = selected && caffe.value(QStringLiteral("visible")).toBool();
    ui->label_ImageStyle_W2xCaffe->setVisible(visible);
    ui->comboBox_ImageStyle_Waifu2xCaffe->setVisible(visible);
    ui->comboBox_ImageStyle_Waifu2xCaffe->setEnabled(
        selected && caffe.value(QStringLiteral("enabled")).toBool());
    return selected;
}
/*
删除caffe引擎生成的错误日志
*/
void MainWindow::DeleteErrorLog_Waifu2xCaffe()
{
    QStringList FileNameList;
    if (!file_getFileNames_in_Folder_nofilter(Current_Path, &FileNameList))
        return;
    QString Full_Path_File = "";
    if(!FileNameList.isEmpty())
    {
        for(int i = 0; i < FileNameList.size(); i++)
        {
            QString tmp = FileNameList.at(i);
            Full_Path_File = Current_Path + "/" + tmp;
            if(Full_Path_File.contains("error_log_"))
            {
                QFile::remove(Full_Path_File);
            }
        }
    }
}

void MainWindow::on_checkBox_EnableMultiGPU_Waifu2xCaffe_stateChanged(int)
{
    if(ui->checkBox_EnableMultiGPU_Waifu2xCaffe->isChecked())
    {
        ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->setEnabled(1);
        ui->pushButton_VerifyGPUsConfig_Waifu2xCaffe->setEnabled(1);
        //===
        ui->pushButton_SplitSize_Add_Waifu2xCaffe->setEnabled(0);
        ui->pushButton_SplitSize_Minus_Waifu2xCaffe->setEnabled(0);
        ui->spinBox_BatchSize_Waifu2xCaffe->setEnabled(0);
        ui->spinBox_GPUID_Waifu2xCaffe->setEnabled(0);
        ui->spinBox_SplitSize_Waifu2xCaffe->setEnabled(0);
    }
    else
    {
        ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->setEnabled(0);
        ui->pushButton_VerifyGPUsConfig_Waifu2xCaffe->setEnabled(0);
        //===
        ui->pushButton_SplitSize_Add_Waifu2xCaffe->setEnabled(1);
        ui->pushButton_SplitSize_Minus_Waifu2xCaffe->setEnabled(1);
        ui->spinBox_BatchSize_Waifu2xCaffe->setEnabled(1);
        ui->spinBox_GPUID_Waifu2xCaffe->setEnabled(1);
        ui->spinBox_SplitSize_Waifu2xCaffe->setEnabled(1);
    }
}

void MainWindow::on_comboBox_ProcessMode_Waifu2xCaffe_currentIndexChanged(int)
{
    // The core says which process choices keep the per-device worker toggles.
    const QJsonValue allowed = widgetPolicyTable.value(QStringLiteral("caffe_process"))
        .toObject().value(QString::number(ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex()));
    // Without the cached policy this owner changes no widget.
    if (!allowed.isBool()) return;
    const bool multiGpu = allowed.toBool();
    ui->checkBox_EnableMultiGPU_Waifu2xCaffe->setEnabled(multiGpu);
    if(!multiGpu)
    {
        ui->checkBox_EnableMultiGPU_Waifu2xCaffe->setChecked(0);
    }
}
//读取多显卡设定

void MainWindow::on_lineEdit_MultiGPUInfo_Waifu2xCaffe_editingFinished()
{
    QString Format_str="0123456789:,";
    QString GPUs_str = ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text().trimmed().replace("：",":").replace("，",",").remove(" ").remove("　");
    for (int i=0; i<GPUs_str.length(); i++)
    {
        if(Format_str.contains(GPUs_str.at(i))==false)
        {
            GPUs_str.remove(GPUs_str.at(i));
        }
    }
    ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->setText(GPUs_str);
}

void MainWindow::on_pushButton_VerifyGPUsConfig_Waifu2xCaffe_clicked()
{
    on_lineEdit_MultiGPUInfo_Waifu2xCaffe_editingFinished();
    DeviceControl::verify(backendClient, ui->lineEdit_MultiGPUInfo_Waifu2xCaffe, QStringLiteral("caffe"),
        ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text(), [this](const QJsonObject &data) {
        if (!data.value("rows").isArray()) {
            QMessageBox::warning(this, tr("Error"), tr("Unable to verify GPU configuration."));
            return;
        }
        const QJsonArray rows = data.value("rows").toArray();
        QString result;
        for (int i = 0; i < rows.size(); ++i) {
            const QJsonObject row = rows.at(i).toObject();
            if (row.value("error").isString()) {
                result += "Error:[" + row.value("error").toString() + "]\n\n";
            } else if (rows.at(i).isObject() && row.value("id").isString()
                       && row.value("batch").isString() && row.value("split").isString()) {
                result += "GPU [" + QString::number(i) + "]: ID:[" + row.value("id").toString()
                    + "]" + tr(" Batch Size:[") + row.value("batch").toString()
                    + "]" + tr(" Split Size:[") + row.value("split").toString() + "]\n\n";
            } else {
                QMessageBox::warning(this, tr("Error"), tr("Unable to verify GPU configuration."));
                return;
            }
        }
        if (result.isEmpty()) result = "Current configuration is wrong or empty.";
        QMessageBox *message = new QMessageBox();
        message->setWindowTitle(tr("GPUs List according to your configuration"));
        message->setText(result);
        message->setIcon(QMessageBox::Information);
        message->setModal(true);
        message->show();
        emit Send_TextBrowser_NewMessage("\nWaifu2x-caffe GPUs List(user configuration):\n" + result);
    });
}
