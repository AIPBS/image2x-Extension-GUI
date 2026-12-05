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
#include "ui_mainwindow.h"
#include <QJsonArray>
#include <QJsonObject>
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
    const bool cuda = engine == QStringLiteral("srmd-cuda");
    const bool caffe = engine == QStringLiteral("waifu2x-caffe");
    const QJsonObject caffeSettings = caffe ? CaffeSettings::read(ui) : QJsonObject();
    if (caffe && caffeSettings.isEmpty()) {
        Image_ProcessingFailed(rowNum, tr("Invalid Caffe GPU settings."));
        return 0;
    }
    const QStringList caffe2d{"anime_style_art", "anime_style_art_rgb", "cunet", "photo",
        "upconv_7_anime_style_art_rgb", "upconv_7_photo", "upresnet10"};
    const QStringList caffe3d{"upconv_7_photo", "photo"};
    const QStringList &caffeModels = ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex() == 0 ? caffe2d : caffe3d;
    const int caffeModelIndex = ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex() == 0
        ? ui->comboBox_Model_2D_Waifu2xCaffe->currentIndex() : ui->comboBox_Model_3D_Waifu2xCaffe->currentIndex();
    const QStringList caffeModes{"cpu", "gpu", "cudnn"};
    const int caffeModeIndex = ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex();
    if (caffe && (caffeModelIndex < 0 || caffeModelIndex >= caffeModels.size()
        || caffeModeIndex < 0 || caffeModeIndex >= caffeModes.size())) {
        Image_ProcessingFailed(rowNum, tr("Invalid Caffe model or processor."));
        return 0;
    }
    const QJsonValue customSize = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width").toInt(), resolution.record.value("height").toInt()})
        : QJsonValue(QJsonValue::Null);
    const QJsonValue customLabel = resolution.status == ResolutionLookup::Status::Found
        ? QJsonValue(QJsonArray{resolution.record.value("width"), resolution.record.value("height")})
        : QJsonValue(QJsonValue::Null);
    const bool multiGpu = !cuda && !caffe && ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked();
    const QString gpu = ui->comboBox_GPUID_srmd->currentText();
    const QString format = ui->comboBox_ImageSaveFormat->currentText();
    QJsonValue sourceAlpha(QJsonValue::Null);
    if ((format == "jpg" || format == "tga") && ui->checkBox_AutoDetectAlphaChannel->isChecked()) {
        const QImage image(SourceFile_fullPath_Original);
        if (!image.isNull()) sourceAlpha = image.hasAlphaChannel();
    }
    const QString requestId = QStringLiteral("srmd-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject request{
        {"type", "srmd_image"}, {"id", requestId},
        {"engine", engine},
        {"caffe_model", caffe ? caffeModels.value(caffeModelIndex) : QString()},
        {"caffe_process", caffe ? caffeModes.value(caffeModeIndex) : QString()},
        {"caffe_gpu", ui->spinBox_GPUID_Waifu2xCaffe->value()},
        {"caffe_batch", ui->spinBox_BatchSize_Waifu2xCaffe->value()},
        {"caffe_crop", ui->spinBox_SplitSize_Waifu2xCaffe->value()},
        {"caffe_devices", caffeSettings.value("devices").toArray()},
        {"original", SourceFile_fullPath_Original},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", ui->doubleSpinBox_ScaleRatio_image->value()}, {"custom", customSize},
        {"denoise", DenoiseLevel}, {"tta", caffe ? ui->checkBox_TTA_Waifu2xCaffe->isChecked()
            : (!cuda && ui->checkBox_TTA_srmd->isChecked())},
        {"multi_gpu", multiGpu},
        {"gpu", cuda || caffe || gpu.isEmpty() || gpu == QStringLiteral("auto") ? QJsonValue(QJsonValue::Null) : QJsonValue(gpu)},
        {"tile", cuda || caffe ? 0 : ui->spinBox_TileSize_srmd->value()}, {"timeout_ms", 120000},
        {"retry_count", ui->spinBox_retry->value() + ForceRetryCount - 1},
        {"aspect", Image_AspectMode()}, {"format", format}, {"quality", ui->spinBox_ImageQualityLevel->value()},
        {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel},
        {"scale_text", QString("%1").arg(ui->doubleSpinBox_ScaleRatio_image->value())},
        {"custom_label", customLabel},
        {"source_has_alpha", sourceAlpha}
    };
    const QJsonObject response = backendClient->runWaifuImageBlocking(request, 2147483647,
        [this, multiGpu, allocations = QMap<qint64, QMap<QString, QString>>()](const QString &jobId) mutable {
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
            if (!allocations.contains(key)) allocations.insert(key, SrmdNcnnVulkan_MultiGPU());
            const auto selected = allocations.value(key);
            backendClient->runRequestBlocking({
                {"type", "srmd_gpu_supply"}, {"id", "srmd-gpu-supply"}, {"target_id", jobId},
                {"stage", stage}, {"generation", generation}, {"gpu", selected.value("ID")},
                {"tile", selected.value("TileSize")}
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
/*
预读取SRMD引擎设定
*/
QString MainWindow::SrmdNcnnVulkan_PreLoad_Settings()
{
    QString SrmdNcnnVulkan_Settings_str = " ";
    //TTA
    if(ui->checkBox_TTA_srmd->isChecked())
    {
        SrmdNcnnVulkan_Settings_str.append("-x ");
    }
    if(ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked()==false)
    {
        //==========单显卡==========
        //GPU ID
        if(ui->comboBox_GPUID_srmd->currentText()!="auto")
        {
            SrmdNcnnVulkan_Settings_str.append("-g "+ui->comboBox_GPUID_srmd->currentText()+" ");
        }
        //Tile Size
        SrmdNcnnVulkan_Settings_str.append("-t "+QString::number(ui->spinBox_TileSize_srmd->value(),10)+" ");
    }
    //Model
    QString SrmdNcnnVulkan_folder_path = resolveEngineDirectory(Current_Path, "srmd-ncnn-vulkan");
    QString model_path = SrmdNcnnVulkan_folder_path+"/models-srmd";
    SrmdNcnnVulkan_Settings_str.append("-m \""+model_path+"\" ");
    SrmdNcnnVulkan_Settings_str.append("-j 1:1:1 ");
    //=======================================
    return SrmdNcnnVulkan_Settings_str;
}

/*
SrmdNCNNVulkan_MultiGPU
显卡切换
*/
QMap<QString,QString> MainWindow::SrmdNcnnVulkan_MultiGPU()
{
    MultiGPU_QMutex_SrmdNcnnVulkan.lock();
    //====
    int MAX_GPU_ID_SrmdNcnnVulkan = GPUIDs_List_MultiGPU_SrmdNcnnVulkan.size()-1;
    if(GPU_ID_SrmdNcnnVulkan_MultiGPU>MAX_GPU_ID_SrmdNcnnVulkan)
    {
        GPU_ID_SrmdNcnnVulkan_MultiGPU=0;
    }
    //======
    QMap<QString,QString> GPUInfo;
    do
    {
        GPUInfo = GPUIDs_List_MultiGPU_SrmdNcnnVulkan.at(GPU_ID_SrmdNcnnVulkan_MultiGPU);
        if(GPUInfo["isEnabled"] != "true")
        {
            GPU_ID_SrmdNcnnVulkan_MultiGPU++;
            if(GPU_ID_SrmdNcnnVulkan_MultiGPU>MAX_GPU_ID_SrmdNcnnVulkan)
            {
                GPU_ID_SrmdNcnnVulkan_MultiGPU=0;
            }
        }
        else
        {
            break;
        }
    }
    while(true);
    //======
    GPU_ID_SrmdNcnnVulkan_MultiGPU++;
    if(GPU_ID_SrmdNcnnVulkan_MultiGPU>MAX_GPU_ID_SrmdNcnnVulkan)
    {
        GPU_ID_SrmdNcnnVulkan_MultiGPU=0;
    }
    //======
    MultiGPU_QMutex_SrmdNcnnVulkan.unlock();
    return GPUInfo;
}

void MainWindow::AddGPU_MultiGPU_SrmdNcnnVulkan(QString GPUID)
{
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = "true";
    GPUInfo["TileSize"] = "100";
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
    if(ui->checkBox_MultiGPU_SrmdNCNNVulkan->isChecked())
    {
        if(GPUIDs_List_MultiGPU_SrmdNcnnVulkan.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please detect available GPU ID before enable Multi-GPU."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_SrmdNCNNVulkan->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_SrmdNcnnVulkan.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available GPUs."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_SrmdNCNNVulkan->setChecked(0);
            return;
        }
    }
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_SrmdNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex());
    if(ui->checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan->isChecked())
    {
        GPUInfo["isEnabled"] = "true";
    }
    else
    {
        GPUInfo["isEnabled"] = "false";
    }
    GPUIDs_List_MultiGPU_SrmdNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_SrmdNcnnVulkan.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_SrmdNcnnVulkan.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_SrmdNcnnVulkan.at(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_SrmdNcnnVulkan.replace(ui->comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan->currentIndex(),GPUInfo);
        ui->checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan->setChecked(1);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 GPUs need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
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
