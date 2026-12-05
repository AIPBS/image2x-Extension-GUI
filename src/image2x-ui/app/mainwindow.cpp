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
#include "ui_mainwindow.h"
#include "gif_engine_settings.h"
#include "runtime_dependencies.h"

#include <cstdio>
#include <QDebug>
#include <QJsonArray>
#include <QJsonObject>
#include <QScrollArea>
#include <QSignalBlocker>

namespace
{
QString translationFilePath(const QString &applicationDirectory, const QString &fileName)
{
    const QStringList candidates{
        QDir(applicationDirectory).filePath(fileName),
        QDir(applicationDirectory).filePath(QStringLiteral("translations/") + fileName),
    };
    for (const QString &candidate : candidates)
    {
        if (QFileInfo(candidate).isFile())
        {
            return candidate;
        }
    }
    return QString();
}
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);
#ifdef PLATFORM_LINUX
    // Preserve existing video indices, including Anime4K at 2 and SRMD at 3.
    ui->comboBox_Engine_Video->addItem(QStringLiteral("realesrgan-ncnn-vulkan"));
    ui->comboBox_Engine_Video->addItem(QStringLiteral("realcugan-ncnn-vulkan"));
#endif
    QScrollArea *compatibilityResultsScrollArea = new QScrollArea(ui->tab_CompatibilityTest);
    compatibilityResultsScrollArea->setObjectName(
        QStringLiteral("compatibilityResultsScrollArea"));
    compatibilityResultsScrollArea->setWidgetResizable(true);
    compatibilityResultsScrollArea->setFrameShape(QFrame::NoFrame);
    compatibilityResultsScrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui->gridLayout_32->removeWidget(ui->groupBox_CompatibilityTestRes);
    compatibilityResultsScrollArea->setWidget(ui->groupBox_CompatibilityTestRes);
    ui->gridLayout_32->addWidget(compatibilityResultsScrollArea, 0, 0);
    ui->gridLayout_32->setRowStretch(0, 1);
    ui->gridLayout_32->setRowStretch(1, 0);
    ui->gridLayout_32->setRowStretch(2, 0);
    backendClient = new BackendClient(this);
    connect(backendClient, &BackendClient::backendStopped, this, [this] {
        if (finishActionPending) {
            finishStopRequested = true;
            finishActionPending = false;
            finishCleanupUnknown = true;
            emit Send_TextBrowser_NewMessage(tr("The finish-action backend stopped; guarded cleanup was requested."));
        }
        if (!isAlreadyClosed && Waifu2xMain.isRunning()) {
            if (!waifu2x_STOP) {
                emit Send_TextBrowser_NewMessage(tr("The backend stopped; the active queue was interrupted."));
                on_pushButton_Stop_clicked();
            }
            QTimer::singleShot(0, this, [this] {
                if (!isAlreadyClosed && !backendClient->restartForRecovery())
                    emit Send_TextBrowser_NewMessage(tr("Unable to restart the backend."));
            });
        }
    });
    connect(backendClient, &BackendClient::uiProgress, this, [this](const QJsonObject &data) {
        const QString action = data.value("action").toString();
        if (action == "reset" || action == "advance" || action == "complete" || action == "restore") {
            const int current = data.value("current").toInt();
            const int total = data.value("total").toInt();
            ui->progressBar->setValue(current);
            ui->label_progressBar_filenum->setText(QString::number(current) + "/" + QString::number(total));
        } else if (action == "estimate" && data.value("available").toBool()
                   && data.value("generation").toDouble() == double(backendClient->progressGeneration())) {
            const unsigned long eta = static_cast<unsigned long>(data.value("eta").toDouble());
            ui->label_TimeRemain->setText(tr("Time remaining:[") + Seconds2hms(eta) + "]");
            ui->label_ETA->setText("ETA:[" + QDateTime::currentDateTime().addSecs(eta).toString("hh:mm:ss") + "]");
        } else if (action == "background") {
            ui->spinBox_ThreadNum_image->setValue(data.value("image").toInt());
            ui->spinBox_ThreadNum_gif_internal->setValue(data.value("gif").toInt());
            ui->spinBox_ThreadNum_video_internal->setValue(data.value("video").toInt());
            ui->spinBox_NumOfThreads_VFI->setValue(data.value("interpolation").toInt());
        }
    });
    connect(backendClient, &BackendClient::currentProgress, this, [this](const QJsonObject &data) {
        if (!isStart_CurrentFile || currentFileGeneration != currentFileSelected.load()
            || data.value("generation").toDouble() != double(currentFileGeneration)
            || data.value("item").toDouble() != double(currentFileGeneration)
            || !data.value("active").toBool()) return;
        const int current = data.value("finished").toInt();
        const int total = data.value("total").toInt();
        ui->progressBar_CurrentFile->setRange(0, total);
        ui->progressBar_CurrentFile->setValue(current);
        ui->label_FrameProgress_CurrentFile->setText(QString::number(current) + "/" + QString::number(total));
        const unsigned long elapsed = static_cast<unsigned long>(data.value("elapsed").toDouble());
        if (elapsed) ui->label_TimeCost_CurrentFile->setText(tr("Time taken:[") + Seconds2hms(elapsed) + "]");
        if (data.value("available").toBool()) {
            const unsigned long eta = static_cast<unsigned long>(data.value("eta").toDouble());
            ui->label_TimeRemain_CurrentFile->setText(tr("Time remaining:[") + Seconds2hms(eta) + "]");
            ui->label_ETA_CurrentFile->setText("ETA:[" + QDateTime::currentDateTime().addSecs(eta).toString("hh:mm:ss") + "]");
        }
    });
    connect(backendClient, &BackendClient::currentProgressStorageFailure, this, [this](const QString &message) {
        emit Send_TextBrowser_NewMessage(message + tr(" Processing was stopped. Unrecorded progress for this item will be discarded."));
        if (Waifu2xMain.isRunning()) on_pushButton_Stop_clicked();
        else {
            CurrentFileProgress_ForceStop();
            backendClient->allowCurrentProgressRecovery();
        }
    }, Qt::QueuedConnection);
    connect(backendClient, &BackendClient::unavailable, this, [](const QString &message) {
        qWarning().noquote() << "[core]" << message;
    });
    connect(backendClient, &BackendClient::unavailable, this, [this](const QString &message) {
        if (message.startsWith(QStringLiteral("Progress "))
            || message.startsWith(QStringLiteral("Current-file progress failed"))
            || message.startsWith(QStringLiteral("Runtime discovery failed"))
            || message.startsWith(QStringLiteral("Unable to decide promotion")))
            emit Send_TextBrowser_NewMessage(message);
    });
    connect(backendClient, &BackendClient::ready, this, [this] {
        backendClient->requestRuntimeSnapshot(Current_Path);
        backendClient->listModels();
        backendClient->validateRuntime();
    });
    connect(backendClient, &BackendClient::runtimeSnapshotReadyChanged, this, [this] {
#ifdef PLATFORM_LINUX
        if (!backendClient->runtimeSnapshotReady())
        {
            refreshComponentDownloadButtons();
            return;
        }
        const RuntimeDependencies dependencies(Current_Path, backendClient);
        const QString runtime = dependencies.runtimeDirectory();
        const QString proprietary = dependencies.proprietaryModelDirectory();
        if (runtime.isEmpty() || proprietary.isEmpty())
        {
            emit Send_TextBrowser_NewMessage(tr("Unable to initialize runtime directories."));
            return;
        }
        qputenv("IMAGE2X_RUNTIME_DIRECTORY", runtime.toUtf8());
        qputenv("IMAGE2X_PROPRIETARY_MODEL_ROOT", proprietary.toUtf8());
        on_comboBox_version_Waifu2xNCNNVulkan_currentIndexChanged(
            ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex());
        refreshComponentDownloadButtons();
        if (firstRunWaitingForRuntime)
        {
            firstRunWaitingForRuntime = false;
            QTimer::singleShot(0, this, &MainWindow::Tip_FirstTimeStart);
        }
#endif
    });
    connect(backendClient, &BackendClient::promotionDecision, this, [this](const QJsonObject &data) {
        if (!data.value(QStringLiteral("notify")).isBool()
            || !data.value(QStringLiteral("popup")).isBool())
        {
            qWarning() << "Invalid promotion decision from backend.";
            return;
        }
        if (!data.value(QStringLiteral("notify")).toBool()) return;
        ui->tabWidget->setCurrentIndex(0);
        emit Send_SystemTray_NewMessage(tr("Please donate to support developers, so we can bring further update for this software, thank you!"));
        if (data.value(QStringLiteral("popup")).toBool()) FinishedProcessing_DN();
    });
    connect(backendClient, &BackendClient::eventReceived, this, [this](const QJsonObject &event) {
        if (!runtimeRefreshRequestId.isEmpty()
            && event.value(QStringLiteral("id")).toString() == runtimeRefreshRequestId) {
            runtimeRefreshRequestId.clear();
            const bool refreshed = event.value(QStringLiteral("ok")).toBool()
                && event.value(QStringLiteral("event")).toString() == QStringLiteral("runtime")
                && event.value(QStringLiteral("data")).toObject().value(QStringLiteral("runtimes")).isArray()
                && backendClient->hasRuntimeRecords();
            emit Send_TextBrowser_NewMessage(refreshed
                ? tr("Engine availability refreshed.") : tr("Unable to refresh engine availability."));
        }
        if (event.value(QStringLiteral("event")).toString() == QStringLiteral("runtime"))
        {
            qInfo().noquote() << "[core] runtime discovery completed";
            UpdateProprietaryModelAvailability(event);
        }
        else if (event.value(QStringLiteral("event")).toString() == QStringLiteral("models"))
        {
            UpdateProprietaryModelAvailability(event);
        }
    });
    InitializeCompatibilityCpuCheckboxes();
    InitializeProprietaryCompatibilityModels();
#ifndef PLATFORM_LINUX
    ui->pushButton_InstallLinuxRuntime->setVisible(false);
    ui->pushButton_InstallCaffe->setVisible(false);
    ui->pushButton_RefreshRuntimes->setVisible(false);
    ui->pushButton_SrmdCudaSetup->setVisible(false);
    ui->pushButton_DownloadProprietaryModels->setVisible(false);
#endif
    backendClient->start(QDir(QCoreApplication::applicationDirPath())
#ifdef Q_OS_WIN
                             .filePath(QStringLiteral("image2x-core.exe")),
#else
                             .filePath(QStringLiteral("image2x-core")),
#endif
                         QCoreApplication::applicationDirPath());
    refreshComponentDownloadButtons();
    connect(ui->pushButton_TileSize_Add_RealESRGAN, &QPushButton::clicked, this, &MainWindow::on_pushButton_Add_TileSize_RealESRGAN_clicked);
    connect(ui->pushButton_TileSize_Minus_RealESRGAN, &QPushButton::clicked, this, &MainWindow::on_pushButton_Minus_TileSize_RealESRGAN_clicked);
    connect(ui->checkBox_TTA_RealESRGAN, &QCheckBox::clicked, this, &MainWindow::on_checkBox_TTA_RealESRGAN_clicked);
    connect(ui->checkBox_TTA_RealESRGAN, &QCheckBox::stateChanged, this, &MainWindow::on_checkBox_TTA_RealESRGAN_stateChanged);
    const auto updateRealCUGANDenoiseOptions = [this](int variant) {
        for (int index = 0; index < ui->comboBox_Denoise_RealCUGAN->count(); ++index)
        {
            const bool enabled = variant == 0
                || (variant == 1 && (index == 0 || index == 3))
                || (variant == 2 && index == 0);
            ui->comboBox_Denoise_RealCUGAN->setItemData(index, enabled, Qt::UserRole - 1);
        }
        const int currentIndex = ui->comboBox_Denoise_RealCUGAN->currentIndex();
        if ((variant == 1 && (currentIndex == 1 || currentIndex == 2))
            || (variant == 2 && currentIndex != 0))
        {
            ui->comboBox_Denoise_RealCUGAN->setCurrentIndex(0);
        }
    };
    connect(ui->comboBox_ModelVariant_RealCUGAN,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, updateRealCUGANDenoiseOptions);
    updateRealCUGANDenoiseOptions(ui->comboBox_ModelVariant_RealCUGAN->currentIndex());
    qRegisterMetaTypeStreamOperators<QList_QMap_QStrQStr >("QList_QMap_QStrQStr");
    QThreadPool::globalInstance()->setMaxThreadCount(60);//解除全局线程池的最大线程数量限制
    //==============
    this->setWindowTitle("image2x-Extension-GUI "+VERSION);
    //==============
    translator = new QTranslator(this);
    //==============
    QWidget *linksTab = ui->tabWidget->widget(0);
    ui->tabWidget->removeTab(0);
    ui->tabWidget->addTab(linksTab, QIcon(":/new/prefix1/icon/github_black.svg"), tr("Links"));
    connect(ui->pushButton_CodeRepo, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl("https://github.com/AIPBS/image2x-Extension-GUI"));
    });
    connect(ui->pushButton_UpstreamRepo, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl("https://github.com/AaronFeng753/Waifu2x-Extension-GUI"));
    });
    ui->tabWidget->setCurrentIndex(0);//显示home tab
    on_tabWidget_currentChanged(0);
    ui->tabWidget_Engines->setCurrentIndex(0);
    this->setAcceptDrops(true);//mainwindow接收drop
    Init_Table();//初始化table
    ui->groupBox_CurrentFile->setVisible(0);//隐藏当前文件进度
    pushButton_Stop_setEnabled_self(0);//禁用隐藏暂停按钮
    ui->pushButton_ForceRetry->setVisible(0);
    ui->progressBar_CompatibilityTest->setVisible(0);
    //=================== 初始隐藏所有table和禁用按钮 ======================
    ui->tableView_image->setVisible(0);
    ui->tableView_gif->setVisible(0);
    ui->tableView_video->setVisible(0);
    Table_FileCount_reload();//重载文件列表下的文件数量统计
    //==============
    Init_ActionsMenu_checkBox_ReplaceOriginalFile();//第一次初始化[替换原文件]的右键菜单(需要在载入设定前设置为checkable
    Init_ActionsMenu_checkBox_DelOriginal();
    //=========安装事件过滤器==========
    ui->tableView_image->installEventFilter(this);
    ui->tableView_gif->installEventFilter(this);
    ui->tableView_video->installEventFilter(this);
    qApp->installEventFilter(this);
    //===========================================
    connect(this, SIGNAL(Send_Set_checkBox_DisableResize_gif_Checked()), this, SLOT(Set_checkBox_DisableResize_gif_Checked()));
    connect(this, SIGNAL(Send_Table_EnableSorting(bool)), this, SLOT(Table_EnableSorting(bool)));
    connect(this, SIGNAL(Send_Add_progressBar_CompatibilityTest()), this, SLOT(Add_progressBar_CompatibilityTest()));
    connect(this, SIGNAL(Send_Unable2Connect_RawGithubusercontentCom()), this, SLOT(Unable2Connect_RawGithubusercontentCom()));
    connect(this, &MainWindow::Send_Donate_ReplaceQRCode, this, &MainWindow::Donate_ReplaceQRCode);
    connect(this, SIGNAL(Send_SetEnable_pushButton_ForceRetry_self()), this, SLOT(SetEnable_pushButton_ForceRetry_self()));
    connect(this, SIGNAL(Send_SystemTray_NewMessage(QString)), this, SLOT(SystemTray_NewMessage(QString)));
    connect(this, SIGNAL(Send_PrograssBar_Range_min_max(int, int)), this, SLOT(progressbar_setRange_min_max(int, int)));
    connect(this, SIGNAL(Send_progressbar_Add()), this, SLOT(progressbar_Add()));
    connect(this, SIGNAL(Send_Table_image_ChangeStatus_rowNumInt_statusQString(int, QString)), this, SLOT(Table_image_ChangeStatus_rowNumInt_statusQString(int, QString)));
    connect(this, SIGNAL(Send_Table_gif_ChangeStatus_rowNumInt_statusQString(int, QString)), this, SLOT(Table_gif_ChangeStatus_rowNumInt_statusQString(int, QString)));
    connect(this, SIGNAL(Send_Table_video_ChangeStatus_rowNumInt_statusQString(int, QString)), this, SLOT(Table_video_ChangeStatus_rowNumInt_statusQString(int, QString)));
    connect(this, SIGNAL(Send_Table_FileCount_reload()), this, SLOT(Table_FileCount_reload()));
    connect(this, SIGNAL(Send_Table_image_insert_fileName_fullPath(QString,QString)), this, SLOT(Table_image_insert_fileName_fullPath(QString,QString)));
    connect(this, SIGNAL(Send_Table_gif_insert_fileName_fullPath(QString,QString)), this, SLOT(Table_gif_insert_fileName_fullPath(QString,QString)));
    connect(this, SIGNAL(Send_Table_video_insert_fileName_fullPath(QString,QString)), this, SLOT(Table_video_insert_fileName_fullPath(QString,QString)));
    connect(this, SIGNAL(Send_Table_image_CustRes_rowNumInt_HeightQString_WidthQString(int,QString,QString)), this, SLOT(Table_image_CustRes_rowNumInt_HeightQString_WidthQString(int,QString,QString)));
    connect(this, SIGNAL(Send_Table_gif_CustRes_rowNumInt_HeightQString_WidthQString(int,QString,QString)), this, SLOT(Table_gif_CustRes_rowNumInt_HeightQString_WidthQString(int,QString,QString)));
    connect(this, SIGNAL(Send_Table_video_CustRes_rowNumInt_HeightQString_WidthQString(int,QString,QString)), this, SLOT(Table_video_CustRes_rowNumInt_HeightQString_WidthQString(int,QString,QString)));
    connect(this, &MainWindow::Send_Waifu2x_Finished,
            this, &MainWindow::Waifu2x_Finished);
    connect(this, &MainWindow::Send_Waifu2x_Finished_manual,
            this, &MainWindow::Waifu2x_Finished_manual);
    connect(this, SIGNAL(Send_TextBrowser_NewMessage(QString)), this, SLOT(TextBrowser_NewMessage(QString)));
    connect(this, &MainWindow::Send_Waifu2x_Compatibility_Test_finished,
            this, &MainWindow::Waifu2x_Compatibility_Test_finished);
    connect(this, SIGNAL(Send_Waifu2x_DetectGPU_finished()), this, SLOT(Waifu2x_DetectGPU_finished()));
    connect(this, SIGNAL(Send_Realsr_ncnn_vulkan_DetectGPU_finished()), this, SLOT(Realsr_ncnn_vulkan_DetectGPU_finished()));
    connect(this, SIGNAL(Send_CheckUpadte_NewUpdate(QString,QString)), this, SLOT(CheckUpadte_NewUpdate(QString,QString)));
    connect(this, SIGNAL(Send_SystemShutDown(int,QString)), this, SLOT(SystemShutDown(int,QString)));
    connect(this, SIGNAL(Send_Waifu2x_DumpProcessorList_converter_finished()), this, SLOT(Waifu2x_DumpProcessorList_converter_finished()));
    connect(this, SIGNAL(Send_Read_urls_finfished(bool)), this, SLOT(Read_urls_finfished(bool)));
    connect(this, SIGNAL(Send_SRMD_DetectGPU_finished()), this, SLOT(SRMD_DetectGPU_finished()));
    connect(this, SIGNAL(Send_FrameInterpolation_DetectGPU_finished()), this, SLOT(FrameInterpolation_DetectGPU_finished()));
#ifdef PLATFORM_LINUX
    // Checkpoints must finish in the emitting worker before the next segment advances.
    connect(this, SIGNAL(Send_video_write_VideoConfiguration(QString,int,int,bool,int,int,QString,bool,QString,QString,bool,int)), this, SLOT(video_write_VideoConfiguration(QString,int,int,bool,int,int,QString,bool,QString,QString,bool,int)), Qt::DirectConnection);
#else
    connect(this, SIGNAL(Send_video_write_VideoConfiguration(QString,int,int,bool,int,int,QString,bool,QString,QString,bool,int)), this, SLOT(video_write_VideoConfiguration(QString,int,int,bool,int,int,QString,bool,QString,QString,bool,int)));
#endif
    connect(this, SIGNAL(Send_Settings_Save()), this, SLOT(Settings_Save()));
#ifdef PLATFORM_LINUX
    connect(this, SIGNAL(Send_video_write_Progress_ProcessBySegment(QString,int,bool,bool,int,int)), this, SLOT(video_write_Progress_ProcessBySegment(QString,int,bool,bool,int,int)), Qt::DirectConnection);
#else
    connect(this, SIGNAL(Send_video_write_Progress_ProcessBySegment(QString,int,bool,bool,int,int)), this, SLOT(video_write_Progress_ProcessBySegment(QString,int,bool,bool,int,int)));
#endif
    connect(this, &MainWindow::CurrentFileStartReported, this, &MainWindow::CurrentFileProgress_Start);
    connect(this, &MainWindow::CurrentFileStopReported, this, &MainWindow::CurrentFileProgress_Stop);
    connect(this, &MainWindow::CurrentFileAddReported, this, &MainWindow::CurrentFileProgress_progressbar_Add);
    connect(this, &MainWindow::CurrentFileDurationReported, this, &MainWindow::CurrentFileProgress_progressbar_Add_SegmentDuration);
    connect(this, &MainWindow::CurrentFileSetReported, this, &MainWindow::CurrentFileProgress_progressbar_SetFinishedValue);
    //======
    TimeCostTimer = new QTimer();
    connect(TimeCostTimer, SIGNAL(timeout()), this, SLOT(TimeSlot()));
    //==================================================
    if (Settings_Read_Apply() != 0)
    {
        QMessageBox::critical(this, tr("Error"),
            tr("Unable to load settings. Settings will not be saved during this session."));
    }
    //=====================================
    Set_Font_fixed();//固定字体
    //=====================================
    QtConcurrent::run(this, &MainWindow::DeleteErrorLog_Waifu2xCaffe);//删除Waifu2xCaffe生成的错误日志
    QtConcurrent::run(this, &MainWindow::Del_TempBatFile);//删除bat文件缓存
    AutoUpdate = QtConcurrent::run(this, &MainWindow::CheckUpadte_Auto);//自动检查更新线程
    SystemShutDown_isAutoShutDown();//上次是否自动关机
    //====================================
    TextBrowser_StartMes();//显示启动msg
    //===================================
    file_mkDir(Current_Path+"/FilesList_W2xEX");//生成保存文件列表的文件夹
    //==============
    Init_SystemTrayIcon();//初始化托盘图标
    Init_ActionsMenu_lineEdit_outputPath();//初始化 输出路径 lineEDIT的右键菜单
    Init_ActionsMenu_FilesList();
    Init_ActionsMenu_pushButton_RemoveItem();
    Init_ActionsMenu_checkBox_ReplaceOriginalFile();//第二次初始化[替换原文件]的右键菜单(载入语言设置
    Init_ActionsMenu_checkBox_DelOriginal();
    //==============
    this->showNormal();
    this->activateWindow();
    this->setWindowState((this->windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
    this->adjustSize();
    QTimer::singleShot(0, this, &MainWindow::Tip_FirstTimeStart);//主窗口显示后再处理首次启动提示
}

MainWindow::~MainWindow()
{
#ifdef PLATFORM_LINUX
    gpuDetectionStop.store(true);
    // Detection workers own their request until the backend confirms completion.
    for (QFuture<int> &worker : gpuDetectionFutures) worker.waitForFinished();
#endif
    inputDiscoveryStop.store(true);
    // The discovery worker retains the backend until its bounded request completes.
    inputDiscoveryFuture.waitForFinished();
    // The worker uses the backend until its bounded request returns.
    for (QFuture<int> &load : queueRestoreFutures) load.waitForFinished();
    finishStopRequested = true;
    // Finish workers retain the window and backend until their bounded requests end.
    finishCountdownFuture.waitForFinished();
    finishActionFuture.waitForFinished();
    QList<QFuture<void>> watches;
    {
        QMutexLocker locker(&fileWatchMutex);
        fileWatchClosing = true;
        FileProgressWatch_isEnabled = false;
        ++fileWatchGeneration;
        watches = fileWatchFutures;
    }
    // Join watch requests before destroying their backend and queued UI target.
    for (QFuture<void> &watch : watches) watch.waitForFinished();
    // Backend shutdown may emit disconnect notifications after the UI is gone.
    disconnect(backendClient, nullptr, this, nullptr);
    delete ui;
    ui = nullptr;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if(isAlreadyClosed)//解决QT退出时重复调用closeEvent的问题
    {
        event->accept();
        return;
    }
    //=============== 询问是否退出 =======================
    if(ui->checkBox_PromptWhenExit->isChecked())
    {
        QMessageBox Msg(QMessageBox::Question, QString(tr("Notification")), QString(tr("Do you really wanna exit Waifu2x-Extension-GUI ?")), QMessageBox::NoButton, this);
        Msg.setIcon(QMessageBox::Question);
        Msg.addButton(QString(tr("YES")), QMessageBox::YesRole);
        QAbstractButton *pNoBtn = Msg.addButton(QString(tr("NO")), QMessageBox::NoRole);
        Msg.exec();
        if (Msg.clickedButton() == pNoBtn)
        {
            event->ignore();
            return;
        }
    }
    finishStopRequested = true;
    if (finishActionPending)
    {
        if (CancelFinishAction(finishActionRequestId))
        {
            finishActionPending = false;
        }
        else
        {
            QMessageBox::warning(this, tr("Error"), tr("Finish action cancellation or cleanup could not be confirmed. The application will remain open."));
            event->ignore();
            return;
        }
    }
    bool autoSaveSettings = ui->checkBox_AutoSaveSettings->isChecked();
    if (autoSaveSettings) {
        const auto allowed = Settings_AutoSaveAllowed();
        if (!allowed) {
            QMessageBox::warning(this, tr("Error"), tr("Unable to inspect settings save policy. The application will remain open."));
            event->ignore();
            return;
        }
        autoSaveSettings = *allowed;
    }
    if (autoSaveSettings && Settings_Save() != 0)
    {
        QMessageBox::warning(this, tr("Error"), tr("Unable to save settings. The application will remain open."));
        event->ignore();
        return;
    }
    if (finishCleanupUnknown)
    {
        QMessageBox::warning(this, tr("Warning"),
            tr("Finish action cancellation could not be confirmed. The backend stopped; cleanup may be pending and a power child may still be running."));
        finishCleanupUnknown = false;
    }
    inputDiscoveryStop.store(true);
    //=============================
#ifdef PLATFORM_LINUX
    gpuDetectionStop.store(true);
#endif
    isAlreadyClosed=true;
    systemTray->hide();
    this->hide();
    QApplication::setQuitOnLastWindowClosed(true);//無窗口時不再保持運行
    //====
    if(Waifu2xMain.isRunning() == true)
    {
        TimeCostTimer->stop();
        pushButton_Stop_setEnabled_self(0);//隐藏stop button
        waifu2x_STOP = true;
        backendClient->setImageJobsStopped(true);
        emit TextBrowser_NewMessage(tr("Trying to stop, please wait..."));
    }
    AutoUpdate.cancel();
    DownloadOnlineQRCode.cancel();
    //=====
    QtConcurrent::run(this, &MainWindow::Auto_Save_Settings_Watchdog, autoSaveSettings);
}

int MainWindow::Auto_Save_Settings_Watchdog(bool)
{
    Waifu2xMain.waitForFinished();
    //=====
    Force_close();
    //====
    // 确保关闭窗口后应用真正退出(而非卡在无按钮的Closing对话框)。
    // 本函数运行在QtConcurrent线程池线程中,quit()必须在GUI线程调用。
    QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
    return 0;
}

int MainWindow::Force_close()
{
    //=============
    QStringList TaskNameList;
    TaskNameList << "convert_waifu2xEX.exe"<<"ffmpeg_waifu2xEX.exe"<<"ffprobe_waifu2xEX.exe"<<"identify_waifu2xEX.exe"<<"gifsicle_waifu2xEX.exe"<<"waifu2x-ncnn-vulkan_waifu2xEX.exe"
                 <<"waifu2x-ncnn-vulkan-fp16p_waifu2xEX.exe"<<"Anime4K_waifu2xEX.exe"<<"waifu2x-caffe_waifu2xEX.exe"<<"srmd-ncnn-vulkan_waifu2xEX.exe"<<"realsr-ncnn-vulkan_waifu2xEX.exe"
                 <<"waifu2x-converter-cpp_waifu2xEX.exe"<<"sox_waifu2xEX.exe"<<"wget_waifu2xEX.exe"<<"rife-ncnn-vulkan_waifu2xEX.exe"<<"cain-ncnn-vulkan_waifu2xEX.exe"<<"dain-ncnn-vulkan_waifu2xEX.exe"
                 <<"srmd-cuda_waifu2xEX.exe"<<"apngdis_waifu2xEX.exe"<<"apngasm_waifu2xEX.exe";
    KILL_TASK_QStringList(TaskNameList,true);
    //===========
#ifdef PLATFORM_WINDOWS
    QProcess Close;
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq Waifu2x-Extension-GUI.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
#endif
    return 0;
}
/*
最小化
*/
void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    if (ui && e->type() == QEvent::LanguageChange)
    {
        ui->retranslateUi(this);
        RetranslateCompatibilityPresentation();
    }
    if(ui && (e->type()==QEvent::WindowStateChange)&&this->isMinimized())
    {
        if(ui->checkBox_MinimizeToTaskbar->isChecked())
        {
            this->hide();
        }
    }
}
/*
计时器到时执行的代码
*/
void MainWindow::TimeSlot()
{
    TimeCost++;
    ui->label_TimeCost->setText(tr("Time taken:[") + Seconds2hms(TimeCost) + "]");
    if (ui->label_TimeRemain->isVisible())
        backendClient->requestUiEstimate(TimeCost);
    if (isStart_CurrentFile && currentFileGeneration == currentFileSelected.load())
    {
        backendClient->queueCurrentProgress({{"action", "tick"}}, currentFileGeneration);
    }
}
QString MainWindow::Seconds2hms(long unsigned int seconds)
{
    if(seconds<=0)return "0:0:0";
    long unsigned int hour = seconds / 3600;
    long unsigned int min = (seconds-(hour*3600))/60;
    long unsigned int sec = seconds - hour*3600 - min*60;
    return QString::number(hour,10)+":"+QString::number(min,10)+":"+QString::number(sec,10);
}

void MainWindow::Set_Font_fixed()
{
    QFont font;
    if(ui->checkBox_isCustFontEnable->isChecked())
    {
        font = ui->fontComboBox_CustFont->currentFont();
        font.setPixelSize(ui->spinBox_GlobalFontSize->value());
    }
    else
    {
        font = qApp->font();
        font.setPixelSize(15);
    }
    qApp->setFont(font);

    const auto configureFileListButton = [this](QPushButton *button, const QString &label) {
        button->setStyleSheet(QString());
        button->setText(label);
        button->setMinimumWidth(button->fontMetrics().horizontalAdvance(label) + 16);
    };
    configureFileListButton(ui->pushButton_ClearList, tr("Clear"));
    configureFileListButton(ui->pushButton_RemoveItem, tr("Remove"));
    configureFileListButton(ui->pushButton_ResizeFilesListSplitter, tr("Reset"));
    configureFileListButton(ui->pushButton_SaveFileList, tr("Save list"));
    configureFileListButton(ui->pushButton_ReadFileList, tr("Load list"));
    configureFileListButton(ui->pushButton_BrowserFile, tr("Add files"));
    configureFileListButton(ui->pushButton_TurnOffScreen, tr("Turn off"));
}

void MainWindow::on_pushButton_ClearList_clicked()
{
    QString error;
    if (!CustRes_mutate({{"action", "clear"}}, &error)) {
        emit Send_TextBrowser_NewMessage(tr("Unable to clear custom resolutions: ") + error);
        return;
    }
    curRow_image = -1;
    curRow_gif = -1;
    curRow_video = -1;
    Table_Clear();
    ui->label_DropFile->setVisible(1);
    ui->tableView_gif->setVisible(0);
    ui->tableView_image->setVisible(0);
    ui->tableView_video->setVisible(0);
    Table_FileCount_reload();
    progressbar_clear();
}

/*
停止处理键
*/
void MainWindow::on_pushButton_Stop_clicked()
{
    if(Waifu2xMain.isRunning()==false)return;
    backendClient->invalidateProgressEstimates();
    currentFileGeneration = ++currentFileIssued;
    currentFileSelected = 0;
    TimeCostTimer->stop();
    pushButton_Stop_setEnabled_self(0);//隐藏stop button
    waifu2x_STOP = true;
    backendClient->setImageJobsStopped(true);
    emit TextBrowser_NewMessage(tr("Trying to stop, please wait..."));
    QtConcurrent::run(this, &MainWindow::Wait_waifu2x_stop);
}
/*
等待处理线程完全停止
*/
void MainWindow::Wait_waifu2x_stop()
{
    while(true)
    {
        if(waifu2x_STOP_confirm||ThreadNumRunning==0)
        {
            waifu2x_STOP_confirm = false;
            Waifu2xMain.waitForFinished();
            while(true)
            {
                if(Waifu2xMain.isRunning()==false)break;
                Delay_msec_sleep(300);
            }
            emit TextBrowser_NewMessage(tr("Processing of files has stopped."));
            QtConcurrent::run(this, &MainWindow::Play_NFSound);//成功暂停,播放提示音
            break;
        }
        Delay_msec_sleep(300);
    }
    emit Send_Waifu2x_Finished_manual();
}
/*
从tableview移除item
*/
int MainWindow::on_pushButton_RemoveItem_clicked()
{
    if(curRow_image==-1&&curRow_video==-1&&curRow_gif==-1)
    {
        ui->tableView_image->clearSelection();
        ui->tableView_gif->clearSelection();
        ui->tableView_video->clearSelection();
        //=====
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Warning"));
        MSG->setText(tr("No items are currently selected."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
        //=====
        return 0;
    }
    //==========================
    if(curRow_image >= 0)
    {
        if (!CustRes_remove(Table_model_image->item(curRow_image,2)->text())) return 0;
        ui->tableView_image->setUpdatesEnabled(false);
        Table_model_image->removeRow(curRow_image);
        ui->tableView_image->setUpdatesEnabled(true);
        curRow_image = -1;
        ui->tableView_image->clearSelection();
    }
    //============================================================
    if(curRow_video >= 0)
    {
        if (!CustRes_remove(Table_model_video->item(curRow_video,2)->text())) return 0;
        ui->tableView_video->setUpdatesEnabled(false);
        Table_model_video->removeRow(curRow_video);
        ui->tableView_video->setUpdatesEnabled(true);
        curRow_video = -1;
        ui->tableView_video->clearSelection();
    }
    //============================================================
    if(curRow_gif >= 0)
    {
        if (!CustRes_remove(Table_model_gif->item(curRow_gif,2)->text())) return 0;
        ui->tableView_gif->setUpdatesEnabled(false);
        Table_model_gif->removeRow(curRow_gif);
        ui->tableView_gif->setUpdatesEnabled(true);
        curRow_gif = -1;
        ui->tableView_gif->clearSelection();
    }
    //==================================================
    if(Table_model_gif->rowCount()==0)
    {
        ui->tableView_gif->setVisible(0);
    }
    if(Table_model_image->rowCount()==0)
    {
        ui->tableView_image->setVisible(0);
    }
    if(Table_model_video->rowCount()==0)
    {
        ui->tableView_video->setVisible(0);
    }
    //===================================================
    if(Table_model_gif->rowCount()==0&&Table_model_image->rowCount()==0&&Table_model_video->rowCount()==0)
    {
        on_pushButton_ClearList_clicked();
    }
    Table_FileCount_reload();
    //============
    return 0;
}

//==========================================================
/*
============= 安全的阻塞延时 =====================
*/
void MainWindow::Delay_sec_sleep(int time)
{
    QThread::sleep(time);
}

void MainWindow::Delay_msec_sleep(int time)
{
    QThread::msleep(time);
}
//==========================================================

/*
播放提示音
*/
void MainWindow::Play_NFSound()
{
    if(ui->checkBox_NfSound->isChecked()==false)return;
    //====
    QString NFSound = Current_Path+"/NFSound_Waifu2xEX.mp3";
    if(QFile::exists(NFSound)==false)
    {
        emit Send_TextBrowser_NewMessage(tr("Error! Notification sound file is missing!"));
        return;
    }
    //====
    QMediaPlayer *player = new QMediaPlayer;
    player->setMedia(QUrl::fromLocalFile(NFSound));
    player->play();
}

void MainWindow::on_pushButton_Report_clicked()
{
    QDesktopServices::openUrl(QUrl("https://github.com/AIPBS/image2x-Extension-GUI/issues/new"));
}

void MainWindow::on_pushButton_ReadMe_clicked()
{
    QDesktopServices::openUrl(QUrl("https://github.com/AIPBS/image2x-Extension-GUI/"));
}



void MainWindow::on_comboBox_Engine_Image_currentIndexChanged(int)
{
    switch(ui->comboBox_Engine_Image->currentIndex())
    {
        case 0:
            {
                ui->spinBox_DenoiseLevel_image->setRange(-1,3);
                ui->spinBox_DenoiseLevel_image->setValue(2);
                ui->spinBox_DenoiseLevel_image->setEnabled(1);
                ui->spinBox_DenoiseLevel_image->setToolTip(tr("Range:-1(No noise reduction)~3"));
                ui->label_ImageDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~3"));
                break;
            }
        case 1:
            {
                ui->spinBox_DenoiseLevel_image->setRange(0,3);
                ui->spinBox_DenoiseLevel_image->setValue(2);
                ui->spinBox_DenoiseLevel_image->setEnabled(1);
                ui->spinBox_DenoiseLevel_image->setToolTip(tr("Range:0(No noise reduction)~3"));
                ui->label_ImageDenoiseLevel->setToolTip(tr("Range:0(No noise reduction)~3"));
                break;
            }
        case 2:
        case 6:
            {
                ui->spinBox_DenoiseLevel_image->setRange(-1,10);
                ui->spinBox_DenoiseLevel_image->setValue(4);
                ui->spinBox_DenoiseLevel_image->setEnabled(1);
                ui->spinBox_DenoiseLevel_image->setToolTip(tr("Range:-1(No noise reduction)~10"));
                ui->label_ImageDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~10"));
                break;
            }
        case 3:
            {
                DenoiseLevelSpinboxSetting_Anime4k();
                break;
            }
        case 4:
            {
                ui->spinBox_DenoiseLevel_image->setRange(-1,3);
                ui->spinBox_DenoiseLevel_image->setValue(2);
                ui->spinBox_DenoiseLevel_image->setEnabled(1);
                ui->spinBox_DenoiseLevel_image->setToolTip(tr("Range:-1(No noise reduction)~3"));
                ui->label_ImageDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~3"));
                break;
            }
        case 5:
            {
                ui->spinBox_DenoiseLevel_image->setRange(0,1);
                ui->spinBox_DenoiseLevel_image->setValue(1);
                ui->spinBox_DenoiseLevel_image->setEnabled(0);
                ui->spinBox_DenoiseLevel_image->setToolTip(tr("Realsr-ncnn-vulkan engine will denoise automatically."));
                ui->label_ImageDenoiseLevel->setToolTip(tr("Realsr-ncnn-vulkan engine will denoise automatically."));
                break;
            }
    }
    isShowAnime4kWarning=true;
    on_comboBox_model_vulkan_currentIndexChanged(0);
    isWaifu2xCaffeEnabled();//判断是否启用caffe图片风格设定
}

void MainWindow::on_comboBox_Engine_GIF_currentIndexChanged(int)
{
    switch(ui->comboBox_Engine_GIF->currentIndex())
    {
        case 0:
            {
                ui->spinBox_DenoiseLevel_gif->setRange(-1,3);
                ui->spinBox_DenoiseLevel_gif->setValue(2);
                ui->spinBox_DenoiseLevel_gif->setEnabled(1);
                ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Range:-1(No noise reduction)~3"));
                ui->label_GIFDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~3"));
                break;
            }
        case 1:
            {
                ui->spinBox_DenoiseLevel_gif->setRange(0,3);
                ui->spinBox_DenoiseLevel_gif->setValue(2);
                ui->spinBox_DenoiseLevel_gif->setEnabled(1);
                ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Range:0(No noise reduction)~3"));
                ui->label_GIFDenoiseLevel->setToolTip(tr("Range:0(No noise reduction)~3"));
                break;
            }
        case 2:
        case 6:
            {
                ui->spinBox_DenoiseLevel_gif->setRange(-1,10);
                ui->spinBox_DenoiseLevel_gif->setValue(4);
                ui->spinBox_DenoiseLevel_gif->setEnabled(1);
                ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Range:-1(No noise reduction)~10"));
                ui->label_GIFDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~10"));
                break;
            }
        case 3:
            {
                DenoiseLevelSpinboxSetting_Anime4k();
                break;
            }
        case 4:
            {
                ui->spinBox_DenoiseLevel_gif->setRange(-1,3);
                ui->spinBox_DenoiseLevel_gif->setValue(2);
                ui->spinBox_DenoiseLevel_gif->setEnabled(1);
                ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Range:-1(No noise reduction)~3"));
                ui->label_GIFDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~3"));
                break;
            }
        case 5:
            {
                ui->spinBox_DenoiseLevel_gif->setRange(0,1);
                ui->spinBox_DenoiseLevel_gif->setValue(1);
                ui->spinBox_DenoiseLevel_gif->setEnabled(0);
                ui->spinBox_DenoiseLevel_gif->setToolTip(tr("Realsr-ncnn-vulkan engine will denoise automatically."));
                ui->label_GIFDenoiseLevel->setToolTip(tr("Realsr-ncnn-vulkan engine will denoise automatically."));
                break;
            }
    }
    on_comboBox_model_vulkan_currentIndexChanged(0);
    isWaifu2xCaffeEnabled();//判断是否启用caffe图片风格设定
}

void MainWindow::on_comboBox_Engine_Video_currentIndexChanged(int)
{
    switch(ui->comboBox_Engine_Video->currentIndex())
    {
        case 0:
            {
                ui->spinBox_DenoiseLevel_video->setRange(-1,3);
                ui->spinBox_DenoiseLevel_video->setValue(2);
                ui->spinBox_DenoiseLevel_video->setEnabled(1);
                ui->spinBox_DenoiseLevel_video->setToolTip(tr("Range:-1(No noise reduction)~3"));
                ui->label_VideoDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~3"));
                break;
            }
        case 1:
            {
                ui->spinBox_DenoiseLevel_video->setRange(0,3);
                ui->spinBox_DenoiseLevel_video->setValue(2);
                ui->spinBox_DenoiseLevel_video->setEnabled(1);
                ui->spinBox_DenoiseLevel_video->setToolTip(tr("Range:0(No noise reduction)~3"));
                ui->label_VideoDenoiseLevel->setToolTip(tr("Range:0(No noise reduction)~3"));
                break;
            }
        case 2:
            {
                DenoiseLevelSpinboxSetting_Anime4k();
                break;
            }
        case 3:
        case 6:
            {
                ui->spinBox_DenoiseLevel_video->setRange(-1,10);
                ui->spinBox_DenoiseLevel_video->setValue(4);
                ui->spinBox_DenoiseLevel_video->setEnabled(1);
                ui->spinBox_DenoiseLevel_video->setToolTip(tr("Range:-1(No noise reduction)~10"));
                ui->label_VideoDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~10"));
                break;
            }
        case 4:
            {
                ui->spinBox_DenoiseLevel_video->setRange(-1,3);
                ui->spinBox_DenoiseLevel_video->setValue(2);
                ui->spinBox_DenoiseLevel_video->setEnabled(1);
                ui->spinBox_DenoiseLevel_video->setToolTip(tr("Range:-1(No noise reduction)~3"));
                ui->label_VideoDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~3"));
                break;
            }
        case 5:
            {
                ui->spinBox_DenoiseLevel_video->setRange(0,1);
                ui->spinBox_DenoiseLevel_video->setValue(1);
                ui->spinBox_DenoiseLevel_video->setEnabled(0);
                ui->spinBox_DenoiseLevel_video->setToolTip(tr("Realsr-ncnn-vulkan engine will denoise automatically."));
                ui->label_VideoDenoiseLevel->setToolTip(tr("Realsr-ncnn-vulkan engine will denoise automatically."));
                break;
            }
#ifdef PLATFORM_LINUX
        case 7:
            {
                ui->spinBox_DenoiseLevel_video->setRange(-1,3);
                ui->spinBox_DenoiseLevel_video->setValue(2);
                ui->spinBox_DenoiseLevel_video->setEnabled(true);
                ui->spinBox_DenoiseLevel_video->setToolTip(tr("Range:-1(No noise reduction)~3"));
                ui->label_VideoDenoiseLevel->setToolTip(tr("Range:-1(No noise reduction)~3"));
                break;
            }
        case 8:
            {
                ui->spinBox_DenoiseLevel_video->setEnabled(false);
                const QString tip = tr("Use the Real-CUGAN denoise setting.");
                ui->spinBox_DenoiseLevel_video->setToolTip(tip);
                ui->label_VideoDenoiseLevel->setToolTip(tip);
                break;
            }
#endif
    }
    on_comboBox_model_vulkan_currentIndexChanged(0);
    isWaifu2xCaffeEnabled();//判断是否启用caffe图片风格设定
}

void MainWindow::on_pushButton_clear_textbrowser_clicked()
{
    ui->textBrowser->clear();
    TextBrowser_StartMes();
}

void MainWindow::on_spinBox_textbrowser_fontsize_valueChanged(int)
{
    int size = ui->spinBox_textbrowser_fontsize->value();
    ui->textBrowser->setStyleSheet("font: "+QString::number(size,10)+"pt \"Arial\";");
    ui->textBrowser->moveCursor(QTextCursor::End);
}

void MainWindow::on_pushButton_CustRes_apply_clicked()
{
    CustRes_SetCustRes();
}

void MainWindow::on_pushButton_CustRes_cancel_clicked()
{
    CustRes_CancelCustRes();
}

void MainWindow::on_pushButton_HideSettings_clicked()
{
    if(ui->groupBox_Setting->isVisible())
    {
        ui->groupBox_Setting->setVisible(0);
        isSettingsHide=true;
        ui->pushButton_HideSettings->setText(tr("Show settings"));
    }
    else
    {
        ui->groupBox_Setting->setVisible(1);
        isSettingsHide=false;
        ui->pushButton_HideSettings->setText(tr("Hide settings"));
    }
}

/*
改变语言设置
*/
void MainWindow::on_comboBox_language_currentIndexChanged(int index)
{
    //检测是否存在日本语翻译文件,若存在则删除并修正翻译设定
    QString JapaneseQM = Current_Path + "/language_Japanese.qm";
    if(QFile::exists(JapaneseQM))
    {
        QFile::remove(JapaneseQM);
        if(ui->comboBox_language->currentIndex()==2)//若原语言为日语则重置为英语
        {
            ui->comboBox_language->setCurrentIndex(0);
        }
        if(ui->comboBox_language->currentIndex()==3 || ui->comboBox_language->currentIndex()==-1)//若原语言为繁中则修正设定
        {
            ui->comboBox_language->setCurrentIndex(2);
        }
    }
    //==============
    QString qmFileName;
    switch(index)
    {
        case 0:
            {
                qmFileName = QStringLiteral("language_English.qm");
                break;
            }
        case 1:
            {
                qmFileName = QStringLiteral("language_Chinese.qm");
                break;
            }
        case 2:
            {
                qmFileName = QStringLiteral("language_TraditionalChinese.qm");
                break;
            }
    }
    const QString qmFilename = translationFilePath(Current_Path, qmFileName);
    if(qmFilename.isEmpty())
    {
        qWarning().noquote() << "[translation] catalog unavailable:" << qmFileName
                             << "under" << Current_Path;
        if (index != 0)
        {
            const QSignalBlocker blocker(ui->comboBox_language);
            ui->comboBox_language->setCurrentIndex(0);
        }
        return;
    }
    //加载语言文件
    if (translator->load(qmFilename))
    {
        qApp->installTranslator(translator);
        ui->retranslateUi(this);
        RetranslateCompatibilityPresentation();
        Table_FileCount_reload();
        Init_Table();
        Init_SystemTrayIcon();
        Set_Font_fixed();
        //=========
        if(ui->checkBox_AlwaysHideSettings->isChecked())
        {
            ui->groupBox_Setting->setVisible(0);
            isSettingsHide=true;
            ui->pushButton_HideSettings->setText(tr("Show settings"));
        }
        else
        {
            ui->groupBox_Setting->setVisible(1);
            isSettingsHide=false;
            ui->pushButton_HideSettings->setText(tr("Hide settings"));
        }
        //=========
        if(ui->checkBox_AlwaysHideTextBrowser->isChecked())
        {
            ui->splitter_TextBrowser->setVisible(0);
            ui->pushButton_HideTextBro->setText(tr("Show Text Browser"));
        }
        else
        {
            ui->splitter_TextBrowser->setVisible(1);
            ui->pushButton_HideTextBro->setText(tr("Hide Text Browser"));
        }
        //=========
        if(this->windowState()!=Qt::WindowMaximized)
        {
            this->adjustSize();
        }
    }
    else
    {
        QMessageBox *MSG_Unable2LoadLanguageFiles = new QMessageBox();
        MSG_Unable2LoadLanguageFiles->setWindowTitle(tr("Error"));
        MSG_Unable2LoadLanguageFiles->setText(tr("Language file cannot be loaded properly."));
        MSG_Unable2LoadLanguageFiles->setIcon(QMessageBox::Warning);
        MSG_Unable2LoadLanguageFiles->setModal(true);
        MSG_Unable2LoadLanguageFiles->show();
    }
}

void MainWindow::on_pushButton_ReadFileList_clicked()
{
    if (queueRestorePending || property("queueRemovalPending").toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Please wait for the current file-list operation."));
        return;
    }
    file_mkDir(Current_Path+"/FilesList_W2xEX");//生成保存文件列表的文件夹
    QString Table_FileList_ini = QFileDialog::getOpenFileName(this, tr("Select saved files list @Waifu2x-Extension-GUI"), Current_Path+"/FilesList_W2xEX", "*.ini");
    if(Table_FileList_ini=="")return;
    if (queueRestorePending || property("queueRemovalPending").toBool())
    {
        emit Send_TextBrowser_NewMessage(tr("Please wait for the current file-list operation."));
        return;
    }
    //========
    if(QFile::exists(Table_FileList_ini))
    {
        queueRestoreBaseline = Table_QueueFingerprint(Table_FileList_ini);
        if (queueRestoreBaseline.isEmpty()) {
            emit Send_TextBrowser_NewMessage(tr("Unable to inspect the file list."));
            return;
        }
        queueRestoreControls = {ui->groupBox_FileList->isEnabled(), ui->pushButton_Start->isEnabled(),
                                ui->pushButton_CustRes_cancel->isEnabled(), ui->pushButton_CustRes_apply->isEnabled(),
                                ui->pushButton_ReadFileList->isEnabled(), ui->pushButton_SaveFileList->isEnabled(),
                                ui->pushButton_BrowserFile->isEnabled()};
        queueRestoreUpdates = {ui->tableView_image->updatesEnabled(), ui->tableView_gif->updatesEnabled(),
                               ui->tableView_video->updatesEnabled()};
        queueRestoreDrops = acceptDrops();
        queueRestorePending = true;
        const quint64 generation = ++queueRestoreGeneration;
        queueRestoreTimer.start();
        setProperty("resolutionGeneration", QVariant::fromValue(property("resolutionGeneration").toULongLong() + 1));
        ui->groupBox_FileList->setEnabled(false);
        this->setAcceptDrops(0);//禁止drop file
        pushButton_Start_setEnabled_self(0);//禁用start button
        ui->pushButton_CustRes_cancel->setEnabled(0);
        ui->pushButton_CustRes_apply->setEnabled(0);
        ui->pushButton_ReadFileList->setEnabled(0);
        ui->pushButton_SaveFileList->setEnabled(0);
        ui->pushButton_BrowserFile->setEnabled(0);
        Send_TextBrowser_NewMessage(tr("Please wait while reading the file."));
        QTimer::singleShot(40000, this, [this, generation] {
            if (!queueRestorePending || queueRestoreGeneration != generation) return;
            emit Send_TextBrowser_NewMessage(tr("Unable to load file list: request timed out."));
            Table_Read_Saved_Table_Filelist_Finished(QString());
        });
        for (int i = queueRestoreFutures.size() - 1; i >= 0; --i)
            if (queueRestoreFutures.at(i).isFinished()) queueRestoreFutures.removeAt(i);
        queueRestoreFutures.append(QtConcurrent::run(this, &MainWindow::Table_Read_Saved_Table_Filelist,
                                                    Table_FileList_ini, generation));
    }
    else
    {
        QMessageBox *MSG_FileList404 = new QMessageBox();
        MSG_FileList404->setWindowTitle(tr("Error"));
        MSG_FileList404->setText(tr("Target files list doesn't exist!"));
        MSG_FileList404->setIcon(QMessageBox::Warning);
        MSG_FileList404->setModal(true);
        MSG_FileList404->show();
    }
}

void MainWindow::on_Ext_image_editingFinished()
{
    QString ext_image_str = ui->Ext_image->text();
    ext_image_str = ext_image_str.trimmed().replace("：",":").remove(" ").remove("　").replace(":gif:",":");
    ui->Ext_image->setText(ext_image_str);
}

void MainWindow::on_Ext_video_editingFinished()
{
    QString ext_video_str = ui->Ext_video->text();
    ext_video_str = ext_video_str.trimmed().replace("：",":").remove(" ").remove("　").replace(":gif:",":");
    ui->Ext_video->setText(ext_video_str);
}

void MainWindow::on_checkBox_AutoSaveSettings_clicked()
{
    const QString settings_ini = Settings_FilePath();
    if(QFile::exists(settings_ini))
    {
        QSettings *configIniWrite = new QSettings(settings_ini, QSettings::IniFormat);
        configIniWrite->setValue("/settings/AutoSaveSettings", ui->checkBox_AutoSaveSettings->isChecked());
    }
}

void MainWindow::on_pushButton_about_clicked()
{
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("About"));
    QString line1 = "Waifu2x-Extension-GUI\n\n";
    QString line2 = VERSION+"\n\n";
    QString line3 = "Github: https://github.com/AaronFeng753/Waifu2x-Extension-GUI\n\n";
    QString line4 = "Waifu2x-Extension-GUI is licensed under the\n";
    QString line5 = "GNU Affero General Public License v3.0\n\n";
    QString line6 = "Copyright (C) 2021 Aaron Feng. All rights reserved.\n\n";
    QString line7 = "The program is provided AS IS with NO WARRANTY OF ANY KIND, INCLUDING THE WARRANTY OF DESIGN, MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE.\n\n";
    QString line8 = "Icons made by : Freepik & Icongeek26 & Roundicons From Flaticon(https://www.flaticon.com/)";
    MSG->setText(line1+line2+line3+line4+line5+line6+line7+line8);
    MSG->setModal(false);
    MSG->show();
}

void MainWindow::on_comboBox_AspectRatio_custRes_currentIndexChanged(int)
{
    int CurrentIndex = ui->comboBox_AspectRatio_custRes->currentIndex();
    switch(CurrentIndex)
    {
        case 0:
            {
                CustRes_AspectRatioMode = Qt::IgnoreAspectRatio;
                break;
            }
        case 1:
            {
                CustRes_AspectRatioMode = Qt::KeepAspectRatio;
                break;
            }
        case 2:
            {
                CustRes_AspectRatioMode = Qt::KeepAspectRatioByExpanding;
                break;
            }
    }
}

void MainWindow::on_checkBox_AlwaysHideSettings_stateChanged(int)
{
    if(ui->checkBox_AlwaysHideSettings->isChecked())
    {
        ui->groupBox_Setting->setVisible(0);
        ui->pushButton_HideSettings->setText(tr("Show settings"));
        isSettingsHide=true;
    }
}

void MainWindow::on_pushButton_Save_GlobalFontSize_clicked()
{
    const QString settings_ini = Settings_FilePath();
    QSettings *configIniWrite = new QSettings(settings_ini, QSettings::IniFormat);
    configIniWrite->setValue("/settings/GlobalFontSize", ui->spinBox_GlobalFontSize->value());
    //=========
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Notification"));
    MSG->setText(tr("Custom Font Settings saved successfully.\n\nRestart the software to take effect."));
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
}
/*
==================================================================================================
                                      浏览与添加文本
==================================================================================================
*/
void MainWindow::on_pushButton_BrowserFile_clicked()
{
    if (inputDiscoveryActive) {
        emit Send_TextBrowser_NewMessage(tr("A file scan is already in progress."));
        return;
    }
    QString Last_browsed_path = Current_Path+"/LastBrowsedPath_W2xEX.ini";
    //======== 生成 扩展名过滤 字符串 =========
    QStringList nameFilters;
    nameFilters.append("*.gif");
    nameFilters.append("*.apng");
    QString Ext_image_str = ui->Ext_image->text();
    QStringList nameFilters_image = Ext_image_str.split(":");
    nameFilters_image.removeAll("gif");
    nameFilters_image.removeAll("apng");
    for(int i = 0; i < nameFilters_image.size(); ++i)
    {
        QString tmp = nameFilters_image.at(i).trimmed();
        if(tmp=="")continue;
        tmp = "*." + tmp;
        nameFilters.append(tmp);
    }
    QString Ext_video_str = ui->Ext_video->text();
    QStringList nameFilters_video = Ext_video_str.split(":");
    nameFilters_video.removeAll("gif");
    nameFilters_video.removeAll("apng");
    for(int i = 0; i < nameFilters_video.size(); ++i)
    {
        QString tmp = nameFilters_video.at(i).trimmed();
        if(tmp=="")continue;
        tmp = "*." + tmp;
        nameFilters.append(tmp);
    }
    QString nameFilters_QString = "";
    for(int i = 0; i < nameFilters.size(); ++i)
    {
        QString tmp = nameFilters.at(i).trimmed();
        nameFilters_QString = nameFilters_QString +" "+ tmp;
    }
    //=====================================================
    QString BrowserStartPath = "";//浏览文件时的起始文件夹
    //=========== 读取上一次浏览的文件夹 ===========================
    if(QFile::exists(Last_browsed_path))
    {
        QSettings *configIniRead = new QSettings(Last_browsed_path, QSettings::IniFormat);
        configIniRead->setIniCodec(QTextCodec::codecForName("UTF-8"));
        BrowserStartPath = configIniRead->value("/Path").toString();
        if(!QFile::exists(BrowserStartPath))BrowserStartPath = "";
    }
    //===========================================================
    QFileDialog fileDialog(this);
    fileDialog.setOption(QFileDialog::DontUseNativeDialog);
    fileDialog.setWindowTitle(tr("Select files @Waifu2x-Extension-GUI"));
    fileDialog.setDirectory(BrowserStartPath);
    fileDialog.setNameFilter(tr("All file(") + nameFilters_QString + ")");
    fileDialog.setFileMode(QFileDialog::ExistingFiles);
    if (fileDialog.exec() != QDialog::Accepted)
    {
        return;
    }
    QStringList Input_path_List = fileDialog.selectedFiles();
    if(Input_path_List.isEmpty())
    {
        return;
    }
    //================== 记住上一次浏览的文件夹 =======================
    QFile::remove(Last_browsed_path);
    QSettings *configIniWrite = new QSettings(Last_browsed_path, QSettings::IniFormat);
    configIniWrite->setIniCodec(QTextCodec::codecForName("UTF-8"));
    configIniWrite->setValue("/Warning/EN", "Do not modify this file! It may cause the program to crash! If problems occur after the modification, delete this file and restart the program.");
    QFileInfo lastPath(Input_path_List.at(0));
    QString folder_lastPath = file_getFolderPath(lastPath);
    configIniWrite->setValue("/Path", folder_lastPath);
    //===============================================================
    startInputDiscovery(Input_path_List, false);
}

void MainWindow::on_pushButton_BrowseOutputPath_clicked()
{
    QString startPath = ui->lineEdit_outputPath->text().trimmed();
    if (!QDir(startPath).exists())
    {
        startPath = Current_Path;
    }

    const QString selectedPath = QFileDialog::getExistingDirectory(
        this, tr("Select output folder"), startPath);
    if (!selectedPath.isEmpty())
    {
        ui->lineEdit_outputPath->setText(selectedPath);
    }
}
/*
读取 路径与添加文件
*/
void MainWindow::Read_Input_paths_BrowserFile(QStringList Input_path_List)
{
    startInputDiscovery(Input_path_List, false);
}
/*
打开wiki
*/
void MainWindow::on_pushButton_wiki_clicked()
{
    QDesktopServices::openUrl(QUrl("https://github.com/AIPBS/image2x-Extension-GUI/wiki"));
}

void MainWindow::on_pushButton_HideTextBro_clicked()
{
    if(ui->textBrowser->isVisible())
    {
        ui->splitter_TextBrowser->setVisible(0);
        ui->pushButton_HideTextBro->setText(tr("Show Text Browser"));
    }
    else
    {
        ui->splitter_TextBrowser->setVisible(1);
        ui->pushButton_HideTextBro->setText(tr("Hide Text Browser"));
    }
}

void MainWindow::on_checkBox_AlwaysHideTextBrowser_stateChanged(int)
{
    if(ui->checkBox_AlwaysHideTextBrowser->isChecked())
    {
        ui->splitter_TextBrowser->setVisible(0);
        ui->pushButton_HideTextBro->setText(tr("Show Text Browser"));
    }
}



void MainWindow::on_Ext_image_textChanged(const QString &)
{
    QString lower = ui->Ext_image->text().toLower();
    ui->Ext_image->setText(lower);
}

void MainWindow::on_Ext_video_textChanged(const QString &)
{
    QString lower = ui->Ext_video->text().toLower();
    ui->Ext_video->setText(lower);
}

void MainWindow::on_comboBox_model_vulkan_currentIndexChanged(int)
{
    if(ui->comboBox_model_vulkan->currentIndex()==0)
    {
        ui->comboBox_ImageStyle->setEnabled(1);
        ui->label_ImageStyle_W2xNCNNVulkan->setVisible(1);
        ui->comboBox_ImageStyle->setVisible(1);
        if(ui->comboBox_Engine_Image->currentIndex()!=0&&ui->comboBox_Engine_GIF->currentIndex()!=0&&ui->comboBox_Engine_Video->currentIndex()!=0)
        {
            ui->comboBox_ImageStyle->setEnabled(0);
            ui->label_ImageStyle_W2xNCNNVulkan->setVisible(0);
            ui->comboBox_ImageStyle->setVisible(0);
        }
    }
    if(ui->comboBox_model_vulkan->currentIndex()==1)
    {
        ui->comboBox_ImageStyle->setEnabled(0);
        ui->label_ImageStyle_W2xNCNNVulkan->setVisible(0);
        ui->comboBox_ImageStyle->setVisible(0);
    }
}

void MainWindow::on_comboBox_ImageStyle_currentIndexChanged(int)
{
    if(ui->comboBox_ImageStyle->currentIndex()==0)
    {
        ui->comboBox_model_vulkan->setEnabled(1);
    }
    if(ui->comboBox_ImageStyle->currentIndex()==1)
    {
        ui->comboBox_model_vulkan->setEnabled(0);
    }
}

void MainWindow::on_pushButton_ResetVideoSettings_clicked()
{
    ui->lineEdit_pixformat->setText("yuv420p");
    ui->lineEdit_encoder_vid->setText("libx264");
    ui->lineEdit_encoder_audio->setText("aac");
    ui->spinBox_bitrate_vid->setValue(6000);
    ui->spinBox_bitrate_audio->setValue(320);
    //====
    ui->spinBox_bitrate_vid_2mp4->setValue(2500);
    ui->spinBox_bitrate_audio_2mp4->setValue(320);
    ui->checkBox_acodec_copy_2mp4->setChecked(0);
    ui->checkBox_vcodec_copy_2mp4->setChecked(0);
    ui->spinBox_bitrate_vid_2mp4->setEnabled(1);
    ui->spinBox_bitrate_audio_2mp4->setEnabled(1);
    //====
    ui->lineEdit_ExCommand_2mp4->setText("");
    ui->lineEdit_ExCommand_output->setText("");
}

void MainWindow::on_lineEdit_encoder_vid_textChanged(const QString &)
{
    QString tmp = ui->lineEdit_encoder_vid->text().trimmed();
    ui->lineEdit_encoder_vid->setText(tmp);
}

void MainWindow::on_lineEdit_encoder_audio_textChanged(const QString &)
{
    QString tmp = ui->lineEdit_encoder_audio->text().trimmed();
    ui->lineEdit_encoder_audio->setText(tmp);
}

void MainWindow::on_lineEdit_pixformat_textChanged(const QString &)
{
    QString tmp = ui->lineEdit_pixformat->text().trimmed();
    ui->lineEdit_pixformat->setText(tmp);
}

void MainWindow::on_checkBox_vcodec_copy_2mp4_stateChanged(int)
{
    if(ui->checkBox_vcodec_copy_2mp4->isChecked())
    {
        ui->spinBox_bitrate_vid_2mp4->setEnabled(0);
    }
    else
    {
        ui->spinBox_bitrate_vid_2mp4->setEnabled(1);
    }
}

void MainWindow::on_checkBox_acodec_copy_2mp4_stateChanged(int)
{
    if(ui->checkBox_acodec_copy_2mp4->isChecked())
    {
        ui->spinBox_bitrate_audio_2mp4->setEnabled(0);
    }
    else
    {
        ui->spinBox_bitrate_audio_2mp4->setEnabled(1);
    }
}


void MainWindow::on_pushButton_encodersList_clicked()
{
    file_OpenFile(Current_Path+"/FFmpeg_Encoders_List_waifu2xEX.bat");
}

void MainWindow::Tip_FirstTimeStart()
{
    if (qEnvironmentVariableIsSet("IMAGE2X_AUTORUN_COMPATIBILITY_TEST")
        || qEnvironmentVariableIsSet("IMAGE2X_AUTORUN_STILL_IMAGE"))
    {
        return;
    }
    QString FirstTimeStart = Current_Path+"/FirstTimeStart";
    if(QFile::exists(FirstTimeStart))
    {
        isFirstTimeStart=false;
        return;
    }
    else
    {
#ifdef PLATFORM_LINUX
        if (!backendClient->runtimeSnapshotReady())
        {
            if (!firstRunWaitingForRuntime)
                emit Send_TextBrowser_NewMessage(tr("Waiting for runtime discovery before first-time setup."));
            firstRunWaitingForRuntime = true;
            return;
        }
#endif
        isFirstTimeStart=true;
        /*
          弹出语言选择对话框
        */
        // 言語を選んでください。 is intentionally omitted because Japanese is not a selectable language.
        QMessageBox Msg(QMessageBox::Question, QString("Choose your language"), QString("Choose your language.\n\n选择您的语言。"), QMessageBox::NoButton, this);
        Msg.setIcon(QMessageBox::Information);
        QAbstractButton *pYesBtn_English = Msg.addButton(QString("English"), QMessageBox::YesRole);
        QAbstractButton *pYesBtn_Chinese = Msg.addButton(QString("简体中文"), QMessageBox::YesRole);
        QAbstractButton *pYesBtn_TraditionalChinese = Msg.addButton(QString("繁體中文(由uimee翻譯)"), QMessageBox::YesRole);
        Msg.setStandardButtons(QMessageBox::Close);
        Msg.setEscapeButton(Msg.button(QMessageBox::Close));
        Msg.exec();
        if (Msg.clickedButton() == pYesBtn_English)ui->comboBox_language->setCurrentIndex(0);
        if (Msg.clickedButton() == pYesBtn_Chinese)ui->comboBox_language->setCurrentIndex(1);
         if (Msg.clickedButton() == pYesBtn_TraditionalChinese)ui->comboBox_language->setCurrentIndex(2);
         if (Msg.clickedButton() == Msg.button(QMessageBox::Close))ui->comboBox_language->setCurrentIndex(0);
         on_comboBox_language_currentIndexChanged(0);
         if (!showComponentDownloadDialog())
         {
             return;
         }
         //======
         file_generateMarkFile(FirstTimeStart,"");
        on_pushButton_clear_textbrowser_clicked();
        QMessageBox compatibilityPrompt(
            QMessageBox::Question,
            tr("Compatibility test"),
            tr("Would you like to run the compatibility test now?"),
            QMessageBox::Yes | QMessageBox::No,
            this);
        compatibilityPrompt.setDefaultButton(QMessageBox::No);
        if (compatibilityPrompt.exec() == QMessageBox::Yes)
        {
            on_pushButton_compatibilityTest_clicked();
        }
    }
}

void MainWindow::on_checkBox_DelOriginal_stateChanged(int)
{
    if(ui->checkBox_DelOriginal->isChecked())
    {
        QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setEnabled(1);
        ui->checkBox_ReplaceOriginalFile->setEnabled(0);
        ui->checkBox_ReplaceOriginalFile->setChecked(0);
    }
    else
    {
        QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setEnabled(0);
        checkBox_ReplaceOriginalFile_setEnabled_True_Self();
    }
}

void MainWindow::on_checkBox_FileList_Interactive_stateChanged(int)
{
    if(ui->checkBox_FileList_Interactive->isChecked())
    {
        ui->tableView_image->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
        ui->tableView_gif->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
        ui->tableView_video->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    }
    else
    {
        ui->tableView_image->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        ui->tableView_gif->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        ui->tableView_video->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    }
}

void MainWindow::on_checkBox_OutPath_isEnabled_stateChanged(int)
{
    if(ui->checkBox_OutPath_isEnabled->isChecked())
    {
        ui->lineEdit_outputPath->setEnabled(1);
        ui->pushButton_BrowseOutputPath->setEnabled(1);
        ui->checkBox_OutPath_KeepOriginalFileName->setEnabled(1);
        ui->checkBox_KeepParentFolder->setEnabled(1);
        ui->checkBox_OutPath_Overwrite->setEnabled(1);
        ui->checkBox_ReplaceOriginalFile->setEnabled(0);
        ui->checkBox_ReplaceOriginalFile->setChecked(0);
        ui->checkBox_AutoOpenOutputPath->setEnabled(1);
    }
    else
    {
        ui->lineEdit_outputPath->setEnabled(0);
        ui->pushButton_BrowseOutputPath->setEnabled(0);
        ui->checkBox_OutPath_KeepOriginalFileName->setEnabled(0);
        ui->checkBox_KeepParentFolder->setEnabled(0);
        ui->checkBox_OutPath_Overwrite->setEnabled(0);
        ui->checkBox_AutoOpenOutputPath->setEnabled(0);
        checkBox_ReplaceOriginalFile_setEnabled_True_Self();
    }
}

//强制重试
void MainWindow::on_pushButton_ForceRetry_clicked()
{
#ifdef PLATFORM_LINUX
    QString animationJob;
    {
        QMutexLocker lock(&animationRetryMutex);
        animationJob = animationRetryJob;
    }
    if (!animationJob.isEmpty()) {
        if (waifu2x_STOP || QProcess_stop || !isForceRetryEnabled) return;
        const QString id = QStringLiteral("animation-retry-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QJsonObject result = backendClient->runRequestBlocking({
            {"type", "animation_force_retry"}, {"id", id}, {"job_id", animationJob}}, 3000);
        if (result.value("id").toString() != id || !result.value("ok").toBool()
            || result.value("event").toString() != QStringLiteral("animation_force_retry")
            || !result.value("data").toObject().value("accepted").toBool()) {
            emit Send_TextBrowser_NewMessage(tr("Unable to confirm animation force retry."));
            return;
        }
        emit Send_TextBrowser_NewMessage(tr("Force retry."));
        return;
    }
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("queue_progress")},
        {QStringLiteral("id"), QStringLiteral("force-retry")},
        {QStringLiteral("action"), QStringLiteral("force_retry")},
        {QStringLiteral("enabled"), isForceRetryEnabled},
        {QStringLiteral("attempts"), ForceRetryCount}
    }, 3000);
    const QJsonObject retry = response.value(QStringLiteral("data")).toObject();
    if (!response.value(QStringLiteral("ok")).toBool()
        || !retry.value(QStringLiteral("allowed")).isBool()
        || !retry.value(QStringLiteral("attempts")).isDouble())
    {
        emit Send_TextBrowser_NewMessage(tr("Unable to plan forced retry: ")
            + retry.value(QStringLiteral("message")).toString());
        return;
    }
    if (!retry.value(QStringLiteral("allowed")).toBool())
#else
    if(isForceRetryEnabled==false)//处理视频和gif时禁用强制重试
#endif
    {
        emit Send_TextBrowser_NewMessage(tr("Force retry is disabled when processing Video or GIF."));
        return;
    }
    //==========
    ui->pushButton_ForceRetry->setEnabled(0);
    //========
#ifdef PLATFORM_LINUX
    ForceRetryCount = retry.value(QStringLiteral("attempts")).toInt();
    if (ui->comboBox_Engine_Image->currentIndex() == 2
        || ui->comboBox_Engine_Image->currentIndex() == 4
        || ui->comboBox_Engine_Image->currentIndex() == 6) {
        const QString requestId = QStringLiteral("srmd-retry-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QJsonObject result = backendClient->runRequestBlocking({
            {"type", "srmd_force_retry"}, {"id", requestId}}, 3000);
        ui->pushButton_ForceRetry->setEnabled(1);
        if (result.value("id").toString() != requestId || !result.value("ok").toBool()
            || result.value("event").toString() != QStringLiteral("srmd_force_retry")
            || !result.value("data").toObject().value("jobs").isDouble()) {
            emit Send_TextBrowser_NewMessage(tr("Unable to confirm the SRMD force retry: ")
                + result.value("data").toObject().value("message").toString());
            return;
        }
        emit Send_TextBrowser_NewMessage(tr("Force retry."));
        return;
    }
    if (ui->comboBox_Engine_Image->currentIndex() == 0) {
        const QString requestId = QStringLiteral("waifu-retry-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QJsonObject result = backendClient->runRequestBlocking({
            {"type", "waifu_force_retry"}, {"id", requestId}}, 3000);
        ui->pushButton_ForceRetry->setEnabled(1);
        if (result.value("id").toString() != requestId || !result.value("ok").toBool()
            || result.value("event").toString() != QStringLiteral("waifu_force_retry")
            || !result.value("data").toObject().value("jobs").isDouble()) {
            emit Send_TextBrowser_NewMessage(tr("Unable to confirm the Waifu force retry: ")
                + result.value("data").toObject().value("message").toString());
            return;
        }
        emit Send_TextBrowser_NewMessage(tr("Force retry."));
        return;
    }
    if (ui->comboBox_Engine_Image->currentIndex() == 5
        || ui->comboBox_Engine_Image->currentIndex() == 8) {
        const QString engine = ui->comboBox_Engine_Image->currentIndex() == 5
            ? QStringLiteral("realsr-ncnn-vulkan") : QStringLiteral("realcugan-ncnn-vulkan");
        const QString requestId = QStringLiteral("real-retry-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QJsonObject result = backendClient->runRequestBlocking({
            {"type", "real_image_force_retry"}, {"id", requestId}, {"engine", engine}}, 3000);
        ui->pushButton_ForceRetry->setEnabled(1);
        if (result.value("id").toString() != requestId || !result.value("ok").toBool()
            || result.value("event").toString() != QStringLiteral("real_image_force_retry")
            || !result.value("data").toObject().value("jobs").isDouble()) {
            emit Send_TextBrowser_NewMessage(tr("Unable to confirm the image force retry: ")
                + result.value("data").toObject().value("message").toString());
            return;
        }
        emit Send_TextBrowser_NewMessage(tr("Force retry."));
        return;
    }
    if (ui->comboBox_Engine_Image->currentIndex() == 7) {
        const QString requestId = QStringLiteral("realesrgan-retry-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QJsonObject result = backendClient->runRequestBlocking({
            {"type", "realesrgan_force_retry"}, {"id", requestId}}, 3000);
        ui->pushButton_ForceRetry->setEnabled(1);
        if (result.value("id").toString() != requestId || !result.value("ok").toBool()
            || result.value("event").toString() != QStringLiteral("realesrgan_force_retry")
            || !result.value("data").toObject().value("jobs").isDouble()) {
            emit Send_TextBrowser_NewMessage(tr("Unable to confirm the Real-ESRGAN force retry: ")
                + result.value("data").toObject().value("message").toString());
            return;
        }
        emit Send_TextBrowser_NewMessage(tr("Force retry."));
        return;
    }
    if (ui->comboBox_Engine_Image->currentIndex() == 1 || ui->comboBox_Engine_Image->currentIndex() == 3) {
        backendClient->forceRetryAnime4k();
        ui->pushButton_ForceRetry->setEnabled(1);
        emit Send_TextBrowser_NewMessage(tr("Force retry."));
        return;
    }
    QtConcurrent::run(this, &MainWindow::isForceRetryClicked_SetTrue_Block_Anime4k);
#else
    QtConcurrent::run(this, &MainWindow::isForceRetryClicked_SetTrue_Block_Anime4k);
    ForceRetryCount++;
#endif
    //========
    QProcess Close;
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq Anime4K_waifu2xEX.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq waifu2x-ncnn-vulkan_waifu2xEX.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq waifu2x-ncnn-vulkan-fp16p_waifu2xEX.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq waifu2x-converter-cpp_waifu2xEX.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq srmd-ncnn-vulkan_waifu2xEX.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq waifu2x-caffe_waifu2xEX.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
    StartProcessCommand(Close, "taskkill /f /t /fi \"imagename eq realsr-ncnn-vulkan_waifu2xEX.exe\"");
    Close.waitForStarted(10000);
    Close.waitForFinished(10000);
    //========
    emit Send_TextBrowser_NewMessage(tr("Force retry."));
    return;
}
//激活强制重试按钮
void MainWindow::SetEnable_pushButton_ForceRetry_self()
{
    ui->pushButton_ForceRetry->setEnabled(1);
    return;
}
void MainWindow::on_pushButton_PayPal_clicked()
{
    QDesktopServices::openUrl(QUrl("https://www.paypal.me/aaronfeng753"));
}
void MainWindow::on_checkBox_AudioDenoise_stateChanged(int)
{
    if(ui->checkBox_AudioDenoise->isChecked())
    {
        ui->doubleSpinBox_AudioDenoiseLevel->setEnabled(1);
    }
    else
    {
        ui->doubleSpinBox_AudioDenoiseLevel->setEnabled(0);
    }
}
void MainWindow::on_tabWidget_currentChanged(int)
{
    switch(ui->tabWidget->currentIndex() + 1)
    {
        case 0:
            {
                //tab 0
                ui->label_DonateQRCode->setVisible(1);
                ui->pushButton_PayPal->setVisible(1);
                ui->pushButton_Patreon->setVisible(1);
                ui->label_DonateText->setVisible(1);
                //tab 1
                ui->groupBox_Progress->setVisible(0);
                ui->splitter_2->setVisible(0);
                //tab 2
                ui->groupBox_Engine->setVisible(0);
                ui->groupBox_NumOfThreads->setVisible(0);
                //tab 3
                ui->groupBox_AudioDenoise->setVisible(0);
                ui->groupBox_video_settings->setVisible(0);
                ui->groupBox_FrameInterpolation->setVisible(0);
                //tab 4
                ui->groupBox_3->setVisible(0);
                ui->groupBox_8->setVisible(0);
                ui->groupBox_InputExt->setVisible(0);
                ui->groupBox_other_1->setVisible(0);
                //tab 5
                ui->groupBox_CompatibilityTestRes->setVisible(0);
                ui->pushButton_compatibilityTest->setVisible(0);
                break;
            }
        case 1:
            {
                //tab 0
                ui->label_DonateQRCode->setVisible(0);
                ui->pushButton_PayPal->setVisible(0);
                ui->pushButton_Patreon->setVisible(0);
                ui->label_DonateText->setVisible(0);
                //tab 1
                ui->groupBox_Progress->setVisible(1);
                ui->splitter_2->setVisible(1);
                if(isSettingsHide==false)
                {
                    ui->groupBox_Setting->setVisible(1);
                }
                //tab 2
                ui->groupBox_Engine->setVisible(0);
                ui->groupBox_NumOfThreads->setVisible(0);
                //tab 3
                ui->groupBox_AudioDenoise->setVisible(0);
                ui->groupBox_video_settings->setVisible(0);
                ui->groupBox_FrameInterpolation->setVisible(0);
                //tab 4
                ui->groupBox_3->setVisible(0);
                ui->groupBox_8->setVisible(0);
                ui->groupBox_InputExt->setVisible(0);
                ui->groupBox_other_1->setVisible(0);
                //tab 5
                ui->groupBox_CompatibilityTestRes->setVisible(0);
                ui->pushButton_compatibilityTest->setVisible(0);
                break;
            }
        case 2:
            {
                //tab 0
                ui->label_DonateQRCode->setVisible(0);
                ui->pushButton_PayPal->setVisible(0);
                ui->pushButton_Patreon->setVisible(0);
                ui->label_DonateText->setVisible(0);
                //tab 1
                ui->groupBox_Progress->setVisible(0);
                ui->splitter_2->setVisible(0);
                //tab 2
                ui->groupBox_Engine->setVisible(1);
                ui->groupBox_NumOfThreads->setVisible(1);
                //tab 3
                ui->groupBox_AudioDenoise->setVisible(0);
                ui->groupBox_video_settings->setVisible(0);
                ui->groupBox_FrameInterpolation->setVisible(0);
                //tab 4
                ui->groupBox_3->setVisible(0);
                ui->groupBox_8->setVisible(0);
                ui->groupBox_InputExt->setVisible(0);
                ui->groupBox_other_1->setVisible(0);
                //tab 5
                ui->groupBox_CompatibilityTestRes->setVisible(0);
                ui->pushButton_compatibilityTest->setVisible(0);
                break;
            }
        case 3:
            {
                //tab 0
                ui->label_DonateQRCode->setVisible(0);
                ui->pushButton_PayPal->setVisible(0);
                ui->pushButton_Patreon->setVisible(0);
                ui->label_DonateText->setVisible(0);
                //tab 1
                ui->groupBox_Progress->setVisible(0);
                ui->splitter_2->setVisible(0);
                //tab 2
                ui->groupBox_Engine->setVisible(0);
                ui->groupBox_NumOfThreads->setVisible(0);
                //tab 3
                ui->groupBox_AudioDenoise->setVisible(1);
                ui->groupBox_video_settings->setVisible(1);
                ui->groupBox_FrameInterpolation->setVisible(1);
                //tab 4
                ui->groupBox_3->setVisible(0);
                ui->groupBox_8->setVisible(0);
                ui->groupBox_InputExt->setVisible(0);
                ui->groupBox_other_1->setVisible(0);
                //tab 5
                ui->groupBox_CompatibilityTestRes->setVisible(0);
                ui->pushButton_compatibilityTest->setVisible(0);
                break;
            }
        case 4:
            {
                //tab 0
                ui->label_DonateQRCode->setVisible(0);
                ui->pushButton_PayPal->setVisible(0);
                ui->pushButton_Patreon->setVisible(0);
                ui->label_DonateText->setVisible(0);
                //tab 1
                ui->groupBox_Progress->setVisible(0);
                ui->splitter_2->setVisible(0);
                //tab 2
                ui->groupBox_Engine->setVisible(0);
                ui->groupBox_NumOfThreads->setVisible(0);
                //tab 3
                ui->groupBox_AudioDenoise->setVisible(0);
                ui->groupBox_video_settings->setVisible(0);
                ui->groupBox_FrameInterpolation->setVisible(0);
                //tab 4
                ui->groupBox_3->setVisible(1);
                ui->groupBox_8->setVisible(1);
                ui->groupBox_InputExt->setVisible(1);
                ui->groupBox_other_1->setVisible(1);
                //tab 5
                ui->groupBox_CompatibilityTestRes->setVisible(0);
                ui->pushButton_compatibilityTest->setVisible(0);
                break;
            }
        case 5:
            {
                //tab 0
                ui->label_DonateQRCode->setVisible(0);
                ui->pushButton_PayPal->setVisible(0);
                ui->pushButton_Patreon->setVisible(0);
                ui->label_DonateText->setVisible(0);
                //tab 1
                ui->groupBox_Progress->setVisible(0);
                ui->splitter_2->setVisible(0);
                //tab 2
                ui->groupBox_Engine->setVisible(0);
                ui->groupBox_NumOfThreads->setVisible(0);
                //tab 3
                ui->groupBox_AudioDenoise->setVisible(0);
                ui->groupBox_video_settings->setVisible(0);
                ui->groupBox_FrameInterpolation->setVisible(0);
                //tab 4
                ui->groupBox_3->setVisible(0);
                ui->groupBox_8->setVisible(0);
                ui->groupBox_InputExt->setVisible(0);
                ui->groupBox_other_1->setVisible(0);
                //tab 5
                ui->groupBox_CompatibilityTestRes->setVisible(0);
                ui->pushButton_compatibilityTest->setVisible(0);
                break;
            }
        case 6:
            {
                //tab 0
                ui->label_DonateQRCode->setVisible(0);
                ui->pushButton_PayPal->setVisible(0);
                ui->pushButton_Patreon->setVisible(0);
                ui->label_DonateText->setVisible(0);
                //tab 1
                ui->groupBox_Progress->setVisible(0);
                ui->splitter_2->setVisible(0);
                //tab 2
                ui->groupBox_Engine->setVisible(0);
                ui->groupBox_NumOfThreads->setVisible(0);
                //tab 3
                ui->groupBox_AudioDenoise->setVisible(0);
                ui->groupBox_video_settings->setVisible(0);
                ui->groupBox_FrameInterpolation->setVisible(0);
                //tab 4
                ui->groupBox_3->setVisible(0);
                ui->groupBox_8->setVisible(0);
                ui->groupBox_InputExt->setVisible(0);
                ui->groupBox_other_1->setVisible(0);
                //tab 6
                ui->groupBox_CompatibilityTestRes->setVisible(1);
                ui->pushButton_compatibilityTest->setVisible(1);
                break;
            }
        case 7:
            {
                break;
            }
    }
}
void MainWindow::on_checkBox_ProcessVideoBySegment_stateChanged(int)
{
    if(ui->checkBox_ProcessVideoBySegment->isChecked())
    {
        ui->label_SegmentDuration->setEnabled(1);
        ui->spinBox_SegmentDuration->setEnabled(1);
    }
    else
    {
        ui->label_SegmentDuration->setEnabled(0);
        ui->spinBox_SegmentDuration->setEnabled(0);
    }
}
void MainWindow::on_comboBox_version_Waifu2xNCNNVulkan_currentIndexChanged(int index)
{
#ifdef PLATFORM_LINUX
    RuntimeDependencies dependencies(Current_Path, backendClient);
    const QString directory = dependencies.engineDirectory(RuntimeEngine::Waifu2xNcnnVulkan);
    const QString executable = dependencies.executable(RuntimeEngine::Waifu2xNcnnVulkan);
    if (!directory.isEmpty() && !executable.isEmpty())
    {
        Waifu2x_ncnn_vulkan_FolderPath = directory;
        Waifu2x_ncnn_vulkan_ProgramPath = executable;
    }
    ui->checkBox_TTA_vulkan->setEnabled(true);
    Q_UNUSED(index);
    return;
#else
    switch (ui->comboBox_version_Waifu2xNCNNVulkan->currentIndex())
    {
        case 0:
            {
                Waifu2x_ncnn_vulkan_FolderPath = Current_Path + "/waifu2x-ncnn-vulkan";
                Waifu2x_ncnn_vulkan_ProgramPath = Waifu2x_ncnn_vulkan_FolderPath + "/waifu2x-ncnn-vulkan_waifu2xEX.exe";
                ui->checkBox_TTA_vulkan->setEnabled(1);
                return;
            }
        case 1:
            {
                Waifu2x_ncnn_vulkan_FolderPath = Current_Path + "/waifu2x-ncnn-vulkan";
                Waifu2x_ncnn_vulkan_ProgramPath = Waifu2x_ncnn_vulkan_FolderPath + "/waifu2x-ncnn-vulkan-fp16p_waifu2xEX.exe";
                ui->checkBox_TTA_vulkan->setEnabled(1);
                return;
            }
        case 2:
            {
                Waifu2x_ncnn_vulkan_FolderPath = Current_Path + "/waifu2x-ncnn-vulkan-old";
                Waifu2x_ncnn_vulkan_ProgramPath = Waifu2x_ncnn_vulkan_FolderPath + "/waifu2x-ncnn-vulkan_waifu2xEX.exe";
                ui->checkBox_TTA_vulkan->setEnabled(0);
                ui->checkBox_TTA_vulkan->setChecked(0);
                return;
            }
    }
#endif
}

QString MainWindow::SrmdCudaRuntimeGuidance() const
{
    const QString directory = backendClient
        ? backendClient->runtimeDirectory(QStringLiteral("srmd-cuda")) : QString();
    if (directory.isEmpty())
        return tr("SRMD-CUDA runtime discovery is unavailable. Refresh engine availability and try again.");
    const QDir root(directory);
    return tr("Place the Linux executable at:\n%1\n\n"
              "Or on WSL, place the Windows executables and DLLs in:\n%3\n\n"
              "Place the model files in:\n%2\n\n"
              "Use sr_x2.acc, sr_x3.acc or sr_x4.acc for denoising, and "
              "srnf_x2.acc, srnf_x3.acc or srnf_x4.acc when denoising is disabled, "
              "as needed for the selected scale. Make the executable executable. "
              "Compatible CUDA, cuDNN and any shared libraries used by your executable are required. "
              "Then select Refresh engine availability and choose [BETA] srmd-cuda.")
        .arg(root.filePath(QStringLiteral("sr-cuda")), root.filePath(QStringLiteral("model")),
             root.filePath(QStringLiteral("windows")));
}

QString MainWindow::EngineRuntimeGuidance(const QString &engine) const
{
    if (engine == "srmd-cuda") return SrmdCudaRuntimeGuidance();
    if (engine == "waifu2x-caffe")
        return tr("Use Install optional Caffe runtime on the Compatibility tab. Compatible CUDA and cuDNN libraries are required; a source build also needs the Caffe build dependencies.");
    if (engine == "anime4k" || engine == "waifu2x-converter")
        return tr("Use Install or update distributable components on the Compatibility tab.");
    return {};
}

bool MainWindow::ValidateRuntimeDependencies(bool validateVideo)
{
#ifdef PLATFORM_LINUX
    const QJsonObject gifSettings = GifEngineSettings::read(ui);
    bool unsupportedGif = false;
    bool scheduledGif = false;
    bool hasGif = false;
    bool hasApng = false;
    for (int row = 0; row < Table_model_gif->rowCount(); ++row)
    {
        if (validateVideo && !queuePhases[1].at(row).toObject().value(QStringLiteral("run")).toBool())
            continue;
        scheduledGif = true;
        const QStandardItem *item = Table_model_gif->item(row, 2);
        const QString extension = item ? QFileInfo(item->text()).suffix().toLower() : QString();
        if (extension == QStringLiteral("gif"))
            hasGif = true;
        else if (extension == QStringLiteral("apng"))
            hasApng = true;
        else
            unsupportedGif = true;
    }
    unsupportedGif = unsupportedGif || (scheduledGif && gifSettings.isEmpty());
    if (unsupportedGif)
    {
        const QString message = tr("The selected animation engine is unavailable on Linux.");
        emit Send_TextBrowser_NewMessage(message);
        QMessageBox::warning(this, tr("Unsupported Linux workload"), message);
        return false;
    }

    if (!backendClient->hasRuntimeRecords())
    {
        const QString message = tr(
            "The Rust runtime discovery service is not ready. Wait for runtime discovery to finish and try again.");
        emit Send_TextBrowser_NewMessage(message);
        QMessageBox::warning(this, tr("Runtime discovery unavailable"), message);
        return false;
    }

    if (scheduledGif)
    {
        const QString engine = gifSettings.value("engine").toString();
        const QString model = gifSettings.value("model").toString();
        if ((hasGif && !backendClient->hasCapability(QStringLiteral("process_gif")))
            || (hasApng && !backendClient->hasCapability(QStringLiteral("process_apng")))
            || !backendClient->runtimeAvailable(engine)
            || (engine != "realcugan-ncnn-vulkan" && engine != "waifu2x-converter" && engine != "anime4k" && engine != "waifu2x-caffe" && engine != "srmd-cuda"
                && (!backendClient->hasModelRecords() || !backendClient->modelAvailable(model))))
        {
            QString message = tr("The Rust animation backend, selected runtime or model is unavailable: %1 / %2").arg(engine, model);
            if (!backendClient->runtimeAvailable(engine)) {
                const QString guidance = EngineRuntimeGuidance(engine);
                if (!guidance.isEmpty()) message += "\n\n" + guidance;
            }
            emit Send_TextBrowser_NewMessage(message);
            QMessageBox::warning(this, tr("Linux runtime missing"), message);
            return false;
        }
    }
    if (validateVideo)
    {
        const bool interpolationOnly = ui->checkBox_FrameInterpolationOnly_Video->isChecked();
        if (ui->groupBox_FrameInterpolation->isChecked() || interpolationOnly)
        {
            const QJsonObject settings = Video_InterpolationSettings();
            const QString engine = settings.value("engine").toString();
            const QString model = settings.value("model").toString();
            const QString requestId = QStringLiteral("interpolation-runtime-preflight");
            const QJsonObject runtime = backendClient->runRequestBlocking({
                {"type", "interpolation_runtime"}, {"id", requestId},
                {"engine", engine}, {"model", model}
            }, 3000);
            if (!backendClient->hasCapability("process_video_interpolation")
                || runtime.value("id").toString() != requestId
                || !runtime.value("ok").toBool()
                || runtime.value("event").toString() != "interpolation_runtime")
            {
                QString message = tr("The Rust interpolation backend, selected runtime or model is unavailable: %1 / %2").arg(engine, model);
                const QString diagnostic = runtime.value("data").toObject().value("message").toString();
                if (!diagnostic.isEmpty()) message += "\n" + diagnostic;
                emit Send_TextBrowser_NewMessage(message);
                QMessageBox::warning(this, tr("Linux runtime missing"), message);
                return false;
            }
        }
        if (!interpolationOnly) {
        const int selected = ui->comboBox_Engine_Video->currentIndex();
        QString engine, model;
        switch (selected)
        {
        case 0:
            engine = QStringLiteral("waifu2x-ncnn-vulkan");
            model = ui->comboBox_model_vulkan->currentIndex() == 1
                ? QStringLiteral("waifu2x-cunet")
                : ui->comboBox_ImageStyle->currentIndex() == 0
                    ? QStringLiteral("waifu2x-upconv-anime")
                    : QStringLiteral("waifu2x-upconv-photo");
            break;
        case 1:
            engine = QStringLiteral("waifu2x-converter");
            model = QStringLiteral("models_rgb");
            break;
        case 2:
            engine = QStringLiteral("anime4k");
            model = QStringLiteral("anime4k");
            break;
        case 3:
            engine = QStringLiteral("srmd-ncnn-vulkan");
            model = QStringLiteral("srmd");
            break;
         case 4:
             engine = QStringLiteral("waifu2x-caffe");
             model = QStringLiteral("caffe");
             break;
         case 5:
            engine = QStringLiteral("realsr-ncnn-vulkan");
            model = ui->comboBox_Model_RealsrNCNNVulkan->currentIndex() == 0
                ? QStringLiteral("realsr-df2k-jpeg") : QStringLiteral("realsr-df2k");
             break;
         case 6:
             engine = QStringLiteral("srmd-cuda");
             model = QStringLiteral("srmd-cuda");
             break;
        case 7:
            engine = QStringLiteral("realesrgan-ncnn-vulkan");
            model = ui->comboBox_ImageStyle_RealESRGAN->currentIndex() == 0
                ? ui->comboBox_Model_2D_RealESRGAN->currentText()
                : ui->comboBox_Model_3D_RealESRGAN->currentText();
            break;
        case 8:
            engine = QStringLiteral("realcugan-ncnn-vulkan");
            if (ui->comboBox_ModelVariant_RealCUGAN->currentIndex() >= 0
                && ui->comboBox_ModelVariant_RealCUGAN->currentIndex() <= 2)
                model = ui->comboBox_ModelVariant_RealCUGAN->currentText();
            break;
        default:
            break;
        }
        if (engine.isEmpty() || model.isEmpty())
        {
            const QString message = tr("The selected video engine or model is unavailable on Linux.");
            emit Send_TextBrowser_NewMessage(message);
            QMessageBox::warning(this, tr("Unsupported Linux workload"), message);
            return false;
        }
        const QString capability = selected == 0 || selected == 1 || selected == 2 || selected == 3 || selected == 4 || selected == 6
            ? QStringLiteral("video_upscale") : QStringLiteral("process_video_real");
        if (!backendClient->hasCapability(capability)
            || !backendClient->runtimeAvailable(engine)
            || (selected != 8 && selected != 1 && selected != 2 && selected != 4 && selected != 6 && (!backendClient->hasModelRecords()
                                  || !backendClient->modelAvailable(model))))
        {
            QString message = tr("The Rust video backend, selected runtime or model is unavailable: %1 / %2")
                .arg(engine, model);
            if (!backendClient->runtimeAvailable(engine)) {
                const QString guidance = EngineRuntimeGuidance(engine);
                if (!guidance.isEmpty()) message += "\n\n" + guidance;
            }
            emit Send_TextBrowser_NewMessage(message);
            QMessageBox::warning(this, tr("Linux runtime missing"), message);
            return false;
        }
        }
    }
    if (Table_model_image->rowCount() == 0)
        return true;

    bool hasStillImage = false;
    for (int row = 0; row < Table_model_image->rowCount(); ++row) {
        if (validateVideo && !queuePhases[0].at(row).toObject().value(QStringLiteral("run")).toBool())
            continue;
        const QStandardItem *item = Table_model_image->item(row, 2);
        if (!item) {
            hasStillImage = true;
            break;
        }
        const auto animated = APNG_isAnimatedPNG(row);
        if (!animated || !*animated) {
            hasStillImage = true;
            break;
        }
    }
    if (!hasStillImage)
        return true;

    const int imageEngine = ui->comboBox_Engine_Image->currentIndex();
    if (imageEngine == 1 || imageEngine == 3) {
        const QString engine = imageEngine == 1
            ? QStringLiteral("waifu2x-converter") : QStringLiteral("anime4k");
        if (backendClient->hasCapability(QStringLiteral("anime4k_still"))
            && backendClient->runtimeAvailable(engine))
            return true;
        QString message = tr("The selected Linux image runtime or backend is unavailable: %1").arg(engine);
        if (!backendClient->runtimeAvailable(engine))
            message += "\n\n" + EngineRuntimeGuidance(engine);
        emit Send_TextBrowser_NewMessage(message);
        QMessageBox::warning(this, tr("Linux runtime missing"), message);
        return false;
    }
    RuntimeEngine runtimeEngine = RuntimeEngine::Waifu2xNcnnVulkan;
    QString engineName;
    QString backendEngineName;
    QString modelRecordName;
    switch (imageEngine)
    {
        case 0:
            {
                runtimeEngine = RuntimeEngine::Waifu2xNcnnVulkan;
                backendEngineName = QStringLiteral("waifu2x-ncnn-vulkan");
                if (ui->comboBox_model_vulkan->currentIndex() == 1)
                {
                    modelRecordName = QStringLiteral("waifu2x-cunet");
                }
                else if (ui->comboBox_ImageStyle->currentIndex() == 0)
                {
                    modelRecordName = QStringLiteral("waifu2x-upconv-anime");
                }
                else
                {
                    modelRecordName = QStringLiteral("waifu2x-upconv-photo");
                }
                break;
            }
        case 2:
            runtimeEngine = RuntimeEngine::SrmdNcnnVulkan;
            backendEngineName = QStringLiteral("srmd-ncnn-vulkan");
            modelRecordName = QStringLiteral("srmd");
            engineName = QStringLiteral("srmd-ncnn-vulkan");
            break;
        case 4:
            backendEngineName = QStringLiteral("waifu2x-caffe");
            engineName = backendEngineName;
            break;
        case 5:
            runtimeEngine = RuntimeEngine::RealSrNcnnVulkan;
            backendEngineName = QStringLiteral("realsr-ncnn-vulkan");
            modelRecordName = ui->comboBox_Model_RealsrNCNNVulkan->currentIndex() == 0
                ? QStringLiteral("realsr-df2k-jpeg")
                : QStringLiteral("realsr-df2k");
            engineName = QStringLiteral("realsr-ncnn-vulkan");
            break;
        case 6:
            backendEngineName = QStringLiteral("srmd-cuda");
            engineName = backendEngineName;
            break;
        case 7:
            {
                runtimeEngine = RuntimeEngine::RealESRGANNcnnVulkan;
                backendEngineName = QStringLiteral("realesrgan-ncnn-vulkan");
                engineName = QStringLiteral("realesrgan-ncnn-vulkan");
                const QStringList animeModels = {
                    QStringLiteral("realesr-animevideov3-x2"),
                    QStringLiteral("realesr-animevideov3-x3"),
                    QStringLiteral("realesr-animevideov3-x4"),
                    QStringLiteral("realesrgan-x4plus-anime"),
                    QStringLiteral("RealESRGANv2-animevideo-xsx2"),
                    QStringLiteral("RealESRGANv2-animevideo-xsx4")};
                const QStringList photoModels = {
                    QStringLiteral("realesrgan-x4plus"),
                    QStringLiteral("realesr-general-x4v3"),
                    QStringLiteral("realesr-general-wdn-x4v3")};
                const bool anime = ui->comboBox_ImageStyle_RealESRGAN->currentIndex() == 0;
                const QStringList models = anime ? animeModels : photoModels;
                const int modelIndex = anime
                    ? ui->comboBox_Model_2D_RealESRGAN->currentIndex()
                    : ui->comboBox_Model_3D_RealESRGAN->currentIndex();
                if (modelIndex >= 0 && modelIndex < models.size())
                {
                    modelRecordName = models.at(modelIndex);
                }
                break;
            }
        case 8:
            runtimeEngine = RuntimeEngine::RealCUGANNcnnVulkan;
            backendEngineName = QStringLiteral("realcugan-ncnn-vulkan");
            engineName = QStringLiteral("realcugan-ncnn-vulkan");
            modelRecordName = QStringLiteral("realcugan-%1-up%2x-%3")
                .arg(ui->comboBox_ModelVariant_RealCUGAN->currentText().mid(7))
                .arg(qRound(ui->doubleSpinBox_ScaleRatio_image->value()))
                .arg(ui->comboBox_Denoise_RealCUGAN->currentText());
            break;
        default:
            {
                const QString message = tr(
                    "The selected image engine is not packaged for Linux yet.");
                emit Send_TextBrowser_NewMessage(message);
                QMessageBox::warning(this, tr("Unavailable Linux engine"), message);
                return false;
            }
    }

    QString message;
    const bool localEngine = imageEngine == 4 || imageEngine == 6;
    if (!localEngine && !backendClient->hasModelRecords())
    {
        message = tr("Rust model discovery is not ready. Wait for discovery to finish and try again.");
    }
    else if (!backendClient->runtimeAvailable(backendEngineName))
    {
        const QStringList missing = backendClient->runtimeMissing(backendEngineName);
        if (backendEngineName == QStringLiteral("waifu2x-ncnn-vulkan"))
        {
            const RuntimeDependencies dependencies(Current_Path, backendClient);
            message = tr(
                "The Linux waifu2x runtime is not installed. Run:\n%1\n\nMissing:\n%2")
                .arg(dependencies.installCommand(runtimeEngine),
                     missing.join(QStringLiteral("\n")));
        }
        else
        {
            message = tr("The Linux %1 runtime is missing:\n%2")
                .arg(engineName, missing.join(QStringLiteral("\n")));
            const QString guidance = EngineRuntimeGuidance(backendEngineName);
            if (!guidance.isEmpty()) message += "\n\n" + guidance;
        }
    }
    else if (!localEngine && !backendClient->modelAvailable(modelRecordName))
    {
        message = tr("The selected Linux model is unavailable: %1").arg(modelRecordName);
    }

    if (!message.isEmpty())
    {
        emit Send_TextBrowser_NewMessage(message);
        QMessageBox::warning(this, tr("Linux runtime missing"), message);
        return false;
    }
#else
    Q_UNUSED(validateVideo);
#endif

    return true;
}
#ifdef PLATFORM_LINUX
void MainWindow::LogEngineProgress(const QString &engineName, QProcess *process,
                                   const QString &outputPath, QElapsedTimer *timer)
{
    if (timer->elapsed() < 5000)
    {
        return;
    }

    const QFileInfo outputInfo(outputPath);
    std::fprintf(stderr,
                 "[image2x] engine still running: %s; pid=%lld; elapsed_ms=%lld; output_bytes=%lld\n",
                 qPrintable(engineName), static_cast<long long>(process->processId()),
                 static_cast<long long>(timer->elapsed()),
                 static_cast<long long>(outputInfo.size()));
    std::fflush(stderr);
    timer->restart();
}
#endif
void MainWindow::on_checkBox_EnablePreProcessing_Anime4k_stateChanged(int)
{
    if(ui->checkBox_EnablePreProcessing_Anime4k->isChecked())
    {
        ui->checkBox_MedianBlur_Pre_Anime4k->setEnabled(1);
        ui->checkBox_MeanBlur_Pre_Anime4k->setEnabled(1);
        ui->checkBox_CASSharping_Pre_Anime4k->setEnabled(1);
        ui->checkBox_GaussianBlurWeak_Pre_Anime4k->setEnabled(1);
        ui->checkBox_GaussianBlur_Pre_Anime4k->setEnabled(1);
        ui->checkBox_BilateralFilter_Pre_Anime4k->setEnabled(1);
        ui->checkBox_BilateralFilterFaster_Pre_Anime4k->setEnabled(1);
    }
    else
    {
        ui->checkBox_MedianBlur_Pre_Anime4k->setEnabled(0);
        ui->checkBox_MeanBlur_Pre_Anime4k->setEnabled(0);
        ui->checkBox_CASSharping_Pre_Anime4k->setEnabled(0);
        ui->checkBox_GaussianBlurWeak_Pre_Anime4k->setEnabled(0);
        ui->checkBox_GaussianBlur_Pre_Anime4k->setEnabled(0);
        ui->checkBox_BilateralFilter_Pre_Anime4k->setEnabled(0);
        ui->checkBox_BilateralFilterFaster_Pre_Anime4k->setEnabled(0);
    }
}
void MainWindow::on_checkBox_EnablePostProcessing_Anime4k_stateChanged(int)
{
    if(ui->checkBox_EnablePostProcessing_Anime4k->isChecked())
    {
        ui->checkBox_MedianBlur_Post_Anime4k->setEnabled(1);
        ui->checkBox_MeanBlur_Post_Anime4k->setEnabled(1);
        ui->checkBox_CASSharping_Post_Anime4k->setEnabled(1);
        ui->checkBox_GaussianBlurWeak_Post_Anime4k->setEnabled(1);
        ui->checkBox_GaussianBlur_Post_Anime4k->setEnabled(1);
        ui->checkBox_BilateralFilter_Post_Anime4k->setEnabled(1);
        ui->checkBox_BilateralFilterFaster_Post_Anime4k->setEnabled(1);
    }
    else
    {
        ui->checkBox_MedianBlur_Post_Anime4k->setEnabled(0);
        ui->checkBox_MeanBlur_Post_Anime4k->setEnabled(0);
        ui->checkBox_CASSharping_Post_Anime4k->setEnabled(0);
        ui->checkBox_GaussianBlurWeak_Post_Anime4k->setEnabled(0);
        ui->checkBox_GaussianBlur_Post_Anime4k->setEnabled(0);
        ui->checkBox_BilateralFilter_Post_Anime4k->setEnabled(0);
        ui->checkBox_BilateralFilterFaster_Post_Anime4k->setEnabled(0);
    }
}
void MainWindow::on_checkBox_SpecifyGPU_Anime4k_stateChanged(int)
{
    if(ui->checkBox_SpecifyGPU_Anime4k->isChecked())
    {
        ui->lineEdit_GPUs_Anime4k->setEnabled(1);
        ui->pushButton_ListGPUs_Anime4k->setEnabled(1);
        ui->pushButton_VerifyGPUsConfig_Anime4k->setEnabled(1);
    }
    else
    {
        ui->lineEdit_GPUs_Anime4k->setEnabled(0);
        ui->pushButton_ListGPUs_Anime4k->setEnabled(0);
        ui->pushButton_VerifyGPUsConfig_Anime4k->setEnabled(0);
    }
}
void MainWindow::on_checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_SRMD_NCNN_Vulkan_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_SRMD_CUDA_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Waifu2x_Converter_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Anime4k_CPU_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Anime4k_GPU_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_FFmpeg_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_FFprobe_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_ImageMagick_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Gifsicle_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_SoX_clicked()
{
}
void MainWindow::on_checkBox_GPUMode_Anime4K_stateChanged(int)
{
    if(ui->checkBox_GPUMode_Anime4K->isChecked())
    {
        ui->checkBox_SpecifyGPU_Anime4k->setEnabled(1);
        ui->comboBox_GPGPUModel_A4k->setEnabled(1);
        on_comboBox_GPGPUModel_A4k_currentIndexChanged(1);
    }
    else
    {
        ui->checkBox_SpecifyGPU_Anime4k->setEnabled(0);
        ui->checkBox_SpecifyGPU_Anime4k->setChecked(0);
        ui->comboBox_GPGPUModel_A4k->setEnabled(0);
        on_comboBox_GPGPUModel_A4k_currentIndexChanged(1);
    }
}
void MainWindow::on_checkBox_ShowInterPro_stateChanged(int)
{
    if(ui->checkBox_ShowInterPro->isChecked()==false)
    {
        CurrentFileProgress_ForceStop();
    }
}
void MainWindow::on_checkBox_isCompatible_Waifu2x_Caffe_CPU_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Waifu2x_Caffe_GPU_clicked()
{
}
void MainWindow::on_checkBox_isCompatible_Waifu2x_Caffe_cuDNN_clicked()
{
}
void MainWindow::on_pushButton_SplitSize_Add_Waifu2xCaffe_clicked()
{
    int VAL = ui->spinBox_SplitSize_Waifu2xCaffe->value()*2;
    if(VAL<=999999999)
    {
        ui->spinBox_SplitSize_Waifu2xCaffe->setValue(VAL);
    }
}
void MainWindow::on_pushButton_SplitSize_Minus_Waifu2xCaffe_clicked()
{
    int VAL = ui->spinBox_SplitSize_Waifu2xCaffe->value()/2;
    if(VAL>=2)
    {
        ui->spinBox_SplitSize_Waifu2xCaffe->setValue(VAL);
    }
}
void MainWindow::on_checkBox_isCompatible_Realsr_NCNN_Vulkan_clicked()
{
}
void MainWindow::on_checkBox_ACNet_Anime4K_stateChanged(int)
{
    if(ui->checkBox_ACNet_Anime4K->isChecked())
    {
        ui->checkBox_HDNMode_Anime4k->setEnabled(1);
        ui->groupBox_PostProcessing_Anime4k->setEnabled(0);
        ui->groupBox_PreProcessing_Anime4k->setEnabled(0);
        ui->doubleSpinBox_PushColorStrength_Anime4K->setEnabled(0);
        ui->doubleSpinBox_PushGradientStrength_Anime4K->setEnabled(0);
        ui->spinBox_Passes_Anime4K->setEnabled(0);
        ui->spinBox_PushColorCount_Anime4K->setEnabled(0);
    }
    else
    {
        ui->checkBox_HDNMode_Anime4k->setEnabled(0);
        on_checkBox_GPUMode_Anime4K_stateChanged(0);
        on_checkBox_SpecifyGPU_Anime4k_stateChanged(0);
        ui->groupBox_PostProcessing_Anime4k->setEnabled(1);
        ui->groupBox_PreProcessing_Anime4k->setEnabled(1);
        ui->doubleSpinBox_PushColorStrength_Anime4K->setEnabled(1);
        ui->doubleSpinBox_PushGradientStrength_Anime4K->setEnabled(1);
        ui->spinBox_Passes_Anime4K->setEnabled(1);
        ui->spinBox_PushColorCount_Anime4K->setEnabled(1);
    }
    DenoiseLevelSpinboxSetting_Anime4k();
}
void MainWindow::on_checkBox_HDNMode_Anime4k_stateChanged(int)
{
    DenoiseLevelSpinboxSetting_Anime4k();
}
/*
生成独立cmd文件来执行cmd命令
*/
void MainWindow::ExecuteCMD_batFile(QString cmd_str,bool requestAdmin)
{
    ExecuteCMD_batFile_QMutex.lock();
    QString cmd_commands = "@echo off\n "+cmd_str+"\n exit";
    Delay_msec_sleep(10);//延时防止文件名称碰撞
    file_mkDir(Current_Path+"/batFiles_tmp");
    QString Bat_path = Current_Path+"/batFiles_tmp/W2xEX_"+QDateTime::currentDateTime().toString("dhhmmsszzz")+".bat";
    //========
    QFile OpenFile_cmdFile(Bat_path);
    OpenFile_cmdFile.remove();
    if (OpenFile_cmdFile.open(QIODevice::ReadWrite | QIODevice::Text)) //QIODevice::ReadWrite支持读写
    {
        QTextStream stream(&OpenFile_cmdFile);
        stream << cmd_commands;
    }
    OpenFile_cmdFile.close();
    if(requestAdmin)
    {
#ifdef PLATFORM_WINDOWS
        ShellExecuteW(NULL, QString("runas").toStdWString().c_str(), QString(Bat_path).toStdWString().c_str(), QString(Bat_path).toStdWString().c_str(), NULL, 1);
#else
        QDesktopServices::openUrl(QUrl("file:"+QUrl::toPercentEncoding(Bat_path)));
#endif
    }
    else
    {
        QDesktopServices::openUrl(QUrl("file:"+QUrl::toPercentEncoding(Bat_path)));
    }
    //========
    ExecuteCMD_batFile_QMutex.unlock();
}
void MainWindow::Del_TempBatFile()
{
    file_DelDir(Current_Path+"/batFiles_tmp");
}
void MainWindow::comboBox_UpdateChannel_setCurrentIndex_self(int index)
{
    comboBox_UpdateChannel_setCurrentIndex_self_QMutex.lock();
    isClicked_comboBox_UpdateChannel=false;
    ui->comboBox_UpdateChannel->setCurrentIndex(index);
    isClicked_comboBox_UpdateChannel=true;
    comboBox_UpdateChannel_setCurrentIndex_self_QMutex.unlock();
}
void MainWindow::on_comboBox_UpdateChannel_currentIndexChanged(int)
{
    if(isClicked_comboBox_UpdateChannel && AutoUpdate.isRunning()==false)
    {
        AutoUpdate = QtConcurrent::run(this, &MainWindow::CheckUpadte_Auto);//自动检查更新线程
    }
}
void MainWindow::on_checkBox_ReplaceOriginalFile_stateChanged(int)
{
    if(ui->checkBox_ReplaceOriginalFile->isChecked())
    {
        ui->groupBox_OutPut->setEnabled(0);
        ui->checkBox_OutPath_isEnabled->setChecked(0);
        ui->checkBox_DelOriginal->setEnabled(0);
    }
    else
    {
        ui->groupBox_OutPut->setEnabled(1);
        ui->checkBox_DelOriginal->setEnabled(1);
    }
}
void MainWindow::checkBox_ReplaceOriginalFile_setEnabled_True_Self()
{
    if(ui->checkBox_DelOriginal->isChecked()==false && ui->checkBox_OutPath_isEnabled->isChecked()==false)
    {
        ui->checkBox_ReplaceOriginalFile->setEnabled(1);
    }
}
MainWindow::ReplacementResult MainWindow::ReplaceOriginalFile(QString original, QString output)
{
    if (!ui->checkBox_ReplaceOriginalFile->isChecked()) return ReplacementResult::NotRequested;
    if (!QFileInfo(output).isFile()) {
        emit Send_TextBrowser_NewMessage(tr("Replacement output is missing: ") + output);
        return ReplacementResult::Failed;
    }
    const QJsonObject response = backendClient->runDestructiveBlocking({
        {"type", "file_movement"}, {"id", "replace-original"}, {"action", "replace_original"},
        {"original", original}, {"output", output},
        {"trash", QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->isChecked()}
    }, 120000);
    if (!response.value("ok").toBool()
        || response.value("event").toString() != "file_movement") {
        emit Send_TextBrowser_NewMessage(tr("Unable to replace original file: ")
            + response.value("data").toObject().value("message").toString());
        return ReplacementResult::Failed;
    }
    return ReplacementResult::Replaced;
}
void MainWindow::on_checkBox_isCustFontEnable_stateChanged(int)
{
    if(ui->checkBox_isCustFontEnable->isChecked())
    {
        ui->pushButton_Save_GlobalFontSize->setEnabled(1);
        ui->spinBox_GlobalFontSize->setEnabled(1);
        ui->fontComboBox_CustFont->setEnabled(1);
    }
    else
    {
        ui->pushButton_Save_GlobalFontSize->setEnabled(0);
        ui->spinBox_GlobalFontSize->setEnabled(0);
        ui->fontComboBox_CustFont->setEnabled(0);
    }
}
void MainWindow::OutputSettingsArea_setEnabled(bool isEnabled)
{
    ui->scrollArea_outputPathSettings->setEnabled(isEnabled);
    ui->lineEdit_outputPath->setClearButtonEnabled(isEnabled);
    ui->pushButton_BrowseOutputPath->setEnabled(isEnabled && ui->checkBox_OutPath_isEnabled->isChecked());
    if(isEnabled==true)
    {
        ui->lineEdit_outputPath->setFocusPolicy(Qt::StrongFocus);
    }
    else
    {
        ui->lineEdit_outputPath->setFocusPolicy(Qt::NoFocus);
    }
}
//事件过滤器
bool MainWindow::eventFilter(QObject *target, QEvent *event)
{
    if (event->type() == QEvent::Show)
    {
        QMessageBox *messageBox = qobject_cast<QMessageBox *>(target);
        if (messageBox != nullptr && messageBox->parentWidget() == nullptr && isVisible())
        {
            messageBox->move(frameGeometry().center() - messageBox->rect().center());
        }
    }
    //=============================
    //按下 Delete 移除文件列表里的文件
    //=============================
    if (target == ui->tableView_image || target == ui->tableView_gif || target == ui->tableView_video)
    {
        if (event->type() == QEvent::KeyPress)
        {
            QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
            if (keyEvent->key() == Qt::Key_Delete)
            {
                if(RemoveFile_FilesList_QAction_FileList->isEnabled())
                {
                    on_pushButton_RemoveItem_clicked();
                }
                return true;
            }
            if ((keyEvent->modifiers() == Qt::ControlModifier) && (keyEvent->key() == Qt::Key_A))
            {
                if(Apply_CustRes_QAction_FileList->isEnabled())
                {
                    EnableApply2All_CustRes=false;
                    on_pushButton_CustRes_apply_clicked();
                    EnableApply2All_CustRes=true;
                }
                return true;
            }
            if ((keyEvent->modifiers() == Qt::ControlModifier) && (keyEvent->key() == Qt::Key_C))
            {
                if(Cancel_CustRes_QAction_FileList->isEnabled())
                {
                    EnableApply2All_CustRes=false;
                    on_pushButton_CustRes_cancel_clicked();
                    EnableApply2All_CustRes=true;
                }
                return true;
            }
        }
    }
    //==============
    return false;
}
void MainWindow::on_pushButton_ResizeFilesListSplitter_clicked()
{
    ui->splitter_FilesList->setSizes(QList<int>() << 1 << 1 << 1);
}
void MainWindow::on_comboBox_GPGPUModel_A4k_currentIndexChanged(int)
{
    if(ui->comboBox_GPGPUModel_A4k->currentText().toLower().trimmed()=="opencl" && ui->checkBox_GPUMode_Anime4K->isChecked())
    {
        ui->spinBox_OpenCLCommandQueues_A4k->setEnabled(1);
        ui->checkBox_OpenCLParallelIO_A4k->setEnabled(1);
    }
    else
    {
        ui->spinBox_OpenCLCommandQueues_A4k->setEnabled(0);
        ui->checkBox_OpenCLParallelIO_A4k->setEnabled(0);
    }
}
void MainWindow::on_checkBox_DisableGPU_converter_stateChanged(int)
{
    if(ui->checkBox_DisableGPU_converter->isChecked())
    {
        ui->checkBox_MultiGPU_Waifu2xConverter->setChecked(0);
        ui->comboBox_TargetProcessor_converter->setEnabled(0);
        ui->comboBox_TargetProcessor_converter->setCurrentIndex(0);
        ui->checkBox_MultiGPU_Waifu2xConverter->setEnabled(0);
    }
    else
    {
        ui->comboBox_TargetProcessor_converter->setEnabled(1);
        ui->checkBox_MultiGPU_Waifu2xConverter->setEnabled(1);
    }
}
void MainWindow::on_groupBox_video_settings_clicked()
{
    if(ui->groupBox_video_settings->isChecked())
    {
        //======
        if(isCustomVideoSettingsClicked==true)
        {
            QMessageBox *MSG = new QMessageBox();
            MSG->setWindowTitle(tr("Warning"));
            MSG->setText(tr("Change Custom video settings might cause ERROR.\n\nMake sure you know what you are doing before change any settings."));
            MSG->setIcon(QMessageBox::Warning);
            MSG->setModal(true);
            MSG->show();
        }
        //======
        ui->groupBox_OutputVideoSettings->setEnabled(1);
        ui->groupBox_ToMp4VideoSettings->setEnabled(1);
        ui->pushButton_encodersList->setEnabled(1);
        ui->pushButton_ResetVideoSettings->setEnabled(1);
    }
    else
    {
        ui->groupBox_OutputVideoSettings->setEnabled(0);
        ui->groupBox_ToMp4VideoSettings->setEnabled(0);
        ui->pushButton_encodersList->setEnabled(0);
        ui->pushButton_ResetVideoSettings->setEnabled(0);
    }
}
void MainWindow::Set_checkBox_DisableResize_gif_Checked()
{
    emit Send_TextBrowser_NewMessage(tr("[Disable \"-resize\"] is automatically enabled to fix compatibility issue and improve performance."));
    ui->checkBox_DisableResize_gif->setChecked(true);
}

void MainWindow::on_pushButton_TurnOffScreen_clicked()
{
    if(TurnOffScreen_QF.isRunning() == true)return;
    TurnOffScreen_QF = QtConcurrent::run(this, &MainWindow::TurnOffScreen);//关闭显示器
}
/*
调用nircmd关闭显示器
*/
void MainWindow::TurnOffScreen()
{
    QProcess *OffScreen = new QProcess();
    StartProcessCommand(OffScreen, "\""+Current_Path+"/nircmd-x64/nircmd.exe\" monitor off");
    OffScreen->waitForStarted(5000);
    OffScreen->waitForFinished(5000);
    OffScreen->kill();
    return;
}
/*
禁用&启用 开始按钮
*/
void MainWindow::pushButton_Start_setEnabled_self(bool isEnabled)
{
    ui->pushButton_Start->setEnabled(isEnabled);
    Start_SystemTrayIcon->setEnabled(isEnabled);
    ui->pushButton_Start->setVisible(isEnabled);
}
/*
禁用&启用 暂停按钮
*/
void MainWindow::pushButton_Stop_setEnabled_self(bool isEnabled)
{
    ui->pushButton_Stop->setEnabled(isEnabled);
    Pause_SystemTrayIcon->setEnabled(isEnabled);
    ui->pushButton_Stop->setVisible(isEnabled);
}


void MainWindow::on_pushButton_MultipleOfFPS_VFI_MIN_clicked()
{
    int VAL = 2;
    if(ui->comboBox_Engine_VFI->currentIndex()==2)
    {
        VAL = ui->spinBox_MultipleOfFPS_VFI->value()-1;
    }
    else
    {
        VAL = ui->spinBox_MultipleOfFPS_VFI->value()/2;
    }
    if(VAL>=2)
    {
        ui->spinBox_MultipleOfFPS_VFI->setValue(VAL);
    }
}

void MainWindow::on_pushButton_MultipleOfFPS_VFI_ADD_clicked()
{
    int VAL = 2;
    if(ui->comboBox_Engine_VFI->currentIndex()==2)
    {
        VAL = ui->spinBox_MultipleOfFPS_VFI->value()+1;
    }
    else
    {
        VAL = ui->spinBox_MultipleOfFPS_VFI->value()*2;
    }
    if(VAL<=999999999)
    {
        ui->spinBox_MultipleOfFPS_VFI->setValue(VAL);
    }
}
