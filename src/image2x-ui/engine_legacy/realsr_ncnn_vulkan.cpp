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
#include "../ipc/gpu_detection_request.h"
#include "ui_mainwindow.h"
#include "processing_names.h"
#include <QJsonArray>
#include <QMutexLocker>
#include <QTemporaryDir>
#include <QUuid>

int MainWindow::Realsr_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    //============================= 读取设置 ================================
    QString OutPutPath_Final ="";
    //========================= 拆解map得到参数 =============================
    //将状态设定到处理中
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    //得到原文件路径
    QString SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    if(!QFile::exists(SourceFile_fullPath))//判断源文件是否存在
    {
        emit Send_TextBrowser_NewMessage(tr("Error occured when processing [")+SourceFile_fullPath+tr("]. Error: [File does not exist.]"));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();//线程数量统计-1
        return 0;
    }
    const ResolutionLookup resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to read custom resolution: ") + resolution.error);
        return 0;
    }
    //========= 转换到 PNG =========
    QString SourceFile_fullPath_Original = SourceFile_fullPath;
    QTemporaryDir staging(QFileInfo(SourceFile_fullPath_Original).absolutePath() + QStringLiteral("/.image2x-XXXXXX"));
    if (!staging.isValid()) {
        Image_ProcessingFailed(rowNum, tr("Unable to create image staging directory."));
        return 0;
    }
    const QJsonValue customSize = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const QJsonValue customLabel = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width"), resolution.record.value("height")})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked();
    const QString format = ui->comboBox_ImageSaveFormat->currentText();
    QJsonValue sourceAlpha(QJsonValue::Null);
    if ((format == "jpg" || format == "tga") && ui->checkBox_AutoDetectAlphaChannel->isChecked()) {
        const QImage image(SourceFile_fullPath_Original);
        if (!image.isNull()) sourceAlpha = image.hasAlphaChannel();
    }
    const QString requestId = QStringLiteral("real-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {"type", "real_image"}, {"id", requestId}, {"engine", "realsr-ncnn-vulkan"},
        {"original", SourceFile_fullPath_Original}, {"directory", staging.path()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", customSize},
        {"denoise", 0}, {"variant", ui->comboBox_Model_RealsrNCNNVulkan->currentIndex()},
        {"always_use_2x", false}, {"tta", ui->checkBox_TTA_RealsrNCNNVulkan->isChecked()},
        {"multi_gpu", multiGpu},
        {"gpu", multiGpu ? QStringLiteral("auto") : ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()},
        {"tile", QString::number(ui->spinBox_TileSize_RealsrNCNNVulkan->value())}, {"timeout_ms", 120000},
        {"retry_count", ui->spinBox_retry->value() + ForceRetryCount - 1},
        {"aspect", Image_AspectMode()}, {"format", format}, {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel},
        {"scale_text", QString("%1").arg(ui->doubleSpinBox_ScaleRatio_image->value())},
        {"custom_label", customLabel}, {"source_has_alpha", sourceAlpha}
    };
    QString gpuSelectionError;
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647,
        [this, multiGpu, &gpuSelectionError, allocations = QMap<qint64, QMap<QString, QString>>()](const QString &jobId) mutable {
            if (!multiGpu) return;
            const QJsonObject polled = backendClient->runRequestBlocking({
                {"type", "srmd_gpu_poll"}, {"id", "real-gpu-poll"}, {"target_id", jobId}}, 1000);
            if (!polled.value("ok").toBool() || polled.value("event").toString() != "srmd_gpu_poll") return;
            const QJsonObject data = polled.value("data").toObject();
            const QJsonValue stageValue = data.value("stage");
            const QJsonValue generationValue = data.value("generation");
            const int stage = stageValue.toInt(-1);
            const double generation = generationValue.toDouble(-1);
            if (!stageValue.isDouble() || stage < 0 || double(stage) != stageValue.toDouble()
                || !generationValue.isDouble() || generation < 1 || generation > 9007199254740991.0
                || double(qint64(generation)) != generation) return;
            const qint64 key = qint64(generation);
            if (!allocations.contains(key)) {
                // Serialize the bounded selection request with other users of this cursor.
                QMutexLocker lock(&MultiGPU_QMutex_RealsrNcnnVulkan);
                QJsonArray devices;
                for (const auto &device : GPUIDs_List_MultiGPU_RealsrNcnnVulkan) {
                    devices.append(QJsonObject{{"id", device.value("ID")},
                        {"tile", device.value("TileSize")},
                        {"enabled", device.value("isEnabled") == QStringLiteral("true")}});
                }
                const QString selectId = QStringLiteral("realsr-select-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
                const QJsonObject response = backendClient->runRequestBlocking({
                    {"type", "realesrgan_gpu_selection"}, {"id", selectId},
                    {"gpus", devices}, {"cursor", GPU_ID_RealsrNcnnVulkan_MultiGPU}
                }, 1000);
                const QJsonObject selected = response.value("data").toObject();
                const QJsonValue next = selected.value("next_cursor");
                const QJsonValue tile = selected.value("tile");
                if (response.value("id").toString() == selectId && response.value("ok").toBool()
                    && response.value("event").toString() == QStringLiteral("realesrgan_gpu_selection")
                    && !selected.value("gpu").toString().isEmpty() && tile.isDouble()
                    && next.isDouble() && next.toInt(-1) >= 0 && next.toInt(-1) < devices.size()) {
                    allocations.insert(key, QMap<QString, QString>{
                        {"ID", selected.value("gpu").toString()},
                        {"TileSize", QString::number(qint64(tile.toDouble()))}});
                    GPU_ID_RealsrNcnnVulkan_MultiGPU = next.toInt();
                } else {
                    gpuSelectionError = selected.value("message").toString();
                    if (gpuSelectionError.isEmpty())
                        gpuSelectionError = QStringLiteral("Unable to select a RealSR GPU.");
                }
            }
            if (!allocations.contains(key)) {
                backendClient->cancelFramesBlocking(jobId);
                return;
            }
            const auto selected = allocations.value(key);
            backendClient->runRequestBlocking({
                {"type", "srmd_gpu_supply"}, {"id", "real-gpu-supply"}, {"target_id", jobId},
                {"stage", stage}, {"generation", generation}, {"gpu", selected.value("ID")},
                {"tile", selected.value("TileSize")}}, 1000);
        });
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != requestId || !data.value("cleanup_confirmed").toBool()) {
        staging.setAutoRemove(false);
        qWarning().noquote() << "[image2x] unconfirmed image cleanup; staging retained:" << staging.path();
    }
    if (response.value("id").toString() != requestId || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("real_image_result") || !data.value("succeeded").toBool()) {
        QString diagnostic = data.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = data.value("message").toString();
        if (!gpuSelectionError.isEmpty() && !waifu2x_STOP && !QProcess_stop)
            diagnostic = gpuSelectionError;
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture: ") + diagnostic);
        return 0;
    }
    if (data.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
    OutPutPath_Final = data.value("output_path").toString();
    if (OutPutPath_Final.isEmpty() || !QFile::exists(OutPutPath_Final)) {
        Image_ProcessingFailed(rowNum, tr("Unable to save the processed image."));
        return 0;
    }
    FinishStillImageOutcome(rowNum, SourceFile_fullPath_Original, OutPutPath_Final);
    return 0;
}


/*
Realsr_NCNN_Vulkan
预读取引擎配置
*/
QString MainWindow::Realsr_NCNN_Vulkan_PreLoad_Settings()
{
    QString Realsr_NCNN_Vulkan_Settings_str = " ";
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()!="auto")
        {
            Realsr_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID_RealsrNCNNVulkan->currentText()+" ");
        }
        //Tile Size
        Realsr_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_TileSize_RealsrNCNNVulkan->value(),10)+" ");
    }
    //TTA
    if(ui->checkBox_TTA_RealsrNCNNVulkan->isChecked())
    {
        Realsr_NCNN_Vulkan_Settings_str.append("-x ");
    }
    //Model
    QString Waifu2x_folder_path = resolveEngineDirectory(Current_Path, "realsr-ncnn-vulkan");
    switch(ui->comboBox_Model_RealsrNCNNVulkan->currentIndex())
    {
        case 0:
            {
                Realsr_NCNN_Vulkan_Settings_str.append("-m \""+Waifu2x_folder_path+"/models-DF2K_JPEG\" ");
                break;
            }
        case 1:
            {
                Realsr_NCNN_Vulkan_Settings_str.append("-m \""+Waifu2x_folder_path+"/models-DF2K\" ");
                break;
            }
    }
    Realsr_NCNN_Vulkan_Settings_str.append("-j 1:1:1 ");
    //=======================================
    return Realsr_NCNN_Vulkan_Settings_str;
}

/*
================================================================================
                    Realsr NCNN Vulkan 检测可用GPU
=================================================================================
*/
/*
点击检测gpu按键时:
*/
void MainWindow::on_pushButton_DetectGPU_RealsrNCNNVulkan_clicked()
{
    //====
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    Available_GPUID_Realsr_ncnn_vulkan.clear();
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::Realsr_ncnn_vulkan_DetectGPU));
}
/*
检测可用GPU ID中:
*/
int MainWindow::Realsr_ncnn_vulkan_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("realsr-ncnn-vulkan"), &Available_GPUID_Realsr_ncnn_vulkan, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_Realsr_ncnn_vulkan_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_Realsr_ncnn_vulkan.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_Realsr_ncnn_vulkan_DetectGPU_finished();
    return 0;
}
/*
检测完成,向可用gpu列表和多显卡列表内填充数据:
*/
int MainWindow::Realsr_ncnn_vulkan_DetectGPU_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DumpProcessorList_converter->setEnabled(1);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(1);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(1);
    //====
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.clear();
    ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->clear();
    //===
    ui->comboBox_GPUID_RealsrNCNNVulkan->clear();
    ui->comboBox_GPUID_RealsrNCNNVulkan->addItem("auto");
    if(!Available_GPUID_Realsr_ncnn_vulkan.isEmpty())
    {
        for(int i=0; i<Available_GPUID_Realsr_ncnn_vulkan.size(); i++)
        {
            ui->comboBox_GPUID_RealsrNCNNVulkan->addItem(Available_GPUID_Realsr_ncnn_vulkan.at(i));
            AddGPU_MultiGPU_RealsrNcnnVulkan(Available_GPUID_Realsr_ncnn_vulkan.at(i));
        }
    }
    //====
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setText(tr("Detect available GPU ID"));
    //====
    return 0;
}
/*
RealsrNcnnVulkan_MultiGPU
向Realsr_NCNN_Vulkan_ReadSettings()提交显卡信息.
通过 轮流提交显卡信息+多线程 一起实现多显卡
*/
QMap<QString,QString> MainWindow::RealsrNcnnVulkan_MultiGPU()
{
    MultiGPU_QMutex_RealsrNcnnVulkan.lock();
    //====
    int MAX_GPU_ID_RealsrNcnnVulkan = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size()-1;
    if(GPU_ID_RealsrNcnnVulkan_MultiGPU>MAX_GPU_ID_RealsrNcnnVulkan)
    {
        GPU_ID_RealsrNcnnVulkan_MultiGPU=0;
    }
    //======
    QMap<QString,QString> GPUInfo;
    do
    {
        GPUInfo = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(GPU_ID_RealsrNcnnVulkan_MultiGPU);
        if(GPUInfo["isEnabled"] != "true")
        {
            GPU_ID_RealsrNcnnVulkan_MultiGPU++;
            if(GPU_ID_RealsrNcnnVulkan_MultiGPU>MAX_GPU_ID_RealsrNcnnVulkan)
            {
                GPU_ID_RealsrNcnnVulkan_MultiGPU=0;
            }
        }
        else
        {
            break;
        }
    }
    while(true);
    //======
    GPU_ID_RealsrNcnnVulkan_MultiGPU++;
    if(GPU_ID_RealsrNcnnVulkan_MultiGPU>MAX_GPU_ID_RealsrNcnnVulkan)
    {
        GPU_ID_RealsrNcnnVulkan_MultiGPU=0;
    }
    //======
    MultiGPU_QMutex_RealsrNcnnVulkan.unlock();
    return GPUInfo;
}
/*
向多显卡的显卡信息列表中添加显卡信息
*/
void MainWindow::AddGPU_MultiGPU_RealsrNcnnVulkan(QString GPUID)
{
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = "true";
    GPUInfo["TileSize"] = "100";
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.append(GPUInfo);
    ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->addItem(GPUID);
    ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->setCurrentIndex(0);
}

void MainWindow::on_checkBox_MultiGPU_RealsrNcnnVulkan_stateChanged(int)
{
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked())
    {
        ui->comboBox_GPUID_RealsrNCNNVulkan->setEnabled(0);
        ui->frame_TileSize_RealsrNcnnVulkan->setEnabled(0);
        ui->groupBox_GPUSettings_MultiGPU_RealsrNcnnVulkan->setEnabled(1);
    }
    else
    {
        ui->comboBox_GPUID_RealsrNCNNVulkan->setEnabled(1);
        ui->frame_TileSize_RealsrNcnnVulkan->setEnabled(1);
        ui->groupBox_GPUSettings_MultiGPU_RealsrNcnnVulkan->setEnabled(0);
    }
}

void MainWindow::on_checkBox_MultiGPU_RealsrNcnnVulkan_clicked()
{
    if(ui->checkBox_MultiGPU_RealsrNcnnVulkan->isChecked())
    {
        if(GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please detect available GPU ID before enable Multi-GPU."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_RealsrNcnnVulkan->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available GPUs."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_RealsrNcnnVulkan->setChecked(0);
            return;
        }
    }
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan_currentIndexChanged(int)
{
    if(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
    ui->checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan->setChecked(GPUInfo["isEnabled"] == "true");
    ui->spinBox_TileSize_CurrentGPU_MultiGPU_RealsrNcnnVulkan->setValue(GPUInfo["TileSize"].toInt());
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
    if(ui->checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan->isChecked())
    {
        GPUInfo["isEnabled"] = "true";
    }
    else
    {
        GPUInfo["isEnabled"] = "false";
    }
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_RealsrNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex(),GPUInfo);
        ui->checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan->setChecked(1);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 GPUs need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_RealsrNcnnVulkan_valueChanged(int)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex());
    GPUInfo["TileSize"] = QString::number(ui->spinBox_TileSize_CurrentGPU_MultiGPU_RealsrNcnnVulkan->value(),10);
    GPUIDs_List_MultiGPU_RealsrNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan->currentIndex(),GPUInfo);
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_RealsrNcnnVulkan_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_RealsrNcnnVulkan.at(GPU_ID);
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
RealSR 块大小调整按钮
*/
void MainWindow::on_pushButton_Add_TileSize_RealsrNCNNVulkan_clicked()
{
    ui->spinBox_TileSize_RealsrNCNNVulkan->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealsrNCNNVulkan->value()));
}

void MainWindow::on_pushButton_Minus_TileSize_RealsrNCNNVulkan_clicked()
{
    ui->spinBox_TileSize_RealsrNCNNVulkan->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_RealsrNCNNVulkan->value()));
}
