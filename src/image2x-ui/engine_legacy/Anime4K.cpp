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
#include <QUuid>
#include <limits>
#include "ui_mainwindow.h"
/*
处理图片
*/
int MainWindow::Anime4k_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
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
    const double requestedScale = ui->doubleSpinBox_ScaleRatio_image->value();
    const bool custom = resolution.status == ResolutionLookup::Status::Found;
    const int width = custom ? resolution.record["width"].toInt() : 0;
    const int height = custom ? resolution.record["height"].toInt() : 0;
    const int denoise = ui->spinBox_DenoiseLevel_image->value();
    const QJsonArray pre{
        ui->checkBox_MedianBlur_Pre_Anime4k->isChecked(),
        ui->checkBox_MeanBlur_Pre_Anime4k->isChecked(), ui->checkBox_CASSharping_Pre_Anime4k->isChecked(),
        ui->checkBox_GaussianBlurWeak_Pre_Anime4k->isChecked(), ui->checkBox_GaussianBlur_Pre_Anime4k->isChecked(),
        ui->checkBox_BilateralFilter_Pre_Anime4k->isChecked(), ui->checkBox_BilateralFilterFaster_Pre_Anime4k->isChecked()};
    const QJsonArray post{
        ui->checkBox_MedianBlur_Post_Anime4k->isChecked(),
        ui->checkBox_MeanBlur_Post_Anime4k->isChecked(), ui->checkBox_CASSharping_Post_Anime4k->isChecked(),
        ui->checkBox_GaussianBlurWeak_Post_Anime4k->isChecked(), ui->checkBox_GaussianBlur_Post_Anime4k->isChecked(),
        ui->checkBox_BilateralFilter_Post_Anime4k->isChecked(), ui->checkBox_BilateralFilterFaster_Post_Anime4k->isChecked()};
    const bool gpuMode = ui->checkBox_GPUMode_Anime4K->isChecked();
    const bool allocateGpu = gpuMode && ui->checkBox_SpecifyGPU_Anime4k->isChecked();
    const QJsonObject settings{
        {"fast_mode", ui->checkBox_FastMode_Anime4K->isChecked()}, {"gpu_mode", gpuMode},
        {"gpgpu_model", ui->comboBox_GPGPUModel_A4k->currentText()},
        {"opencl_parallel_io", ui->checkBox_OpenCLParallelIO_A4k->isChecked()},
        {"opencl_command_queues", ui->spinBox_OpenCLCommandQueues_A4k->value()},
        {"acnet", ui->checkBox_ACNet_Anime4K->isChecked()}, {"hdn_mode", ui->checkBox_HDNMode_Anime4k->isChecked()},
        {"preserve_alpha", false}, {"passes", ui->spinBox_Passes_Anime4K->value()},
        {"push_color_count", ui->spinBox_PushColorCount_Anime4K->value()},
        {"push_color_strength", ui->doubleSpinBox_PushColorStrength_Anime4K->value()},
        {"push_gradient_strength", ui->doubleSpinBox_PushGradientStrength_Anime4K->value()},
        {"pre_processing_filters", QJsonValue(QJsonValue::Null)},
        {"post_processing_filters", QJsonValue(QJsonValue::Null)},
        {"gpu", QJsonValue(QJsonValue::Null)}};
    const int retries = int(qBound<qint64>(0, qint64(ui->spinBox_retry->value()) + ForceRetryCount - 1,
                                          std::numeric_limits<int>::max()));
    const QString requestId = QStringLiteral("anime4k-image-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = backendClient->runAnime4kStillBlocking({
        {"type", "anime4k_still"}, {"id", requestId}, {"original", original}, {"directory", staging.path()},
        {"preprocess", ui->checkBox_PreProcessImage->isChecked()},
        {"alpha", ReProcess_MissingAlphaChannel || ui->checkBox_AlwaysPreProcessAlphaPNG->isChecked()},
        {"scale", requestedScale}, {"custom", custom ? QJsonValue(QJsonArray{width, height}) : QJsonValue(QJsonValue::Null)},
        {"denoise", denoise}, {"settings", settings}, {"allocate_gpu", allocateGpu}, {"timeout_ms", 120000}, {"retry_count", retries},
        {"aspect", Image_AspectMode()}, {"format", ui->comboBox_ImageSaveFormat->currentText()},
        {"quality", ui->spinBox_ImageQualityLevel->value()}, {"auto_alpha", ui->checkBox_AutoDetectAlphaChannel->isChecked()},
        {"check_alpha", !ReProcess_MissingAlphaChannel}, {"scale_text", QString("%1").arg(requestedScale)},
        {"pre_filter_enabled", ui->checkBox_EnablePreProcessing_Anime4k->isChecked()}, {"pre_filter_flags", pre},
        {"post_filter_enabled", ui->checkBox_EnablePostProcessing_Anime4k->isChecked()}, {"post_filter_flags", post}}, 2147483647,
        [this, allocateGpu, allocations = QMap<qint64, QJsonArray>(),
         selectedPasses = QList<QJsonArray>(), activeCycle = quint64(0), pass = 0]
        (const QString &jobId, quint64 cycle) mutable {
            if (!allocateGpu) return;
            if (activeCycle != cycle) { activeCycle = cycle; pass = 0; }
            const QString pollId = QStringLiteral("anime4k-poll-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            const QJsonObject poll = backendClient->runRequestBlocking({
                {"type", "waifu_gpu_poll"}, {"id", pollId}, {"job_id", jobId}}, 1000);
            if (poll.value("id").toString() != pollId || !poll.value("ok").toBool()
                || poll.value("event").toString() != QStringLiteral("waifu_gpu_poll")) return;
            const QJsonObject data = poll.value("data").toObject();
            if (!data.value("count").isDouble() || data.value("count").toDouble() != 1) return;
            const QJsonValue generation = data.value("generation");
            const double number = generation.toDouble(-1);
            if (!generation.isDouble() || number < 0 || number > 9007199254740991.0) return;
            const qint64 key = qint64(number);
            if (double(key) != number) return;
            if (!allocations.contains(key)) {
                if (pass < selectedPasses.size()) {
                    allocations.insert(key, selectedPasses.at(pass));
                } else {
                    const QStringList selected = QProcess::splitCommand(Anime4k_GetGPUInfo());
                    bool validPlatform = false, validDevice = false;
                    if (selected.size() != 4) { backendClient->cancelFramesBlocking(jobId); return; }
                    const uint platform = selected.at(1).toUInt(&validPlatform);
                    const uint device = selected.at(3).toUInt(&validDevice);
                    if (!validPlatform || !validDevice) { backendClient->cancelFramesBlocking(jobId); return; }
                    const QJsonArray selection{QJsonObject{
                        {"gpu", QString::number(platform)}, {"tile", double(device)}}};
                    selectedPasses.append(selection);
                    allocations.insert(key, selection);
                }
                ++pass;
            }
            backendClient->runRequestBlocking({
                {"type", "waifu_gpu_reply"}, {"id", QStringLiteral("anime4k-gpu-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))},
                {"job_id", jobId}, {"generation", number}, {"devices", allocations.value(key)}}, 1000);
        });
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
    if (response.value("id").toString() != requestId || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("anime4k_still_result")
        || !result.value("succeeded").toBool()) {
        QString diagnostic = result.value("diagnostic").toString();
        if (diagnostic.isEmpty()) diagnostic = result.value("message").toString();
        Image_ProcessingFailed(rowNum, tr("Unable to scale the picture.") + " " + diagnostic);
        return 0;
    }
    if (result.value("alpha_reprocessed").toBool())
        emit Send_TextBrowser_NewMessage(tr("Since the Alpha channel in the resulting image is lost, this image will be reprocessed to fix it:[") + original + "].");
    const QString finalPath = result.value("output_path").toString();
    FinishStillImageOutcome(rowNum, original, finalPath);
    return 0;
}
/*
预读取引擎配置
*/
QString MainWindow::Anime4k_PreLoad_Settings()
{
    QString Anime4k_Settings_str = " ";
    //快速模式
    if(ui->checkBox_FastMode_Anime4K->isChecked())
    {
        Anime4k_Settings_str.append("-f ");
    }
    //GPU加速
    if(ui->checkBox_GPUMode_Anime4K->isChecked())
    {
        Anime4k_Settings_str.append("-q ");
        //加载GPGPU模式
        QString GPGPU_Model = ui->comboBox_GPGPUModel_A4k->currentText().toLower().trimmed();
        Anime4k_Settings_str.append("-M "+GPGPU_Model+" ");
        //加载OpenCL选项
        if(GPGPU_Model=="opencl")
        {
            if(ui->checkBox_OpenCLParallelIO_A4k->isChecked())Anime4k_Settings_str.append("-P ");
            Anime4k_Settings_str.append("-Q "+QString::number(ui->spinBox_OpenCLCommandQueues_A4k->value(),10)+" ");
        }
    }
    //ACNet
    if(ui->checkBox_ACNet_Anime4K->isChecked())
    {
        Anime4k_Settings_str.append("-w ");//启用acnet
        if(ui->checkBox_HDNMode_Anime4k->isChecked())
        {
            Anime4k_Settings_str.append("-H ");//启用HDN
        }
        return Anime4k_Settings_str;
    }
    //============= 非ACNET选项 ===========
    //Passes
    Anime4k_Settings_str.append("-p "+QString::number(ui->spinBox_Passes_Anime4K->value(),10)+" ");
    //Push color count
    Anime4k_Settings_str.append("-n "+QString::number(ui->spinBox_PushColorCount_Anime4K->value(),10)+" ");
    //Push color strength
    Anime4k_Settings_str.append("-c "+QString::number(ui->doubleSpinBox_PushColorStrength_Anime4K->value(),'f',2)+" ");
    //Push gradient strength
    Anime4k_Settings_str.append("-g "+QString::number(ui->doubleSpinBox_PushGradientStrength_Anime4K->value(),'f',2)+" ");
    //Pre-processing
    if(ui->checkBox_EnablePreProcessing_Anime4k->isChecked())
    {
        Anime4k_Settings_str.append("-b ");
        uint8_t PreProcessingFilters = 0;
        //读取滤镜选择情况
        if (ui->checkBox_MedianBlur_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=1;
        }
        if (ui->checkBox_MeanBlur_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=2;
        }
        if (ui->checkBox_CASSharping_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=4;
        }
        if (ui->checkBox_GaussianBlurWeak_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=8;
        }
        if (ui->checkBox_GaussianBlur_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=16;
        }
        if (ui->checkBox_BilateralFilter_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=32;
        }
        if (ui->checkBox_BilateralFilterFaster_Pre_Anime4k->isChecked())
        {
            PreProcessingFilters|=64;
        }
        //生成添加滤镜指令
        if(PreProcessingFilters!=0)
        {
            Anime4k_Settings_str.append("-r "+QString::number(PreProcessingFilters,10)+" ");
        }
        else
        {
            Anime4k_Settings_str.append("-r 4 ");
        }
    }
    //Post-processing
    if(ui->checkBox_EnablePostProcessing_Anime4k->isChecked())
    {
        Anime4k_Settings_str.append("-a ");
        uint8_t PostProcessingFilters = 0;
        //读取滤镜选择情况
        if (ui->checkBox_MedianBlur_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=1;
        }
        if (ui->checkBox_MeanBlur_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=2;
        }
        if (ui->checkBox_CASSharping_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=4;
        }
        if (ui->checkBox_GaussianBlurWeak_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=8;
        }
        if (ui->checkBox_GaussianBlur_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=16;
        }
        if (ui->checkBox_BilateralFilter_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=32;
        }
        if (ui->checkBox_BilateralFilterFaster_Post_Anime4k->isChecked())
        {
            PostProcessingFilters|=64;
        }
        //生成添加滤镜指令
        if(PostProcessingFilters!=0)
        {
            Anime4k_Settings_str.append("-e "+QString::number(PostProcessingFilters,10)+" ");
        }
        else
        {
            Anime4k_Settings_str.append("-e 4 ");
        }
    }
    return Anime4k_Settings_str;
}

QString MainWindow::Anime4k_GetGPUInfo()
{
    GetGPUInfo_QMutex_Anime4k.lock();
    //====
    QStringList GPU_List = ui->lineEdit_GPUs_Anime4k->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    //====
    int MAX_GPU_ID_Anime4k = GPU_List.size()-1;
    if(GPU_ID_Anime4k_GetGPUInfo>MAX_GPU_ID_Anime4k)
    {
        GPU_ID_Anime4k_GetGPUInfo=0;
    }
    //======
    QString GPUInfo="";
    QStringList PID_DID = GPU_List.at(GPU_ID_Anime4k_GetGPUInfo).split(",");
    PID_DID.removeAll("");
    if(PID_DID.size()==2)
    {
        GPUInfo = "-h "+PID_DID.at(0).trimmed()+" -d "+PID_DID.at(1).trimmed();
    }
    else
    {
        GPUInfo = "-h 0 -d 0";
    }
    //======
    GPU_ID_Anime4k_GetGPUInfo++;
    if(GPU_ID_Anime4k_GetGPUInfo>MAX_GPU_ID_Anime4k)
    {
        GPU_ID_Anime4k_GetGPUInfo=0;
    }
    //======
    GetGPUInfo_QMutex_Anime4k.unlock();
    return GPUInfo;
}
/*
列出可用的GPUs
*/
void MainWindow::on_pushButton_ListGPUs_Anime4k_clicked()
{
    QtConcurrent::run(this, &MainWindow::ListGPUs_Anime4k);
}

void MainWindow::ListGPUs_Anime4k()
{
    const QString id = QStringLiteral("anime4k-devices-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject response = backendClient->runRequestBlocking({
        {"type", "detect_engine_gpus"}, {"id", id}, {"engine", "anime4k"}}, 65000);
    const QJsonObject data = response.value("data").toObject();
    if (response.value("id").toString() != id || !response.value("ok").toBool()
        || response.value("event").toString() != QStringLiteral("engine_gpus")
        || !data.value("listing").isString()) {
        emit Send_TextBrowser_NewMessage(tr("Unable to list Anime4K devices: ") + data.value("message").toString());
        return;
    }
    emit Send_TextBrowser_NewMessage(tr("Anime4K device list:\n") + data.value("listing").toString().trimmed()
        + "\n" + data.value("diagnostic").toString().trimmed());
}

void MainWindow::on_lineEdit_GPUs_Anime4k_editingFinished()
{
    QString Format_str="0123456789:,";
    QString GPUs_str = ui->lineEdit_GPUs_Anime4k->text().trimmed().replace("：",":").replace("，",",").remove(" ").remove("　");
    for (int i=0; i<GPUs_str.length(); i++)
    {
        if(Format_str.contains(GPUs_str.at(i))==false)
        {
            GPUs_str.remove(GPUs_str.at(i));
        }
    }
    ui->lineEdit_GPUs_Anime4k->setText(GPUs_str);
}

void MainWindow::on_pushButton_VerifyGPUsConfig_Anime4k_clicked()
{
    on_lineEdit_GPUs_Anime4k_editingFinished();
    QStringList GPU_List = ui->lineEdit_GPUs_Anime4k->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    //======
    QString VerRes = "";
    //======
    for (int i=0; i<GPU_List.size(); i++)
    {
        QStringList PID_DID = GPU_List.at(i).split(",");
        PID_DID.removeAll("");
        if(PID_DID.size()==2)
        {
            VerRes.append("GPU ["+QString::number(i,10)+tr("]: Platform ID:[")+PID_DID.at(0).trimmed()+"]"+tr(" Device ID:[")+PID_DID.at(1).trimmed()+"]\n\n");
        }
        else
        {
            VerRes.append("Error:["+GPU_List.at(i)+"]\n\n");
        }
    }
    //=====
    if(VerRes=="")
    {
        VerRes=tr("Current configuration is wrong or empty.");
    }
    //======
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("GPUs List according to your configuration"));
    MSG->setText(VerRes);
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
    //======
    emit Send_TextBrowser_NewMessage(tr("\nAnime4k GPUs List(user configuration):\n")+VerRes.trimmed());
}
//阻断其他线程重置是否强制重试的标记
void MainWindow::isForceRetryClicked_SetTrue_Block_Anime4k()
{
    isForceRetryClicked_QMutex.lock();
    isForceRetryClicked=true;
    Delay_sec_sleep(5);
    isForceRetryClicked_QMutex.unlock();
    emit Send_SetEnable_pushButton_ForceRetry_self();
}

void MainWindow::DenoiseLevelSpinboxSetting_Anime4k()
{
    if(ui->checkBox_ACNet_Anime4K->isChecked()&&ui->checkBox_HDNMode_Anime4k->isChecked())
    {
        if(ui->comboBox_Engine_Image->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_image->setRange(1,3);
            ui->spinBox_DenoiseLevel_image->setValue(1);
            ui->spinBox_DenoiseLevel_image->setEnabled(1);
            ui->spinBox_DenoiseLevel_image->setToolTip(tr("Range:1~3"));
            ui->label_ImageDenoiseLevel->setToolTip(tr("Range:1~3"));
        }
        if(ui->comboBox_Engine_GIF->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_gif->setRange(1,3);
            ui->spinBox_DenoiseLevel_gif->setValue(1);
            ui->spinBox_DenoiseLevel_gif->setEnabled(1);
            ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Range:1~3"));
            ui->label_GIFDenoiseLevel->setToolTip(tr("Range:1~3"));
        }
        if(ui->comboBox_Engine_Video->currentIndex()==2)
        {
            ui->spinBox_DenoiseLevel_video->setRange(1,3);
            ui->spinBox_DenoiseLevel_video->setValue(1);
            ui->spinBox_DenoiseLevel_video->setEnabled(1);
            ui->spinBox_DenoiseLevel_video->setToolTip(tr("Range:1~3"));
            ui->label_VideoDenoiseLevel->setToolTip(tr("Range:1~3"));
        }
    }
    else
    {
        if(ui->comboBox_Engine_Image->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_image->setRange(-1,0);
            ui->spinBox_DenoiseLevel_image->setValue(-1);
            ui->spinBox_DenoiseLevel_image->setEnabled(0);
            ui->spinBox_DenoiseLevel_image->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
            ui->label_ImageDenoiseLevel->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
        }
        if(ui->comboBox_Engine_GIF->currentIndex()==3)
        {
            ui->spinBox_DenoiseLevel_gif->setRange(-1,0);
            ui->spinBox_DenoiseLevel_gif->setValue(-1);
            ui->spinBox_DenoiseLevel_gif->setEnabled(0);
            ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
            ui->label_GIFDenoiseLevel->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
        }
        if(ui->comboBox_Engine_Video->currentIndex()==2)
        {
            ui->spinBox_DenoiseLevel_video->setRange(-1,0);
            ui->spinBox_DenoiseLevel_video->setValue(-1);
            ui->spinBox_DenoiseLevel_video->setEnabled(0);
            ui->spinBox_DenoiseLevel_video->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
            ui->label_VideoDenoiseLevel->setToolTip(tr("Due to current settings, you can\'t adjust denoise level."));
        }
    }
}
