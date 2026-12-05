/*
    Copyright (C) 2021  Aaron Feng
    Copyright (C) 2026 AIPEAC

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
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

int MainWindow::Waifu2x_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    //============================= 读取设置 ================================
    int DenoiseLevel = ui->spinBox_DenoiseLevel_image->value();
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
    //========= 转换到 PNG =========
    QString SourceFile_fullPath_Original = SourceFile_fullPath;
    QTemporaryDir staging(QFileInfo(SourceFile_fullPath_Original).absolutePath()
                          + QStringLiteral("/.image2x-XXXXXX"));
    if (!staging.isValid())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to create image staging directory."));
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
        emit Send_progressbar_Add();
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();
        return 0;
    }
    //===============
    //检查是是否有自定义分辨率
    const auto customResolution = CustRes_lookup(SourceFile_fullPath_Original);
    if (customResolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + customResolution.error);
        return 0;
    }
    const QJsonValue customSize = customResolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{customResolution.record.value("width").toInt(),
                               customResolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const QJsonValue customLabel = customResolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{customResolution.record.value("width"), customResolution.record.value("height")})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked();
    const QString gpu = ui->comboBox_GPUID->currentText();
    const int tile = ui->spinBox_TileSize->value();
    const int retries = ui->spinBox_retry->value() + ForceRetryCount - 1;
    const QString requestId = QStringLiteral("waifu-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {"type", "waifu2x_image"}, {"id", requestId}, {"action", "run"},
        {"original", SourceFile_fullPath_Original}, {"directory", staging.path()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", customSize},
        {"denoise", DenoiseLevel}, {"model_index", ui->comboBox_model_vulkan->currentIndex()},
        {"style_index", ui->comboBox_ImageStyle->currentIndex()},
        {"tta", ui->checkBox_TTA_vulkan->isChecked()}, {"multi_gpu", multiGpu},
        {"gpu", gpu == QStringLiteral("auto") ? QJsonValue(QJsonValue::Null) : QJsonValue(gpu)},
        {"tile", tile}, {"timeout_ms", 120000},
        {"retry_count", retries},
        {"aspect", Image_AspectMode()}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"reprocess", ReProcess_MissingAlphaChannel},
        {"version_index", ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex()},
        {"scale_label", QString("%1x").arg(ui->doubleSpinBox_ScaleRatio_image->value())},
        {"custom_label", customLabel}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QJsonArray>()](const QString &jobId) mutable {
            const QString pollId = QStringLiteral("waifu-poll-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            const QJsonObject polled = backendClient->runRequestBlocking({
                {"type", "waifu_gpu_poll"}, {"id", pollId}, {"job_id", jobId}}, 1000);
            if (polled.value("id").toString() != pollId || !polled.value("ok").toBool()
                || polled.value("event").toString() != QStringLiteral("waifu_gpu_poll"))
                return;
            const QJsonObject pollData = polled.value("data").toObject();
            const QJsonValue countValue = pollData.value("count");
            const int count = countValue.toInt(-1);
            if (!countValue.isDouble() || count < 1 || countValue.toDouble() != count || !multiGpu)
                return;
            const QJsonValue generationValue = pollData.value("generation");
            const double number = generationValue.toDouble(-1);
            if (!generationValue.isDouble() || number < 0 || number > 9007199254740991.0)
                return;
            const qint64 generation = qint64(number);
            if (double(generation) != number)
                return;
            if (!allocations.contains(generation)) {
                QJsonArray devices;
                for (int i = 0; i < count; ++i) {
                    // The existing cursor is shared with other workloads. Hold
                    // its lock until Rust returns the next cursor.
                    QMutexLocker lock(&MultiGPU_QMutex_Waifu2xNCNNVulkan);
                    QJsonArray gpus;
                    for (const auto &entry : GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan)
                        gpus.append(QJsonObject{{"id", entry.value("ID")},
                            {"tile", entry.value("TileSize")},
                            {"enabled", entry.value("isEnabled") == QStringLiteral("true")}});
                    const int cursor = GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU >= gpus.size()
                        ? 0 : GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU;
                    const QString selectId = QStringLiteral("waifu-select-%1")
                        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
                    const QJsonObject selection = backendClient->runRequestBlocking({
                        {"type", "realesrgan_gpu_selection"}, {"id", selectId},
                        {"gpus", gpus}, {"cursor", cursor}}, 1000);
                    const QJsonObject selected = selection.value("data").toObject();
                    const int next = selected.value("next_cursor").toInt(-1);
                    if (selection.value("id").toString() != selectId || !selection.value("ok").toBool()
                        || selection.value("event").toString() != QStringLiteral("realesrgan_gpu_selection")
                        || !selected.value("gpu").isString() || !selected.value("tile").isDouble()
                        || next < 0 || next >= gpus.size()) {
                        qWarning().noquote() << "[image2x] Waifu GPU selection failed:"
                                             << selected.value("message").toString();
                        return;
                    }
                    GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU = next;
                    devices.append(QJsonObject{{"gpu", selected.value("gpu")},
                                               {"tile", selected.value("tile")}});
                }
                allocations.insert(generation, devices);
            }
            backendClient->runRequestBlocking({
                {"type", "waifu_gpu_reply"},
                {"id", QStringLiteral("waifu-reply-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
                {"job_id", jobId}, {"generation", number},
                {"devices", allocations.value(generation)}}, 1000);
        });
    const QJsonObject responseData = response.value("data").toObject();
    if (response.value("id").toString() != requestId
        || !responseData.value("cleanup_confirmed").toBool()) {
        staging.setAutoRemove(false);
        qWarning().noquote() << "[image2x] unconfirmed image cleanup; staging retained:" << staging.path();
    }
    if (response.value("id").toString() != requestId || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("waifu2x_image_result")
        || !responseData.value("succeeded").toBool()) {
        QString diagnostic = responseData.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = responseData.value("message").toString();
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture: ") + diagnostic);
        return 0;
    }
    if (responseData.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
    OutPutPath_Final = responseData.value("output_path").toString();
    if (OutPutPath_Final.isEmpty() || !QFile::exists(OutPutPath_Final)) {
        Image_ProcessingFailed(rowNum, tr("Unable to save the processed image."));
        return 0;
    }
    if (OutPutPath_Final.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Unable to save the processed image."));
        return 0;
    }
    //================== 检查是否丢失了透明通道 =====================
    //============================= 删除原文件 & 更新table status ============================
    FinishStillImageOutcome(rowNum, SourceFile_fullPath_Original, OutPutPath_Final);
    return 0;
}

/*
================================================================================
                    WAIFU2X NCNN VULKAN 检测可用GPU
=================================================================================
*/
void MainWindow::on_pushButton_DetectGPU_clicked()
{
    //====
    ui->pushButton_DetectGPU->setText(tr("Detecting, please wait..."));
    //====
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    Available_GPUID.clear();
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::Waifu2x_DetectGPU));
}

int MainWindow::Waifu2x_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("waifu2x-ncnn-vulkan"), &Available_GPUID, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_Waifu2x_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_Waifu2x_DetectGPU_finished();
    return 0;
}

int MainWindow::Waifu2x_DetectGPU_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DumpProcessorList_converter->setEnabled(1);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(1);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(1);
    //====
    GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.clear();
    ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->clear();
    ui->comboBox_GPUID->clear();
    ui->comboBox_GPUID->addItem("auto");
    if(!Available_GPUID.isEmpty())
    {
        for(int i=0; i<Available_GPUID.size(); i++)
        {
            ui->comboBox_GPUID->addItem(Available_GPUID.at(i));
            AddGPU_MultiGPU_Waifu2xNCNNVulkan(Available_GPUID.at(i));
        }
    }
    //====
    ui->pushButton_DetectGPU->setText(tr("Detect available GPU ID"));
    //====
    return 0;
}

/*
Waifu2x_NCNN_Vulkan
预读取引擎配置
*/
QString MainWindow::Waifu2x_NCNN_Vulkan_PreLoad_Settings()
{
    QString Waifu2x_NCNN_Vulkan_Settings_str = " ";
    //TTA
    if(ui->checkBox_TTA_vulkan->isChecked())
    {
        Waifu2x_NCNN_Vulkan_Settings_str.append("-x ");
    }
    if(ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID->currentText()!="auto")
        {
            Waifu2x_NCNN_Vulkan_Settings_str.append("-g "+ui->comboBox_GPUID->currentText()+" ");
        }
        //Tile Size
        Waifu2x_NCNN_Vulkan_Settings_str.append("-t "+QString::number(ui->spinBox_TileSize->value(),10)+" ");
    }
    //Model
    int ImageStyle = ui->comboBox_ImageStyle->currentIndex();
    QString model_path="";
    if(ui->comboBox_model_vulkan->currentIndex()==0)
    {
        if(ImageStyle==0)
        {
            model_path = Waifu2x_ncnn_vulkan_FolderPath+"/models-upconv_7_anime_style_art_rgb";
        }
        else
        {
            model_path = Waifu2x_ncnn_vulkan_FolderPath+"/models-upconv_7_photo";
        }
    }
    if(ui->comboBox_model_vulkan->currentIndex()==1)
    {
        model_path = Waifu2x_ncnn_vulkan_FolderPath+"/models-cunet";
    }
    Waifu2x_NCNN_Vulkan_Settings_str.append("-m \""+model_path+"\" ");
    Waifu2x_NCNN_Vulkan_Settings_str.append("-j 1:1:1 ");
    //=======================================
    return Waifu2x_NCNN_Vulkan_Settings_str;
}
/*
Waifu2x_NCNN_Vulkan
显卡切换
*/
QMap<QString,QString> MainWindow::Waifu2x_NCNN_Vulkan_MultiGPU()
{
    MultiGPU_QMutex_Waifu2xNCNNVulkan.lock();
    int MAX_GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU = GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.size()-1;
    if(GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU)
    {
        GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU=0;
    }
    //======
    QMap<QString,QString> GPUInfo;
    do
    {
        GPUInfo = GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.at(GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU);
        if(GPUInfo["isEnabled"] != "true")
        {
            GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU++;
            if(GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU)
            {
                GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU=0;
            }
        }
        else
        {
            break;
        }
    }
    while(true);
    //======
    GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU++;
    if(GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU>MAX_GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU)
    {
        GPU_ID_Waifu2x_NCNN_Vulkan_MultiGPU=0;
    }
    //======
    MultiGPU_QMutex_Waifu2xNCNNVulkan.unlock();
    return GPUInfo;
}

void MainWindow::on_checkBox_MultiGPU_Waifu2xNCNNVulkan_clicked()
{
    if(ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked())
    {
        if(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please detect available GPU ID before enable Multi-GPU."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available GPUs."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->setChecked(0);
            return;
        }
        if(ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex()!=0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Warning"));
            MSG->setText(tr("Old versions of Waifu2x-NCNN-Vulkan doesn't support Multi-GPUs when processing Video and GIF."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            return;
        }
    }
}

void MainWindow::AddGPU_MultiGPU_Waifu2xNCNNVulkan(QString GPUID)
{
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = "true";
    GPUInfo["TileSize"] = "100";
    GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.append(GPUInfo);
    ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->addItem(GPUID);
    ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->setCurrentIndex(0);
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan_currentIndexChanged(int)
{
    if(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->currentIndex());
    ui->checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan->setChecked(GPUInfo["isEnabled"] == "true");
    ui->spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan->setValue(GPUInfo["TileSize"].toInt());
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan_valueChanged(int)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->currentIndex());
    GPUInfo["TileSize"] = QString::number(ui->spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan->value(),10);
    GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->currentIndex(),GPUInfo);
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->currentIndex());
    if(ui->checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan->isChecked())
    {
        GPUInfo["isEnabled"] = "true";
    }
    else
    {
        GPUInfo["isEnabled"] = "false";
    }
    GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan->currentIndex(),GPUInfo);
        ui->checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan->setChecked(1);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 GPUs need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
}

void MainWindow::on_checkBox_MultiGPU_Waifu2xNCNNVulkan_stateChanged(int)
{
    if(ui->checkBox_MultiGPU_Waifu2xNCNNVulkan->isChecked())
    {
        ui->comboBox_GPUID->setEnabled(0);
        ui->frame_TileSize_W2xNcnnVulkan->setEnabled(0);
        ui->groupBox_GPUSettings_MultiGPU_Waifu2xNCNNVulkan->setEnabled(1);
    }
    else
    {
        ui->comboBox_GPUID->setEnabled(1);
        ui->frame_TileSize_W2xNcnnVulkan->setEnabled(1);
        ui->groupBox_GPUSettings_MultiGPU_Waifu2xNCNNVulkan->setEnabled(0);
    }
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_Waifu2xNCNNVulkan_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan.at(GPU_ID);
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
W2x NCNN Vulkan 块大小调整按钮 +
*/
void MainWindow::on_pushButton_TileSize_Add_W2xNCNNVulkan_clicked()
{
    ui->spinBox_TileSize->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize->value()));
}
/*
W2x NCNN Vulkan 块大小调整按钮 -
*/
void MainWindow::on_pushButton_TileSize_Minus_W2xNCNNVulkan_clicked()
{
    ui->spinBox_TileSize->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize->value()));
}
