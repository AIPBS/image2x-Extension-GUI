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
#include <QTemporaryDir>
#include <QJsonArray>
#include <QSignalBlocker>
#include <QUuid>
#include "ui_mainwindow.h"

int MainWindow::Waifu2x_Converter_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    const QString original = Table_model_image->item(rowNum, 2)->text();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Processing");
    if (!QFile::exists(original)) {
        Image_ProcessingFailed(rowNum, tr("File does not exist."));
        return 0;
    }
    QTemporaryDir staging(QFileInfo(original).absolutePath() + QStringLiteral("/.image2x-XXXXXX"));
    if (!staging.isValid()) {
        Image_ProcessingFailed(rowNum, tr("Unable to create image staging directory."));
        return 0;
    }
    const auto resolution = CustRes_lookup(original);
    if (resolution.status == ResolutionLookup::Status::Error) {
        Image_ProcessingFailed(rowNum, tr("Unable to inspect custom resolution: ") + resolution.error);
        return 0;
    }
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const int width = custom ? resolution.record["width"].toInt() : 0;
    const int height = custom ? resolution.record["height"].toInt() : 0;
    QString processor = ui->comboBox_TargetProcessor_converter->currentText();
    int blockSize = ui->spinBox_BlockSize_converter->value();
    if (ui->checkBox_MultiGPU_Waifu2xConverter->isChecked()) {
        MultiGPU_QMutex_Waifu2xConverter.lock();
        bool enabled = false;
        for (const auto &device : GPUIDs_List_MultiGPU_Waifu2xConverter)
            enabled = enabled || device.value("isEnabled") == "true";
        MultiGPU_QMutex_Waifu2xConverter.unlock();
        if (!enabled) {
            Image_ProcessingFailed(rowNum, tr("No Converter processor is enabled."));
            return 0;
        }
        const auto device = Waifu2xConverter_MultiGPU();
        processor = device.value("ID");
        bool validBlock = false;
        blockSize = device.value("TileSize").toInt(&validBlock);
        if (!validBlock || blockSize < 0) {
            Image_ProcessingFailed(rowNum, tr("Invalid Converter block size."));
            return 0;
        }
    }
    QJsonValue processorValue(QJsonValue::Null);
    if (processor != QStringLiteral("auto")) {
        bool valid = false;
        const uint id = processor.toUInt(&valid);
        if (!valid) {
            Image_ProcessingFailed(rowNum, tr("Invalid Converter processor."));
            return 0;
        }
        processorValue = double(id);
    }
    const QJsonObject settings{
        {"processor", processorValue}, {"block_size", blockSize},
        {"disable_gpu", ui->checkBox_DisableGPU_converter->isChecked()},
        {"force_opencl", ui->checkBox_ForceOpenCL_converter->isChecked()},
        {"tta", ui->checkBox_TTA_converter->isChecked()}};
    const double scale = ui->doubleSpinBox_ScaleRatio_image->value();
    const QString requestId = QStringLiteral("converter-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = backendClient->runAnime4kStillBlocking({
        {"type", "anime4k_still"}, {"id", requestId}, {"original", original}, {"directory", staging.path()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", scale}, {"custom", custom ? QJsonValue(QJsonArray{width, height}) : QJsonValue(QJsonValue::Null)},
        {"denoise", ui->spinBox_DenoiseLevel_image->value()}, {"settings", settings},
        {"allocate_gpu", false}, {"timeout_ms", 120000},
        {"configured_retry_count", ui->spinBox_retry->value()}, {"force_retry_count", ForceRetryCount},
        {"aspect", Image_AspectMode()}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()}, {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel}},
        2147483647, {});
    const QJsonObject result = response.value("data").toObject();
    if (response.value("id").toString() != requestId || !result.value("cleanup_confirmed").toBool()) {
        staging.setAutoRemove(false);
        qWarning().noquote() << "[image2x] unconfirmed image job; staging retained:" << staging.path();
    }
    const bool completed = response.value("id").toString() == requestId
        && response.value("ok").toBool()
        && response.value("event").toString() == QStringLiteral("anime4k_still_result")
        && result.value("succeeded").toBool();
    if ((waifu2x_STOP || QProcess_stop) && !completed) {
        emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Interrupted");
        mutex_ThreadNumRunning.lock();
        ThreadNumRunning--;
        mutex_ThreadNumRunning.unlock();
        return 0;
    }
    if (!completed) {
        QString diagnostic = result.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = result.value("message").toString();
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture.") + " " + diagnostic);
        return 0;
    }
    if (result.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
    FinishStillImageOutcome(rowNum, original, result.value("output_path").toString());
    return 0;
}
/*
==========================================================================================================
                        WAIFU2X CONVERTER 检测GPU ID
==========================================================================================================
*/

void MainWindow::on_pushButton_DumpProcessorList_converter_clicked()
{
    //=====
    ui->pushButton_DumpProcessorList_converter->setText(tr("Loading, please wait..."));
    //=====
    pushButton_Start_setEnabled_self(0);
    ui->pushButton_DetectGPU->setEnabled(0);
    ui->pushButton_DetectGPUID_srmd->setEnabled(0);
    ui->pushButton_DumpProcessorList_converter->setEnabled(0);
    ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(0);
    QtConcurrent::run(this, &MainWindow::Waifu2x_DumpProcessorList_converter);
}

int MainWindow::Waifu2x_DumpProcessorList_converter()
{
    emit Send_TextBrowser_NewMessage(tr("Detecting available Processor, please wait."));
    const QString id = QStringLiteral("converter-processors-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = backendClient->runRequestBlocking({
        {"type", "detect_engine_gpus"}, {"id", id}, {"engine", "waifu2x-converter"}}, 3600000);
    const QJsonObject data = response.value("data").toObject();
    Available_ProcessorList_converter.clear();
    if (response.value("id").toString() == id && response.value("ok").toBool()
        && response.value("event").toString() == QStringLiteral("engine_gpus")
        && data.value("ids").isArray()) {
        const QJsonArray ids = data.value("ids").toArray();
        for (const QJsonValue &value : ids)
            if (value.isDouble()) Available_ProcessorList_converter.append(QString::number(value.toInt()));
        emit Send_TextBrowser_NewMessage(tr("\nWaifu2x-converter processor list:\n") + data.value("listing").toString().trimmed());
        emit Send_TextBrowser_NewMessage(tr("Detection is complete!"));
    } else {
        emit Send_TextBrowser_NewMessage(tr("Unable to detect Converter processors: ") + data.value("message").toString());
    }
    emit Send_Waifu2x_DumpProcessorList_converter_finished();
    return 0;
}
int MainWindow::Waifu2x_DumpProcessorList_converter_finished()
{
    pushButton_Start_setEnabled_self(1);
    ui->pushButton_DetectGPU->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_DetectGPUID_srmd->setEnabled(1);
    ui->pushButton_DumpProcessorList_converter->setEnabled(1);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(1);
    ui->pushButton_DetectGPU_RealsrNCNNVulkan->setEnabled(1);
    const QString selected = ui->comboBox_TargetProcessor_converter->currentText();
    const QString selectedDevice = ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentText();
    const QSignalBlocker targetSignals(ui->comboBox_TargetProcessor_converter);
    const QSignalBlocker deviceSignals(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter);
    if (ui->comboBox_TargetProcessor_converter->findText("auto") < 0)
        ui->comboBox_TargetProcessor_converter->addItem("auto");
    for (const QString &id : Available_ProcessorList_converter) {
        if (ui->comboBox_TargetProcessor_converter->findText(id) < 0)
            ui->comboBox_TargetProcessor_converter->addItem(id);
        bool exists = false;
        for (const auto &device : GPUIDs_List_MultiGPU_Waifu2xConverter)
            exists = exists || device.value("ID") == id;
        if (!exists) {
            const bool preserveExisting = !GPUIDs_List_MultiGPU_Waifu2xConverter.isEmpty();
            AddGPU_MultiGPU_Waifu2xConverter(id);
            if (preserveExisting) GPUIDs_List_MultiGPU_Waifu2xConverter.last()["isEnabled"] = "false";
        }
    }
    const int targetIndex = ui->comboBox_TargetProcessor_converter->findText(selected);
    if (targetIndex >= 0) ui->comboBox_TargetProcessor_converter->setCurrentIndex(targetIndex);
    const int deviceIndex = ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->findText(selectedDevice);
    if (deviceIndex >= 0) ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->setCurrentIndex(deviceIndex);
    //=====
    ui->pushButton_DumpProcessorList_converter->setText(tr("Dump processor list"));
    //=====
    return 0;
}

/*
预读取引擎设定
*/
QString MainWindow::Waifu2xConverter_PreLoad_Settings()
{
    QString Waifu2xConverter_Settings_str = " ";
    //=====
    if(ui->checkBox_MultiGPU_Waifu2xConverter->isChecked()==false)
    {
        //==========单显卡==========
        //Processor ID
        if(ui->comboBox_TargetProcessor_converter->currentText()!="auto")
        {
            Waifu2xConverter_Settings_str.append("-p "+ui->comboBox_TargetProcessor_converter->currentText()+" ");
        }
        //block-size
        Waifu2xConverter_Settings_str.append("--block-size "+QString::number(ui->spinBox_BlockSize_converter->value(), 10)+" ");
    }
    //model_path
    QString model_path = Current_Path + "/waifu2x-converter/models_rgb";
    Waifu2xConverter_Settings_str.append("--model-dir \""+model_path+"\" ");
    //Disable GPU
    if(ui->checkBox_DisableGPU_converter->isChecked())Waifu2xConverter_Settings_str.append("--disable-gpu ");
    //Force OpenCL
    if(ui->checkBox_ForceOpenCL_converter->isChecked())Waifu2xConverter_Settings_str.append("--force-OpenCL ");
    //TTA
    if(ui->checkBox_TTA_converter->isChecked())
    {
        Waifu2xConverter_Settings_str.append("-t 1 ");
    }
    else
    {
        Waifu2xConverter_Settings_str.append("-t 0 ");
    }
    //=======================================
    return Waifu2xConverter_Settings_str;
}

/*
Waifu2x-Converter
读取设定
*/
QString MainWindow::Waifu2xConverter_ReadSettings()
{
    QString Waifu2xConverter_Settings_str = "";
    //=====
    Waifu2xConverter_Settings_str.append(Waifu2xConverter_PreLoad_Settings_Str);
    if(ui->checkBox_MultiGPU_Waifu2xConverter->isChecked())
    {
        //==========多显卡==========
        QMap<QString,QString> GPUInfo = Waifu2xConverter_MultiGPU();
        //GPU ID
        Waifu2xConverter_Settings_str.append("-p "+GPUInfo["ID"]+" ");
        //Tile Size
        Waifu2xConverter_Settings_str.append("--block-size "+GPUInfo["TileSize"]+" ");
    }
    //=======================================
    return Waifu2xConverter_Settings_str;
}

QMap<QString,QString> MainWindow::Waifu2xConverter_MultiGPU()
{
    MultiGPU_QMutex_Waifu2xConverter.lock();
    //====
    int MAX_GPU_ID_Waifu2xConverter = GPUIDs_List_MultiGPU_Waifu2xConverter.size()-1;
    if(GPU_ID_Waifu2xConverter_MultiGPU>MAX_GPU_ID_Waifu2xConverter)
    {
        GPU_ID_Waifu2xConverter_MultiGPU=0;
    }
    //======
    QMap<QString,QString> GPUInfo;
    do
    {
        GPUInfo = GPUIDs_List_MultiGPU_Waifu2xConverter.at(GPU_ID_Waifu2xConverter_MultiGPU);
        if(GPUInfo["isEnabled"] != "true")
        {
            GPU_ID_Waifu2xConverter_MultiGPU++;
            if(GPU_ID_Waifu2xConverter_MultiGPU>MAX_GPU_ID_Waifu2xConverter)
            {
                GPU_ID_Waifu2xConverter_MultiGPU=0;
            }
        }
        else
        {
            break;
        }
    }
    while(true);
    //======
    GPU_ID_Waifu2xConverter_MultiGPU++;
    if(GPU_ID_Waifu2xConverter_MultiGPU>MAX_GPU_ID_Waifu2xConverter)
    {
        GPU_ID_Waifu2xConverter_MultiGPU=0;
    }
    //======
    MultiGPU_QMutex_Waifu2xConverter.unlock();
    return GPUInfo;
}

void MainWindow::AddGPU_MultiGPU_Waifu2xConverter(QString GPUID)
{
    QMap<QString,QString> GPUInfo;
    GPUInfo["ID"] = GPUID;
    GPUInfo["isEnabled"] = "true";
    GPUInfo["TileSize"] = "300";
    GPUIDs_List_MultiGPU_Waifu2xConverter.append(GPUInfo);
    ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->addItem(GPUID);
    ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->setCurrentIndex(0);
}

void MainWindow::on_checkBox_MultiGPU_Waifu2xConverter_stateChanged(int)
{
    if(ui->checkBox_MultiGPU_Waifu2xConverter->isChecked())
    {
        ui->comboBox_TargetProcessor_converter->setEnabled(0);
        ui->frame_BlockSize_W2xConverter->setEnabled(0);
        ui->groupBox_GPUSettings_MultiGPU_Waifu2xConverter->setEnabled(1);
    }
    else
    {
        ui->comboBox_TargetProcessor_converter->setEnabled(1);
        ui->frame_BlockSize_W2xConverter->setEnabled(1);
        ui->groupBox_GPUSettings_MultiGPU_Waifu2xConverter->setEnabled(0);
    }
}

void MainWindow::on_checkBox_MultiGPU_Waifu2xConverter_clicked()
{
    if(ui->checkBox_MultiGPU_Waifu2xConverter->isChecked())
    {
        if(GPUIDs_List_MultiGPU_Waifu2xConverter.size()==0)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Notification"));
            MSG->setText(tr("Please dump processor list before enable Multi-Processor."));
            MSG->setIcon(QMessageBox::Information);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_Waifu2xConverter->setChecked(0);
            return;
        }
        if(GPUIDs_List_MultiGPU_Waifu2xConverter.size()<2)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Error"));
            MSG->setText(tr("Insufficient number of available Processors."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
            ui->checkBox_MultiGPU_Waifu2xConverter->setChecked(0);
            return;
        }
    }
}

void MainWindow::on_comboBox_GPUIDs_MultiGPU_Waifu2xConverter_currentIndexChanged(int)
{
    if(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->count()==0)
    {
        return;
    }
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xConverter.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentIndex());
    ui->checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xConverter->setChecked(GPUInfo["isEnabled"] == "true");
    ui->spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xConverter->setValue(GPUInfo["TileSize"].toInt());
}

void MainWindow::on_checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xConverter_clicked()
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xConverter.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentIndex());
    if(ui->checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xConverter->isChecked())
    {
        GPUInfo["isEnabled"] = "true";
    }
    else
    {
        GPUInfo["isEnabled"] = "false";
    }
    GPUIDs_List_MultiGPU_Waifu2xConverter.replace(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentIndex(),GPUInfo);
    int enabledGPUs = 0;
    for (int i=0; i<GPUIDs_List_MultiGPU_Waifu2xConverter.size(); i++)
    {
        QMap<QString,QString> GPUInfo_tmp = GPUIDs_List_MultiGPU_Waifu2xConverter.at(i);
        if(GPUInfo_tmp["isEnabled"] == "true")
        {
            enabledGPUs++;
        }
    }
    if(enabledGPUs<2)
    {
        QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xConverter.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentIndex());
        GPUInfo["isEnabled"] = "true";
        GPUIDs_List_MultiGPU_Waifu2xConverter.replace(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentIndex(),GPUInfo);
        ui->checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xConverter->setChecked(1);
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("At least 2 Processors need to be enabled !!"));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
}

void MainWindow::on_spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xConverter_valueChanged(int)
{
    QMap<QString,QString> GPUInfo=GPUIDs_List_MultiGPU_Waifu2xConverter.at(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentIndex());
    GPUInfo["TileSize"] = QString::number(ui->spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xConverter->value(),10);
    GPUIDs_List_MultiGPU_Waifu2xConverter.replace(ui->comboBox_GPUIDs_MultiGPU_Waifu2xConverter->currentIndex(),GPUInfo);
}

void MainWindow::on_pushButton_ShowMultiGPUSettings_Waifu2xConverter_clicked()
{
    int Max_GPU_ID = GPUIDs_List_MultiGPU_Waifu2xConverter.size();
    GPUIDs_List_MultiGPU_Waifu2xConverter.size();
    QString MultiGPUSettings_str="";
    for(int GPU_ID=0; GPU_ID<Max_GPU_ID; GPU_ID++)
    {
        QMap<QString,QString> GPUInfo = GPUIDs_List_MultiGPU_Waifu2xConverter.at(GPU_ID);
        if(GPUInfo["isEnabled"] != "true")
        {
            continue;
        }
        else
        {
            MultiGPUSettings_str.append(tr("Processor ID:")+"["+GPUInfo["ID"]+"] | "+tr("Block size:")+"["+GPUInfo["TileSize"]+"]\n\n");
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
W2xConverter 块大小调整按钮
*/
void MainWindow::on_pushButton_BlockSize_Add_W2xConverter_clicked()
{
    ui->spinBox_BlockSize_converter->setValue(AddTileSize_NCNNVulkan_Converter(ui->spinBox_BlockSize_converter->value()));
}

void MainWindow::on_pushButton_BlockSize_Minus_W2xConverter_clicked()
{
    ui->spinBox_BlockSize_converter->setValue(MinusTileSize_NCNNVulkan_Converter(ui->spinBox_BlockSize_converter->value()));
}
