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
#include "../ipc/gpu_detection_request.h"
#include "device_control_request.h"

/*
================================================================================
                    REFI NCNN VULKAN 检测可用GPU
=================================================================================
*/

void MainWindow::on_pushButton_DetectGPU_VFI_clicked()
{
    // The cached core policy names the engine behind each selector index.
    LoadWidgetPolicy();
    frameGpuDetectionEngine = widgetPolicyTable.value(QStringLiteral("vfi_engines")).toObject()
        .value(QString::number(ui->comboBox_Engine_VFI->currentIndex())).toObject()
        .value(QStringLiteral("engine")).toString();
    ui->comboBox_Engine_VFI->setEnabled(false);
    //====
    ui->pushButton_DetectGPU_VFI->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->comboBox_GPUID_VFI->setEnabled(0);
    ui->pushButton_DetectGPU_VFI->setEnabled(0);
    Available_GPUID_FrameInterpolation.clear();
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::FrameInterpolation_DetectGPU));
}

int MainWindow::FrameInterpolation_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    //===============
    //==============
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, frameGpuDetectionEngine, &Available_GPUID_FrameInterpolation, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_FrameInterpolation_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_FrameInterpolation.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_FrameInterpolation_DetectGPU_finished();
    return 0;
}

int MainWindow::FrameInterpolation_DetectGPU_finished()
{
    ui->comboBox_Engine_VFI->setEnabled(true);
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU_VFI->setEnabled(1);
    if(ui->checkBox_MultiGPU_VFI->isChecked()==false)ui->comboBox_GPUID_VFI->setEnabled(1);
    //====
    ui->comboBox_GPUID_VFI->clear();
    ui->comboBox_GPUID_VFI->addItem("auto");
    if(!Available_GPUID_FrameInterpolation.isEmpty())
    {
        QString AvaIDs_Str=tr("Available GPU IDs for current Frame Interpolation engine:[");
        for(int i=0; i<Available_GPUID_FrameInterpolation.size(); i++)
        {
            ui->comboBox_GPUID_VFI->addItem(Available_GPUID_FrameInterpolation.at(i));
            if(i == (Available_GPUID_FrameInterpolation.size()-1))
            {
                AvaIDs_Str.append(Available_GPUID_FrameInterpolation.at(i));
            }
            else
            {
                AvaIDs_Str.append(Available_GPUID_FrameInterpolation.at(i)+",");
            }
        }
        AvaIDs_Str.append("]");
        emit Send_TextBrowser_NewMessage(AvaIDs_Str);
    }
    //====
    ui->pushButton_DetectGPU_VFI->setText(tr("Detect available GPU ID"));
    //====
    return 0;
}

void MainWindow::on_lineEdit_MultiGPU_IDs_VFI_editingFinished()
{
    QString TMP_str = ui->lineEdit_MultiGPU_IDs_VFI->text();
    TMP_str = TMP_str.trimmed().replace("，",",").remove(" ").remove("　");
    ui->lineEdit_MultiGPU_IDs_VFI->setText(TMP_str);
}

void MainWindow::on_checkBox_MultiGPU_VFI_stateChanged(int)
{
    bool tmp_bool = ui->checkBox_MultiGPU_VFI->isChecked();
    ui->comboBox_GPUID_VFI->setEnabled(!tmp_bool);
    ui->lineEdit_MultiGPU_IDs_VFI->setEnabled(tmp_bool);
    ui->pushButton_Verify_MultiGPU_VFI->setEnabled(tmp_bool);
}

void MainWindow::on_groupBox_FrameInterpolation_clicked()
{
    ui->frame_FrameInterpolation->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    ui->spinBox_MultipleOfFPS_VFI->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    ui->pushButton_MultipleOfFPS_VFI_ADD->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    ui->pushButton_MultipleOfFPS_VFI_MIN->setEnabled(ui->groupBox_FrameInterpolation->isChecked());
    on_comboBox_Engine_VFI_currentIndexChanged(0);
    on_checkBox_MultiGPU_VFI_stateChanged(0);
    if(ui->groupBox_FrameInterpolation->isChecked()==false)
    {
        ui->checkBox_FrameInterpolationOnly_Video->setEnabled(0);
        ui->checkBox_FrameInterpolationOnly_Video->setChecked(0);
    }
    else
    {
        ui->checkBox_FrameInterpolationOnly_Video->setEnabled(1);
    }
    if(ui->checkBox_EnableVFI_Home->isChecked() != ui->groupBox_FrameInterpolation->isChecked())
    {
        ui->checkBox_EnableVFI_Home->setChecked(ui->groupBox_FrameInterpolation->isChecked());
    }
}

void MainWindow::on_checkBox_EnableVFI_Home_clicked()
{
    if(ui->checkBox_EnableVFI_Home->isChecked() != ui->groupBox_FrameInterpolation->isChecked())
    {
        ui->groupBox_FrameInterpolation->setChecked(ui->checkBox_EnableVFI_Home->isChecked());
        on_groupBox_FrameInterpolation_clicked();
    }
}


void MainWindow::on_checkBox_isCompatible_RifeNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_RifeNcnnVulkan->setChecked(isCompatible_RifeNcnnVulkan);
}

void MainWindow::on_checkBox_isCompatible_CainNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_CainNcnnVulkan->setChecked(isCompatible_CainNcnnVulkan);
}

void MainWindow::on_checkBox_isCompatible_DainNcnnVulkan_clicked()
{
    ui->checkBox_isCompatible_DainNcnnVulkan->setChecked(isCompatible_DainNcnnVulkan);
}

void MainWindow::on_comboBox_Engine_VFI_currentIndexChanged(int)
{
    LoadWidgetPolicy();
    const int engineIndex = ui->comboBox_Engine_VFI->currentIndex();
    if(Old_FrameInterpolation_Engine_Index!=engineIndex)
    {
        Available_GPUID_FrameInterpolation.clear();
        FrameInterpolation_DetectGPU_finished();
        ui->lineEdit_MultiGPU_IDs_VFI->setText("");
    }
    // The core names the model selector and the controls each engine honours.
    const QJsonObject row = widgetPolicyTable.value(QStringLiteral("vfi_engines")).toObject()
        .value(QString::number(engineIndex)).toObject();
    if(!row.isEmpty())
    {
        const QString modelWidget = row.value(QStringLiteral("model_widget")).toString();
        ui->comboBox_Model_VFI->setVisible(modelWidget == QStringLiteral("comboBox_Model_VFI"));
        ui->comboBox_Model_IFRNet->setVisible(modelWidget == QStringLiteral("comboBox_Model_IFRNet"));
        if(QComboBox *model = findChild<QComboBox *>(modelWidget))
            model->setEnabled(row.value(QStringLiteral("model_enabled")).toBool());
        ui->checkBox_TTA_VFI->setEnabled(row.value(QStringLiteral("tta")).toBool());
        ui->checkBox_UHD_VFI->setEnabled(row.value(QStringLiteral("uhd")).toBool());
        ui->spinBox_TileSize_VFI->setEnabled(row.value(QStringLiteral("tile")).toBool());
        // The core declares which engines only accept a power-of-two multiple.
        const QJsonObject steps = widgetPolicyTable.value(QStringLiteral("spin_steps")).toObject()
            .value(QStringLiteral("spinBox_MultipleOfFPS_VFI")).toObject();
        const int multiple = ui->spinBox_MultipleOfFPS_VFI->value();
        if (steps.value(QStringLiteral("per_engine")).toObject()
                .value(QString::number(engineIndex)).toString() == QStringLiteral("power_of_two")
            && (multiple & (multiple - 1)) != 0)
            ui->spinBox_MultipleOfFPS_VFI->setValue(steps.value(QStringLiteral("minimum")).toInt());
    }
    Old_FrameInterpolation_Engine_Index = engineIndex;
}

void MainWindow::on_pushButton_Verify_MultiGPU_VFI_clicked()
{
    DeviceControl::verify(backendClient, ui->lineEdit_MultiGPU_IDs_VFI, QStringLiteral("interpolation"),
        ui->lineEdit_MultiGPU_IDs_VFI->text(), [this](const QJsonObject &data) {
        if (!data.value("ids").isArray()) {
            QMessageBox::warning(this, tr("Error"), tr("Unable to verify GPU configuration."));
            return;
        }
        const QJsonArray ids = data.value("ids").toArray();
        QString result;
        for (int i = 0; i < ids.size(); ++i) {
            if (!ids.at(i).isString()) {
                QMessageBox::warning(this, tr("Error"), tr("Unable to verify GPU configuration."));
                return;
            }
            result += "GPU [" + QString::number(i) + "]: ID:[" + ids.at(i).toString() + "]\n\n";
        }
        if (result.isEmpty()) result = tr("Current configuration is wrong or empty.");
        QMessageBox *message = new QMessageBox();
        message->setWindowTitle(tr("GPUs List"));
        message->setText(result);
        message->setIcon(QMessageBox::Information);
        message->setModal(true);
        message->show();
    });
}

void MainWindow::on_checkBox_MultiThread_VFI_stateChanged(int)
{
    if(ui->checkBox_MultiThread_VFI->isChecked())
    {
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setEnabled(1);
        ui->spinBox_NumOfThreads_VFI->setEnabled(1);
    }
    else
    {
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setEnabled(0);
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setChecked(0);
        ui->spinBox_NumOfThreads_VFI->setEnabled(0);
        ui->spinBox_NumOfThreads_VFI->setValue(1);
    }
}

void MainWindow::on_checkBox_MultiThread_VFI_clicked()
{
    if(ui->checkBox_MultiThread_VFI->isChecked())
    {
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setEnabled(1);
        ui->checkBox_AutoAdjustNumOfThreads_VFI->setChecked(1);
        //========================
        QMessageBox *MSG_2 = new QMessageBox();
        MSG_2->setWindowTitle(tr("Warning"));
        MSG_2->setText(tr("The multi-threading of the frame interpolation engines is NOT very stable, we don't recommend you to enable this option."));
        MSG_2->setIcon(QMessageBox::Warning);
        MSG_2->setModal(true);
        MSG_2->show();
    }
}
