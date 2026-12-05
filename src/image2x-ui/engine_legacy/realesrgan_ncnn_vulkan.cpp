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
*/

#include "mainwindow.h"
#include "../ipc/gpu_detection_request.h"
#include "ui_mainwindow.h"

int MainWindow::RealESRGAN_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    const QString original = Table_model_image->item(rowNum, 2)->text();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    const auto resolution = CustRes_lookup(original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + resolution.error);
        return 0;
    }
    const bool hasCustom = resolution.status == ResolutionLookup::Status::Found;
    const QJsonValue custom = hasCustom
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_TTA_RealESRGAN->isChecked();
    const QString id = QStringLiteral("realesrgan-image-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject job{
        {"type", "realesrgan_full_job"}, {"id", id}, {"original", original},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", custom},
        {"denoise", ui->spinBox_DenoiseLevel_image->value()},
        {"style_index", ui->comboBox_ImageStyle_RealESRGAN->currentIndex()},
        {"anime_model_index", ui->comboBox_Model_2D_RealESRGAN->currentIndex()},
        {"photo_model_index", ui->comboBox_Model_3D_RealESRGAN->currentIndex()},
        {"tta", multiGpu}, {"gpu", ui->comboBox_GPUID_RealESRGAN->currentText()},
        {"tile", ui->spinBox_TileSize_RealESRGAN->value()},
        {"configured_retry_count", ui->spinBox_retry->value()}, {"force_retry_count", ForceRetryCount},
        {"timeout_ms", 120000},
        {"aspect", Image_AspectMode()}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"reprocessing", ReProcess_MissingAlphaChannel},
        {"scale_text", QString("%1").arg(ui->doubleSpinBox_ScaleRatio_image->value())},
        {"custom_label", hasCustom ? QJsonValue(QJsonArray{
            resolution.record.value("width"), resolution.record.value("height")}) : QJsonValue(QJsonValue::Null)}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(job, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QJsonArray>()](const QString &jobId) mutable {
            if (!multiGpu) return;
            const QString pollId = QStringLiteral("realesrgan-poll-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "waifu_gpu_poll"}, {"id", pollId}, {"job_id", jobId}}, 1000);
            if (poll.value("id").toString() != pollId || !poll.value("ok").toBool()
                || poll.value("event").toString() != QStringLiteral("waifu_gpu_poll")) return;
            const QJsonObject data = poll.value("data").toObject();
            if (!data.value("count").isDouble() || data.value("count").toDouble() != 1) return;
            const QJsonValue generationValue = data.value("generation");
            const double number = generationValue.toDouble(-1);
            if (!generationValue.isDouble() || number < 0 || number > 9007199254740991.0) return;
            const qint64 generation = qint64(number);
            if (double(generation) != number) return;
            if (!allocations.contains(generation)) {
                // The mutex also protects animated workers' cursor. It is held
                // only for this bounded selection request, never for an engine.
                QMutexLocker locker(&MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan);
                QJsonArray devices;
                for (const auto &device : GPUIDs_List_MultiGPU_RealESRGAN) {
                    devices.append(QJsonObject{{"id", device.value("ID")},
                        {"tile", device.value("TileSize")},
                        {"enabled", device.value("isEnabled") == QStringLiteral("true")}});
                }
                const QString selectId = QStringLiteral("realesrgan-select-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
                const QJsonObject response = backendClient->runRequestBlocking({
                    {"type", "realesrgan_gpu_selection"}, {"id", selectId},
                    {"gpus", devices}, {"cursor", GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU}
                }, 1000);
                const QJsonObject selected = response.value("data").toObject();
                const QJsonValue next = selected.value("next_cursor");
                const QJsonValue tile = selected.value("tile");
                if (response.value("id").toString() == selectId && response.value("ok").toBool()
                    && response.value("event").toString() == QStringLiteral("realesrgan_gpu_selection")
                    && !selected.value("gpu").toString().isEmpty() && tile.isDouble()
                    && next.isDouble() && next.toInt(-1) >= 0 && next.toInt(-1) < devices.size()) {
                    allocations.insert(generation, QJsonArray{QJsonObject{
                        {"gpu", selected.value("gpu")}, {"tile", tile}}});
                    GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU = next.toInt();
                }
            }
            if (!allocations.contains(generation)) {
                backendClient->cancelFramesBlocking(jobId);
                return;
            }
            backendClient->runRequestBlocking({
                {"type", "waifu_gpu_reply"}, {"id", QStringLiteral("realesrgan-gpu-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
                {"job_id", jobId}, {"generation", number}, {"devices", allocations.value(generation)}}, 1000);
        });
    const QJsonObject result = response.value("data").toObject();
    const QString output = result.value("output_path").toString();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("realesrgan_still_result") || output.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to process the image: ") + result.value("message").toString());
        return 0;
    }
    if (result.value("retried_alpha").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
    const QString stagingDiagnostic = result.value("diagnostic").toString();
    if (!stagingDiagnostic.isEmpty())
        emit Send_TextBrowser_NewMessage(stagingDiagnostic);
    FinishStillImageOutcome(rowNum, original, output);
    return 0;
}

/*
================================================================================
                    RealESRGAN NCNN Vulkan 检测可用GPU
=================================================================================
*/
/*
点击检测gpu按键时:
*/
void MainWindow::on_pushButton_DetectGPU_RealESRGAN_clicked()
{
    //====
    ui->pushButton_DetectGPUID_srmd->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    Available_GPUID_RealESRGAN_ncnn_vulkan.clear();
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU));
}
/*
检测可用GPU ID中:
*/
int MainWindow::RealESRGAN_ncnn_vulkan_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("realesrgan-ncnn-vulkan"), &Available_GPUID_RealESRGAN_ncnn_vulkan, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_RealESRGAN_ncnn_vulkan_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_RealESRGAN_ncnn_vulkan.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_RealESRGAN_ncnn_vulkan_DetectGPU_finished();
    return 0;
}
/*
RealESRGAN_NCNN_Vulkan_MultiGPU
向RealESRGAN_NCNN_Vulkan_ReadSettings()提交显卡信息.
通过 轮流提交显卡信息+多线程 一起实现多显卡
*/
QMap<QString,QString> MainWindow::RealESRGAN_NCNN_Vulkan_MultiGPU()
{
    MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan.lock();
    //====
    int MAX_GPU_ID_RealESRGAN = GPUIDs_List_MultiGPU_RealESRGAN.size()-1;
    if(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_RealESRGAN)
    {
        GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU=0;
    }
    //======
    QMap<QString,QString> GPUInfo;
    do
    {
        GPUInfo = GPUIDs_List_MultiGPU_RealESRGAN.at(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU);
        if(GPUInfo["isEnabled"] != "true")
        {
            GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU++;
            if(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_RealESRGAN)
            {
                GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU=0;
            }
        }
        else
        {
            break;
        }
    }
    while(true);
    //======
    GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU++;
    if(GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_RealESRGAN)
    {
        GPU_ID_RealESRGAN_NCNN_Vulkan_MultiGPU=0;
    }
    //======
    MultiGPU_QMutex_RealESRGAN_NCNN_Vulkan.unlock();
    return GPUInfo;
}

void MainWindow::on_checkBox_MultiGPU_RealESRGAN_stateChanged(int)
{
    if(ui->checkBox_TTA_RealESRGAN->isChecked())
    {
        ui->comboBox_GPUID_RealESRGAN->setEnabled(0);
    }
    else
    {
        ui->comboBox_GPUID_RealESRGAN->setEnabled(1);
    }
}

void MainWindow::on_checkBox_MultiGPU_RealESRGAN_clicked()
{
    if(ui->checkBox_TTA_RealESRGAN->isChecked())
    {
        if(GPUIDs_List_MultiGPU_RealESRGAN.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please detect available GPU ID before enable Multi-GPU."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_TTA_RealESRGAN->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_RealESRGAN.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available GPUs."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_TTA_RealESRGAN->setChecked(0);
            return;
        }
    }
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_RealESRGAN_currentIndexChanged(int)
{
    if(ui->comboBox_GPUID_RealESRGAN->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_RealESRGAN_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
    if(GPUInfo["isEnabled"] == "true")
    {
        GPUInfo["isEnabled"] = "false";
    }
    else
    {
        GPUInfo["isEnabled"] = "true";
    }
    GPUIDs_List_MultiGPU_RealESRGAN.replace(ui->comboBox_GPUID_RealESRGAN->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_RealESRGAN.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_RealESRGAN.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_RealESRGAN.replace(ui->comboBox_GPUID_RealESRGAN->currentIndex(),GPUInfo);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 GPUs need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_RealESRGAN_valueChanged(int arg1)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealESRGAN.at(ui->comboBox_GPUID_RealESRGAN->currentIndex());
    GPUInfo["TileSize"] = QString::number(arg1,10);
    GPUIDs_List_MultiGPU_RealESRGAN.replace(ui->comboBox_GPUID_RealESRGAN->currentIndex(),GPUInfo);
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_RealESRGAN_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_RealESRGAN.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealESRGAN.at(GPU_ID);
        if(GPUInfo["isEnabled"] != "true")
        {
            continue;
        }
        else
        {
            MultiGPUSettings_str.append("GPU ID:["+GPUInfo["ID"]+"] | "+tr("Tile size:")+"["+GPUInfo["TileSize"]+"]\n\n");
        }
    }
    //=========
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Current Multi-GPU settings"));
    MSG->setText(MultiGPUSettings_str);
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
}
/*
RealESRGAN 块大小调整按钮
*/
void MainWindow::on_pushButton_Add_TileSize_RealESRGAN_clicked()
{
    ui->spinBox_TileSize_RealESRGAN->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealESRGAN->value()));
}

void MainWindow::on_pushButton_Minus_TileSize_RealESRGAN_clicked()
{
    ui->spinBox_TileSize_RealESRGAN->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealESRGAN->value()));
}

/*
计算 临时放大倍率
result_map["ScaleRatio_tmp"] = ScaleRatio_tmp;
result_map["Initial_ScaleRatio"] = Initial_ScaleRatio;
*/
QMap<QString,int> MainWindow::Calculate_ScaleRatio_RealESRGAN_NCNNVulkan(int ScaleRatio)
{
    int ScaleRatio_tmp=0;
    int Initial_ScaleRatio=0;
    do
    {
        //判断是否为1
        if(ScaleRatio<=1)
        {
            ScaleRatio_tmp = 2;
            Initial_ScaleRatio = 2;
            break;
        }
        //判断是否为原生支持的倍率
        if(ScaleRatio>=2&&ScaleRatio<=4)
        {
            ScaleRatio_tmp=ScaleRatio;
            Initial_ScaleRatio=ScaleRatio;
            break;
        }
        //若不是原生支持,则判断是否为2,3,4中某个数的幂
        //开始判断是否是3的幂
        if(387420489%ScaleRatio==0)
        {
            ScaleRatio_tmp = ScaleRatio;
            Initial_ScaleRatio = 3;
            break;
        }
        //开始判断是否是2和4的幂,先转换为偶数
        if((ScaleRatio%2)==0)
        {
            ScaleRatio_tmp = ScaleRatio;
        }
        else
        {
            ScaleRatio_tmp = ScaleRatio+1;
        }
        //判断是否是4的幂
        if((((ScaleRatio_tmp&(ScaleRatio_tmp-1))==0)&&(ScaleRatio_tmp&0x555555555))==true)
        {
            Initial_ScaleRatio = 4;
            break;
        }
        //判断是否是2的幂
        if((ScaleRatio_tmp&(ScaleRatio_tmp-1))==0)
        {
            Initial_ScaleRatio = 2;
            break;
        }
        //谁的幂都不是,就比谁更近
        int res_2=0;
        int res_3=0;
        int res_4=0;
        int pow_ = 0;
        for(int i=1; true; i++)
        {
            pow_ =pow(2,i);
            if(pow_>=ScaleRatio)
            {
                res_2=pow_;
                break;
            }
        }
        for(int i=1; true; i++)
        {
            pow_ =pow(3,i);
            if(pow_>=ScaleRatio)
            {
                res_3=pow_;
                break;
            }
        }
        for(int i=1; true; i++)
        {
            pow_ =pow(4,i);
            if(pow_>=ScaleRatio)
            {
                res_4=pow_;
                break;
            }
        }
        QList<int> sort_list;
        sort_list<<res_2<<res_3<<res_4;
        std::sort(sort_list.begin(),sort_list.end());
        int small_res = sort_list.at(0);
        if(small_res == res_4)
        {
            ScaleRatio_tmp=res_4;
            Initial_ScaleRatio=4;
            break;
        }
        if(small_res == res_3)
        {
            ScaleRatio_tmp=res_3;
            Initial_ScaleRatio=3;
            break;
        }
        if(small_res == res_2)
        {
            ScaleRatio_tmp=res_2;
            Initial_ScaleRatio=2;
            break;
        }
        //当倍率为非原生时
        Initial_ScaleRatio=2;
        //如果设定的scaleRatio不是偶数,则+1,并输出到tmp
        if((ScaleRatio%2)==0)
        {
            ScaleRatio_tmp = ScaleRatio;
        }
        else
        {
            ScaleRatio_tmp = ScaleRatio+1;
        }
        //判断是否为2的幂数
        if((ScaleRatio_tmp&(ScaleRatio_tmp-1))!=0)
        {
            for(int i=1; true; i++)
            {
                int pow_ =pow(2,i);
                if(pow_>=ScaleRatio_tmp)
                {
                    ScaleRatio_tmp=pow_;
                    break;
                }
            }
        }
        break;
    }
    while(false);
    QMap<QString,int> result_map;
    result_map["ScaleRatio_tmp"] = ScaleRatio_tmp;
    result_map["Initial_ScaleRatio"] = Initial_ScaleRatio;
    return result_map;
}

void MainWindow::on_checkBox_TTA_RealESRGAN_clicked()
{
}

void MainWindow::on_checkBox_TTA_RealESRGAN_stateChanged(int)
{
}
