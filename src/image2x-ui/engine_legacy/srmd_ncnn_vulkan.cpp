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
#include "caffe_settings.h"
#include "device_control_request.h"
#include "gpu_selection_request.h"
#include "media_planning_request.h"
#include "ui_mainwindow.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMutexLocker>
#include <QUuid>

int MainWindow::SRMD_NCNN_Vulkan_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    return SRMD_Linux_Image(rowNum, ReProcess_MissingAlphaChannel, QStringLiteral("srmd-ncnn-vulkan"));
}

int MainWindow::SRMD_Linux_Image(int rowNum,bool ReProcess_MissingAlphaChannel,const QString &engine)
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
        return 0;
    }
    const ResolutionLookup resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to read custom resolution: ") + resolution.error);
        return 0;
    }
    //========= 转换到 PNG =========
    QString SourceFile_fullPath_Original = SourceFile_fullPath;
    // The core decides which of the slot's controls this engine honours.
    if (!LoadWidgetPolicy()) {
        Image_ProcessingFailed(rowNum, tr("Unable to read the engine widget policy: ") + engine);
        return 0;
    }
    const QJsonObject capabilities = widgetPolicyTable.value(QStringLiteral("capabilities"))
        .toObject().value(QStringLiteral("image")).toObject()
        .value(engine).toObject();
    if (capabilities.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("The engine widget policy has no entry for: ") + engine);
        return 0;
    }
    // The core names the controls this engine reads; an absent name means the
    // engine takes no TTA, device or tile at all.
    const QString ttaName = capabilities.value(QStringLiteral("tta")).toString();
    const QString deviceName = capabilities.value(QStringLiteral("device")).toString();
    const QString tileName = capabilities.value(QStringLiteral("tile")).toString();
    QCheckBox *ttaBox = ttaName.isEmpty() ? nullptr : findChild<QCheckBox *>(ttaName);
    QComboBox *deviceBox = deviceName.isEmpty() ? nullptr : findChild<QComboBox *>(deviceName);
    QSpinBox *tileBox = tileName.isEmpty() ? nullptr : findChild<QSpinBox *>(tileName);
    const bool caffe = capabilities.value(QStringLiteral("caffe_settings")).toBool();
    const QJsonObject caffeSettings = caffe ? CaffeSettings::read(ui) : QJsonObject();
    if (caffe && caffeSettings.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Invalid Caffe GPU settings."));
        return 0;
    }
    QJsonObject caffeChoice;
    if (caffe) {
        caffeChoice = MediaPlanning::caffeSelection(backendClient, {
            {"style_index", ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex()},
            {"model_2d_index", ui->comboBox_Model_2D_Waifu2xCaffe->currentIndex()},
            {"model_3d_index", ui->comboBox_Model_3D_Waifu2xCaffe->currentIndex()},
            {"process_index", ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex()}});
        if (caffeChoice.isEmpty()) {
            Image_ProcessingFailed(rowNum, tr("Invalid Caffe model or processor."));
            return 0;
        }
    }
    const QJsonValue customSize = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = capabilities.value(QStringLiteral("per_pass_devices")).toBool()
        && ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked();
    const QString format = ui->comboBox_ImageSaveFormat->currentText();
    const QString requestId = QStringLiteral("srmd-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {"type", "srmd_image"}, {"id", requestId},
        {"engine", engine},
        {"caffe_model", caffeChoice.value("model")},
        {"caffe_process", caffeChoice.value("process")},
        {"caffe_gpu", ui->spinBox_GPUID_Waifu2xCaffe->value()},
        {"caffe_batch", ui->spinBox_BatchSize_Waifu2xCaffe->value()},
        {"caffe_crop", ui->spinBox_SplitSize_Waifu2xCaffe->value()},
        {"caffe_devices", caffeSettings.value("devices").toArray()},
        {"original", SourceFile_fullPath_Original},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", customSize},
        {"denoise", DenoiseLevel}, {"tta", ttaBox && ttaBox->isChecked()},
        {"multi_gpu", multiGpu},
        {"gpu", deviceBox ? QJsonValue(deviceBox->currentText()) : QJsonValue()},
        {"tile", tileBox ? tileBox->value() : 0},
        {"timeout_ms", 120000},
        {"configured_retry_count", ui->spinBox_retry->value()},
        {"force_retry_count", ForceRetryCount},
        {"aspect", Image_AspectMode()}, {"format", format}, {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QPair<QString, QString>>()](const QString &jobId) mutable {
            if (!multiGpu) return;
            const QJsonObject polled = backendClient->runRequestBlocking({
                {"type", "srmd_gpu_poll"}, {"id", "srmd-gpu-poll"}, {"target_id", jobId}
            }, 1000);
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
                QJsonArray devices;
                {
                    QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
                    devices = GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
                }
                QString gpu, tile, selectionError;
                if (!GpuSelection::next(backendClient, QStringLiteral("srmd-ncnn-vulkan"), devices,
                                        &gpu, &tile, &selectionError))
                    return;
                allocations.insert(key, qMakePair(gpu, tile));
            }
            const auto selected = allocations.value(key);
            backendClient->runRequestBlocking({
                {"type", "srmd_gpu_supply"}, {"id", "srmd-gpu-supply"}, {"target_id", jobId},
                {"stage", stage}, {"generation", generation}, {"gpu", selected.first},
                {"tile", selected.second}
            }, 1000);
        });
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != requestId || !response.value("ok").toBool()
        || response.value("event").toString() != "srmd_image_result" || !data.value("succeeded").toBool()) {
        QString diagnostic = data.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = data.value("message").toString();
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture: ") + diagnostic);
        return 0;
    }
    if (data.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[")+SourceFile_fullPath_Original+tr("].\nIf the reprocessing happens a lot, you should consider enable [Always pre-process images with Alpha Channel] in [Additional settings]."));
    if (!data.value("diagnostic").toString().isEmpty())
        emit Send_TextBrowser_NewMessage(data.value("diagnostic").toString());
    OutPutPath_Final = data.value("output_path").toString();
    if (OutPutPath_Final.isEmpty() || !QFile::exists(OutPutPath_Final)) {
        Image_ProcessingFailed(rowNum, tr("Unable to save the processed image."));
        return 0;
    }
    //============================= 删除原文件 &  & 更新table status ============================
    FinishStillImageOutcome(rowNum, SourceFile_fullPath_Original, OutPutPath_Final);
    return 0;
}

/*
SRMD 检测可用GPU
*/
void MainWindow::on_pushButton_DetectGPUID_srmd_clicked()
{
    //===
    ui->pushButton_DetectGPUID_srmd->setText(tr("Detecting, please wait..."));
    //===
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    Available_GPUID_srmd.clear();
    gpuDetectionFutures.append(QtConcurrent::run(this, &MainWindow::SRMD_DetectGPU));
}

int MainWindow::SRMD_DetectGPU()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available GPU, please wait."));
    QString diagnostic;
    const bool detected = GpuDetectionRequest::run(backendClient, QStringLiteral("srmd-ncnn-vulkan"), &Available_GPUID_srmd, &diagnostic,
                                                    [this] { return gpuDetectionStop.load() || QProcess_stop.load(); });
    if (!diagnostic.isEmpty()) emit Send_TextBrowser_NewMessage(diagnostic);
    if (!detected) { emit Send_SRMD_DetectGPU_finished(); return 0; }
    //===============
    emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    if(Available_GPUID_srmd.isEmpty())
    {
        Send_TextBrowser_NewMessage(tr("No available GPU ID detected!"));
    }
    emit Send_SRMD_DetectGPU_finished();
    return 0;
}

void MainWindow::SRMD_DetectGPU_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DumpProcessorList_converter->setEnabled(1);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(1);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(1);
    //====
    GPUIDs_List_MultiGPU_SrmdNcnnVulkan.clear();
    ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->clear();
    ui->comboBox_GPUID_srmd->clear();
    ui->comboBox_GPUID_srmd->addItem("auto");
    if(!Available_GPUID_srmd.isEmpty())
    {
        for(int i=0; i<Available_GPUID_srmd.size(); i++)
        {
            ui->comboBox_GPUID_srmd->addItem(Available_GPUID_srmd.at(i));
            AddGPU_MultiGPU_SrmdNcnnVulkan(Available_GPUID_srmd.at(i));
        }
    }
    //===
    ui->pushButton_DetectGPUID_srmd->setText(tr("Detect available GPU ID"));
    //===
}
void MainWindow::AddGPU_MultiGPU_SrmdNcnnVulkan(QString GPUID)
{
    LoadWidgetPolicy();
    const QString engine = QStringLiteral("srmd-ncnn-vulkan");
    const bool disableNew = DeviceRows::disablesNewRows(widgetPolicyTable, engine)
        && !GPUIDs_List_MultiGPU_SrmdNcnnVulkan.isEmpty();
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = disableNew ? QStringLiteral("false") : QStringLiteral("true");
    GPUInfo["TileSize"] = DeviceRows::newTile(widgetPolicyTable, engine);
    GPUIDs_List_MultiGPU_SrmdNcnnVulkan.append(GPUInfo);
    ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->addItem(GPUID);
    ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->setCurrentIndex(0);
}

void MainWindow::on_checkBox_MultiGPU_SrmdNCNNVulkan_stateChanged(int)
{
    if(ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked())
    {
        ui->comboBox_GPUID_srmd->setEnabled(0);
        ui->frame_TileSize_SrmdNcnnVulkan->setEnabled(0);
        ui->groupBox_GPUSettings_MultiGPU_SrmdNCNNVulkan->setEnabled(1);
    }
    else
    {
        ui->comboBox_GPUID_srmd->setEnabled(1);
        ui->frame_TileSize_SrmdNcnnVulkan->setEnabled(1);
        ui->groupBox_GPUSettings_MultiGPU_SrmdNCNNVulkan->setEnabled(0);
    }
}

void MainWindow::on_checkBox_MultiGPU_SrmdNCNNVulkan_clicked()
{
    QJsonArray devices;
    {
        QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
        devices = GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
    }
    const QJsonObject control = DeviceControl::multiGpu(backendClient,
        ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked(), devices);
    DeviceControl::applyToggle(control, ui->checkBox_MultiGPU_SrmdNCNNVulkan);
    DeviceControl::showNotice(control);
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan_clicked()
{
    const int index = ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex();
    QJsonArray devices;
    {
        QMutexLocker lock(&MultiGPU_QMutex_SrmdNcnnVulkan);
        devices = GpuSelection::devices(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
    }
    const QJsonObject control = DeviceControl::enable(backendClient, devices, index,
        ui->checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan->isChecked());
    if (control.isEmpty()) return;
    GPUIDs_List_MultiGPU_SrmdNcnnVulkan = DeviceControl::rows(control);
    DeviceControl::applyDevice(control, index, ui->checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan);
    DeviceControl::showNotice(control);
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan_currentIndexChanged(int)
{
    if(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_SrmdNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex());
    ui->checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan->setChecked(GPUInfo["isEnabled"] == "true");
    ui->spinBox_TileSize_CurrentGPU_MultiGPU_SrmdNCNNVulkan->setValue(GPUInfo["TileSize"].toInt());
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_SrmdNCNNVulkan_valueChanged(int)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_SrmdNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex());
    GPUInfo["TileSize"] = QString::number(ui->spinBox_TileSize_CurrentGPU_MultiGPU_SrmdNCNNVulkan->value(),10);
    GPUIDs_List_MultiGPU_SrmdNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex(),GPUInfo);
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_SrmdNCNNVulkan_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_SrmdNcnnVulkan.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_SrmdNcnnVulkan.at(GPU_ID);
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
SRMD 块大小调整按钮
*/
void MainWindow::on_pushButton_Add_TileSize_SrmdNCNNVulkan_clicked()
{
    ui->spinBox_TileSize_srmd->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_srmd->value()));
}

void MainWindow::on_pushButton_Minus_TileSize_SrmdNCNNVulkan_clicked()
{
    ui->spinBox_TileSize_srmd->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_TileSize_srmd->value()));
}
