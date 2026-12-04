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
#include "engine_test_runner.h"
#include "runtime_dependencies.h"
#include "ui_routing.h"
#include <QDialog>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QSharedPointer>
#include <QProgressBar>
#include <QThread>
#include <QPushButton>
#include <QtMath>
#include <QVBoxLayout>

static QString incompleteSuiteReason(const QJsonObject &reason)
{
    const QString key = reason.value(QStringLiteral("key")).toString();
    if (key == QStringLiteral("missing_check"))
        return MainWindow::tr("Compatibility check not reported: %1").arg(reason.value(QStringLiteral("detail")).toString());
    if (key == QStringLiteral("model_mismatch"))
        return MainWindow::tr("Compatibility model results do not match the plan.");
    if (key == QStringLiteral("invalid_results"))
        return MainWindow::tr("Compatibility results are incomplete or invalid.");
    return MainWindow::tr("Compatibility suite did not complete.");
}

static QString suiteFailure(const QJsonObject &event)
{
    const QString detail = event.value(QStringLiteral("detail")).toString();
    if (!detail.isEmpty())
        qWarning() << "Compatibility suite diagnostic:" << detail;
    return event.value(QStringLiteral("key")).toString() == QStringLiteral("cancelled")
        ? MainWindow::tr("Compatibility suite was cancelled.")
        : MainWindow::tr("Compatibility suite failed. See the diagnostic log for details.");
}

#ifdef PLATFORM_LINUX
static QString compatibilityState(const QString &state)
{
    if (state == QStringLiteral("pass")) return MainWindow::tr("pass");
    if (state == QStringLiteral("fail")) return MainWindow::tr("fail");
    return MainWindow::tr("not tested");
}

static QString compatibilityGuidance(const QJsonObject &policy, bool details = false)
{
    const QString code = policy.value(QStringLiteral("code")).toString();
    if (code == QStringLiteral("apng_installed"))
        return details ? MainWindow::tr("The installed APNG tools failed their functional check.")
                       : MainWindow::tr("The installed APNG tools did not pass their functional check.");
    if (code == QStringLiteral("apng_missing"))
        return MainWindow::tr("Install packages 'apngasm' and 'apngdis' with your package manager.");
    const QString package = policy.value(QStringLiteral("package")).toString();
    return code == QStringLiteral("package_installed")
        ? (details ? MainWindow::tr("The installed package '%1' failed its functional check.")
                   : MainWindow::tr("The installed '%1' package did not pass its functional check.")).arg(package)
        : MainWindow::tr("Install package '%1' with your package manager.").arg(package);
}

static QString compatibilityAdvice(const QJsonObject &row, bool details = false)
{
    const QString code = row.value(QStringLiteral("code")).toString();
    if (code == QStringLiteral("utility"))
        return compatibilityGuidance(row.value(QStringLiteral("policy")).toObject(), details);
    if (code == QStringLiteral("bundled_runtime"))
        return MainWindow::tr("Install the Linux runtime supplied with this application.");
    if (code == QStringLiteral("legacy_runtime"))
        return details ? MainWindow::tr("No separate Linux runtime is bundled; use Latest.")
                       : MainWindow::tr("No separate Linux runtime is bundled; use the Latest option.");
    if (code == QStringLiteral("cuda_runtime"))
        return MainWindow::tr("This requires an upstream CUDA runtime; it is not an apt package.");
    if (code == QStringLiteral("rtx_driver"))
        return details ? MainWindow::tr("Install compatible NVIDIA driver support.")
                       : MainWindow::tr("This requires NVIDIA driver support; it is not an app package.");
    if (code == QStringLiteral("nvidia_sdk"))
        return details ? MainWindow::tr("Install the NVIDIA Video Effects SDK.")
                       : MainWindow::tr("This requires the NVIDIA Video Effects SDK; it is not an apt package.");
    if (code == QStringLiteral("no_runtime"))
        return MainWindow::tr("No Linux runtime is bundled for this option.");
    if (code == QStringLiteral("realsr_runtime")) return MainWindow::tr("Install the RealSR Linux runtime and models.");
    if (code == QStringLiteral("rife_runtime")) return MainWindow::tr("Install the RIFE Linux runtime and models.");
    if (code == QStringLiteral("cain_runtime")) return MainWindow::tr("Install the CAIN Linux runtime and models.");
    if (code == QStringLiteral("dain_runtime")) return MainWindow::tr("Install the DAIN Linux runtime and models.");
    if (code == QStringLiteral("realesrgan_runtime")) return MainWindow::tr("Install the Real-ESRGAN Linux runtime and models.");
    if (code == QStringLiteral("realcugan_runtime")) return MainWindow::tr("Install the Real-CUGAN Linux runtime and models.");
    if (code == QStringLiteral("ifrnet_runtime")) return MainWindow::tr("Install the IFRNet Linux runtime and models.");
    return QString();
}

static QString compatibilityReportRow(const QJsonObject &row)
{
    const QString kind = row.value(QStringLiteral("kind")).toString();
    const QString name = row.value(QStringLiteral("name")).toString();
    const QString status = row.value(QStringLiteral("status")).toString();
    if (kind == QStringLiteral("summary_heading")) return MainWindow::tr("Compatibility test results summary:");
    if (kind == QStringLiteral("details_heading")) return MainWindow::tr("Compatibility Test Results");
    if (kind == QStringLiteral("blank")) return QString();
    if (kind == QStringLiteral("advice"))
        return MainWindow::tr("  Action: %1").arg(compatibilityAdvice(row, true));
    const bool summary = kind == QStringLiteral("summary") || kind == QStringLiteral("summary_cpu");
    const QString translated = status == QStringLiteral("not_tested")
        ? MainWindow::tr("Not tested")
        : status == QStringLiteral("yes")
            ? (summary ? MainWindow::tr("Yes") : MainWindow::tr("Compatible"))
            : (summary ? MainWindow::tr("No") : MainWindow::tr("Not compatible"));
    if (kind == QStringLiteral("gpu")) return MainWindow::tr("%1 (GPU): %2").arg(name, translated);
    if (kind == QStringLiteral("cpu") || kind == QStringLiteral("summary_cpu"))
        return MainWindow::tr("%1 (CPU): %2").arg(name, translated);
    return MainWindow::tr("%1: %2").arg(name, translated);
}
#endif

void MainWindow::InitializeCompatibilityCpuCheckboxes()
{
    const auto findPosition = [this](QWidget *widget, int &row, int &column,
                                     int &rowSpan, int &columnSpan) {
        for (int index = 0; index < ui->gridLayout_20->count(); ++index)
        {
            QLayoutItem *item = ui->gridLayout_20->itemAt(index);
            if (item->widget() != widget)
            {
                continue;
            }
            ui->gridLayout_20->getItemPosition(index, &row, &column, &rowSpan, &columnSpan);
            return true;
        }
        return false;
    };
    const auto pairCheckboxes = [this, &findPosition](QCheckBox *gpuCheckbox,
                                                      QCheckBox *cpuCheckbox) {
        if (gpuCheckbox == nullptr)
        {
            return;
        }
        int row = 0;
        int column = 0;
        int rowSpan = 1;
        int columnSpan = 1;
        if (!findPosition(gpuCheckbox, row, column, rowSpan, columnSpan))
        {
            return;
        }

        const QString gpuText = gpuCheckbox->text();
        ui->gridLayout_20->removeWidget(gpuCheckbox);
        if (cpuCheckbox == nullptr)
        {
            cpuCheckbox = new QCheckBox(ui->groupBox_CompatibilityTestRes);
        }
        else
        {
            ui->gridLayout_20->removeWidget(cpuCheckbox);
        }
        QWidget *container = new QWidget(ui->groupBox_CompatibilityTestRes);
        QHBoxLayout *layout = new QHBoxLayout(container);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);
        gpuCheckbox->setText(QStringLiteral("GPU: ") + gpuText);
        layout->addWidget(gpuCheckbox);
        cpuCheckbox->setParent(container);
        cpuCheckbox->setText(QStringLiteral("CPU"));
        cpuCheckbox->setFocusPolicy(Qt::NoFocus);
        cpuCheckbox->setToolTip(QStringLiteral("CPU fallback for ") + gpuText);
        cpuCheckbox->setStyleSheet(QStringLiteral("QCheckBox:disabled { color: rgb(140, 140, 140); }"));
        layout->addWidget(cpuCheckbox);
        ui->gridLayout_20->addWidget(container, row, column, rowSpan, columnSpan);
        CompatibilityCpuCheckboxes.insert(gpuCheckbox, cpuCheckbox);
    };

    pairCheckboxes(ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_SRMD_NCNN_Vulkan, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_Anime4k_GPU, ui->checkBox_isCompatible_Anime4k_CPU);
    pairCheckboxes(ui->checkBox_isCompatible_SRMD_CUDA, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_Waifu2x_Converter, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_Waifu2x_Caffe_GPU, ui->checkBox_isCompatible_Waifu2x_Caffe_CPU);
    pairCheckboxes(ui->checkBox_isCompatible_Waifu2x_Caffe_cuDNN, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_Realsr_NCNN_Vulkan, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_RealESRGAN, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_RealCUGAN, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_RifeNcnnVulkan, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_CainNcnnVulkan, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_DainNcnnVulkan, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_IFRNetNcnnVulkan, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_RTXSuperRes, nullptr);
    pairCheckboxes(ui->checkBox_isCompatible_NvidiaMaxine, nullptr);
}

void MainWindow::InitializeProprietaryCompatibilityModels()
{
    ui->gridLayout_20->removeWidget(ui->label_CompatibilityProprietaryWeights);
    ui->label_CompatibilityProprietaryWeights->hide();

    proprietaryCompatibilityGroup = new QGroupBox(
        tr("Proprietary W2xEX models (optional)"), ui->groupBox_CompatibilityTestRes);
    proprietaryCompatibilityGroup->setEnabled(false);
    QVBoxLayout *groupLayout = new QVBoxLayout(proprietaryCompatibilityGroup);
    proprietaryCompatibilityStatus = new QLabel(
        tr("Checking for proprietary model files..."), proprietaryCompatibilityGroup);
    proprietaryCompatibilityStatus->setWordWrap(true);
    groupLayout->addWidget(proprietaryCompatibilityStatus);

    proprietaryCompatibilityLayout = new QGridLayout;
    groupLayout->addLayout(proprietaryCompatibilityLayout);
    proprietaryCompatibilityLayout->setColumnStretch(0, 1);
    proprietaryCompatibilityLayout->setColumnStretch(1, 1);
    proprietaryCompatibilityLayout->setColumnStretch(2, 1);
    ui->gridLayout_20->addWidget(proprietaryCompatibilityGroup, 7, 0, 1, 3);
}

void MainWindow::UpdateProprietaryModelAvailability(const QJsonObject &event)
{
    const QJsonObject policy = event.value(QStringLiteral("data")).toObject()
                                   .value(QStringLiteral("proprietary")).toObject();
    if (policy.isEmpty()) {
        qWarning() << "Proprietary model policy is unavailable.";
        return;
    }
    QSet<QString> present;
    const QJsonArray models = policy.value(QStringLiteral("models")).toArray();
    for (int index = 0; index < models.size(); ++index) {
        const QJsonValue value = models.at(index);
        const QJsonObject model = value.toObject();
        const QString name = model.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) continue;
        present.insert(name);
        QCheckBox *checkbox = proprietaryCompatibilityCheckboxes.value(name, nullptr);
        if (!checkbox) {
            checkbox = new QCheckBox(name, proprietaryCompatibilityGroup);
            checkbox->setFocusPolicy(Qt::NoFocus);
            checkbox->setToolTip(tr("Proprietary W2xEX model. It is tested only when its model files are installed."));
            proprietaryCompatibilityCheckboxes.insert(name, checkbox);
        }
        proprietaryCompatibilityLayout->addWidget(checkbox, index / 3, index % 3);
        const bool enabled = model.value(QStringLiteral("enabled")).toBool();
        if (!enabled) {
            checkbox->setChecked(false);
            checkbox->setProperty("compatibilityResult", QVariant());
            checkbox->setToolTip(tr("Proprietary W2xEX model. It is tested only when its model files are installed."));
        }
        checkbox->setEnabled(enabled);
    }
    for (auto it = proprietaryCompatibilityCheckboxes.begin(); it != proprietaryCompatibilityCheckboxes.end();) {
        if (present.contains(it.key())) { ++it; continue; }
        delete it.value();
        it = proprietaryCompatibilityCheckboxes.erase(it);
    }
    proprietaryCompatibilityPolicy = policy;
    proprietaryCompatibilityGroup->setEnabled(policy.value(QStringLiteral("group_enabled")).toBool());
    if (policy.value(QStringLiteral("status")).toString() != QStringLiteral("runtime_missing")
        && policy.value(QStringLiteral("status")).toString() != QStringLiteral("models_missing")
        && policy.value(QStringLiteral("status")).toString() != QStringLiteral("available")) {
        proprietaryCompatibilityGroup->setEnabled(false);
        qWarning() << "Invalid proprietary model policy status:" << policy.value(QStringLiteral("status")).toString();
    }
    RetranslateCompatibilityPresentation();
}

void MainWindow::RetranslateCompatibilityPresentation()
{
    for (auto it = CompatibilityCpuCheckboxes.cbegin(); it != CompatibilityCpuCheckboxes.cend(); ++it) {
        QCheckBox *gpu = it.key();
        QCheckBox *cpu = it.value();
        QString name = gpu->text();
        if (name.startsWith(QStringLiteral("GPU: "))) name.remove(0, 5);
        gpu->setText(QStringLiteral("GPU: ") + name);
        cpu->setText(QStringLiteral("CPU"));
        cpu->setToolTip(tr("CPU fallback for %1").arg(name));
    }
#ifdef PLATFORM_WINDOWS
    const QMap<QString, QCheckBox *> untestedWidgets = {
        {"realesrgan", ui->checkBox_isCompatible_RealESRGAN},
        {"realcugan", ui->checkBox_isCompatible_RealCUGAN},
        {"ifrnet", ui->checkBox_isCompatible_IFRNetNcnnVulkan},
        {"rtx", ui->checkBox_isCompatible_RTXSuperRes},
        {"maxine", ui->checkBox_isCompatible_NvidiaMaxine},
        {"apng", ui->checkBox_isCompatible_APNG}
    };
    for (auto it = untestedWidgets.cbegin(); it != untestedWidgets.cend(); ++it) {
        if (!compatibilityUntested.contains(it.key())) continue;
        if (!it.value()->text().endsWith(tr(" (not tested)")))
            it.value()->setText(it.value()->text() + tr(" (not tested)"));
        it.value()->setToolTip(tr("Not tested"));
        QCheckBox *cpu = CompatibilityCpuCheckboxes.value(it.value(), nullptr);
        if (cpu) cpu->setToolTip(tr("Not tested"));
    }
#endif
    if (proprietaryCompatibilityGroup && proprietaryCompatibilityStatus) {
        proprietaryCompatibilityGroup->setTitle(tr("Proprietary W2xEX models (optional)"));
        const QString status = proprietaryCompatibilityPolicy.value(QStringLiteral("status")).toString();
        if (status.isEmpty()) {
            proprietaryCompatibilityStatus->setText(tr("Checking for proprietary model files..."));
        } else if (status == QStringLiteral("runtime_missing")) {
            const RuntimeDependencies dependencies(Current_Path, backendClient);
            proprietaryCompatibilityStatus->setText(tr(
                "The proprietary model files may be present, but the Linux Real-ESRGAN runtime is missing. "
                "Install it with:\n%1")
                .arg(dependencies.installCommand(RuntimeEngine::RealESRGANNcnnVulkan)));
        } else if (status == QStringLiteral("models_missing")) {
            proprietaryCompatibilityStatus->setText(tr(
                "Proprietary model files are not downloaded. To enable these tests, run "
                "./scripts/download_non_free_models.sh --latest from the src directory."));
        } else if (status == QStringLiteral("available")) {
            proprietaryCompatibilityStatus->setText(tr(
                "Installed proprietary models available for testing: %1/%2."
                " Missing rows remain disabled.")
                .arg(proprietaryCompatibilityPolicy.value(QStringLiteral("available_count")).toInt())
                .arg(proprietaryCompatibilityPolicy.value(QStringLiteral("total_count")).toInt()));
        }
        for (QCheckBox *checkbox : proprietaryCompatibilityCheckboxes) {
#ifdef PLATFORM_LINUX
            const QVariant stored = checkbox->property("compatibilityResult");
            if (stored.isValid()) {
                const QJsonObject result = QJsonObject::fromVariantMap(stored.toMap());
                checkbox->setToolTip(tr("GPU: %1; CPU fallback: %2").arg(
                    compatibilityState(result.value(QStringLiteral("gpu_state")).toString()),
                    compatibilityState(result.value(QStringLiteral("cpu_state")).toString())));
                continue;
            }
#endif
            checkbox->setToolTip(tr("Proprietary W2xEX model. It is tested only when its model files are installed."));
        }
    }
#ifdef PLATFORM_LINUX
    for (QDialog *dialog : findChildren<QDialog *>(QStringLiteral("compatibilityResultsDialog"))) {
        dialog->setWindowTitle(tr("Compatibility Test Results"));
        QPlainTextEdit *text = dialog->findChild<QPlainTextEdit *>(QStringLiteral("compatibilityResultsText"));
        if (text) {
            QStringList lines;
            const QJsonArray rows = QJsonArray::fromVariantList(dialog->property("compatibilityRows").toList());
            for (const QJsonValue &row : rows) lines.append(compatibilityReportRow(row.toObject()));
            text->setPlainText(lines.join("\n"));
        }
        QPushButton *close = dialog->findChild<QPushButton *>(QStringLiteral("compatibilityResultsCloseButton"));
        if (close) close->setText(tr("Close"));
    }
#endif
}

void MainWindow::on_pushButton_compatibilityTest_clicked()
{
    ui->tab_Home->setEnabled(0);
    Start_SystemTrayIcon->setEnabled(0);
    ui->tab_EngineSettings->setEnabled(0);
    ui->tab_VideoSettings->setEnabled(0);
    ui->tab_AdditionalSettings->setEnabled(0);
    ui->pushButton_compatibilityTest->setEnabled(0);
    ui->tabWidget->setCurrentIndex(
        UiRouting::compatibilityTabIndex(ui->tabWidget, ui->tab_CompatibilityTest));
    ui->pushButton_compatibilityTest->setText(tr("Testing, please wait..."));
    Init_progressBar_CompatibilityTest();
    QtConcurrent::run(this, &MainWindow::Waifu2x_Compatibility_Test);
}

#ifdef PLATFORM_LINUX
static QJsonObject componentInventory(BackendClient *backend)
{
    if (!backend) return {};
    return backend->componentInventory();
}
#endif

void MainWindow::refreshComponentDownloadButtons()
{
#ifdef PLATFORM_LINUX
    const QJsonObject inventory = componentInventory(backendClient);
    const bool downloadRunning = componentDownloadRunning;
    ui->pushButton_InstallLinuxRuntime->setVisible(inventory.value(QStringLiteral("missing_distributable")).toBool());
    ui->pushButton_InstallLinuxRuntime->setEnabled(!downloadRunning && !inventory.isEmpty());
    ui->pushButton_DownloadProprietaryModels->setVisible(
        inventory.value(QStringLiteral("missing_proprietary")).toBool());
    ui->pushButton_DownloadProprietaryModels->setEnabled(!downloadRunning && !inventory.isEmpty());
#endif
}

void MainWindow::showComponentProgressDialog(ComponentDownloadMode mode)
{
#ifdef PLATFORM_LINUX
    if (componentDownloadDialog != nullptr || componentDownloadRunning)
    {
        return;
    }
    componentDownloadMode = mode;
    componentDownloadStartupDialog = false;
    QDialog *dialog = new QDialog(this);
    dialog->setWindowTitle(tr("Download components"));
    dialog->setWindowModality(Qt::ApplicationModal);
    dialog->setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
    QVBoxLayout *layout = new QVBoxLayout(dialog);
    componentDownloadStatus = new QLabel(dialog);
    componentDownloadStatus->setWordWrap(true);
    componentDownloadProgress = new QProgressBar(dialog);
    componentDownloadProgress->setTextVisible(true);
    QPushButton *closeButton = new QPushButton(tr("Close"), dialog);
    closeButton->setEnabled(false);
    layout->addWidget(componentDownloadStatus);
    layout->addWidget(componentDownloadProgress);
    layout->addWidget(closeButton);
    componentDownloadDialog = dialog;
    connect(closeButton, &QPushButton::clicked, dialog, &QDialog::accept);
    connect(dialog, &QDialog::finished, this, [this, dialog] {
        if (componentDownloadDialog == dialog)
        {
            componentDownloadDialog = nullptr;
            componentDownloadStatus = nullptr;
            componentDownloadProgress = nullptr;
        }
        dialog->deleteLater();
    });
    dialog->show();
    startComponentDownload(mode);
#else
    Q_UNUSED(mode)
#endif
}

bool MainWindow::showComponentDownloadDialog()
{
#ifdef PLATFORM_LINUX
    const QJsonObject inventory = componentInventory(backendClient);
    if (inventory.isEmpty())
    {
        QMessageBox::warning(this, tr("Component download failed"), tr("Unable to inspect components."));
        return false;
    }
    const bool missingDistributable = inventory.value(QStringLiteral("missing_distributable")).toBool();
    const bool missingProprietary = inventory.value(QStringLiteral("missing_proprietary")).toBool();
    if (!missingDistributable && !missingProprietary)
    {
        return true;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Download image2x components"));
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
    QVBoxLayout layout(&dialog);
    QLabel description(tr(
        "Choose which components to download. The distributable set contains public engines and models; the second option also downloads proprietary W2xEX models."), &dialog);
    description.setWordWrap(true);
    QProgressBar progress(&dialog);
    progress.setRange(0, 1);
    progress.setValue(0);
    QPushButton distributableButton(tr("Download distributable"), &dialog);
    QPushButton allButton(tr("Download distributable + non-free"), &dialog);
    layout.addWidget(&description);
    layout.addWidget(&progress);
    layout.addWidget(&distributableButton);
    layout.addWidget(&allButton);
    distributableButton.setEnabled(missingDistributable);
    allButton.setEnabled(missingDistributable || missingProprietary);
    componentDownloadDialog = &dialog;
    componentDownloadStatus = &description;
    componentDownloadProgress = &progress;
    componentDownloadStartupDialog = true;
    componentDownloadSucceeded = false;
    connect(&distributableButton, &QPushButton::clicked, &dialog, [this,
                                                                    &distributableButton,
                                                                    &allButton] {
        distributableButton.setEnabled(false);
        allButton.setEnabled(false);
        startComponentDownload(ComponentDownloadMode::Distributable);
    });
    connect(&allButton, &QPushButton::clicked, &dialog, [this,
                                                          &distributableButton,
                                                          &allButton] {
        distributableButton.setEnabled(false);
        allButton.setEnabled(false);
        startComponentDownload(ComponentDownloadMode::DistributableAndNonFree);
    });
    dialog.exec();
    componentDownloadDialog = nullptr;
    componentDownloadStatus = nullptr;
    componentDownloadProgress = nullptr;
    componentDownloadStartupDialog = false;
    return componentDownloadSucceeded;
#else
    return true;
#endif
}

void MainWindow::startComponentDownload(ComponentDownloadMode mode)
{
#ifdef PLATFORM_LINUX
    if (componentDownloadRunning)
    {
        return;
    }
    componentDownloadMode = mode;
    if (componentDownloadProgress != nullptr)
    {
        componentDownloadProgress->setRange(0, 0);
        componentDownloadProgress->setValue(0);
    }
    startComponentPhase(mode == ComponentDownloadMode::NonFree);
#else
    Q_UNUSED(mode)
#endif
}

void MainWindow::startComponentPhase(bool proprietary)
{
#ifdef PLATFORM_LINUX
    if (!backendClient || !backendClient->isConnected())
    {
        finishComponentDownload(false, tr("The component installer backend is unavailable."));
        return;
    }
    const RuntimeDependencies dependencies(Current_Path, backendClient);
    if (componentDownloadStatus != nullptr)
    {
        componentDownloadStatus->setText(proprietary
            ? tr("Downloading proprietary W2xEX models...")
            : tr("Downloading distributable engines and public models..."));
    }
    const QString mode = componentDownloadMode == ComponentDownloadMode::NonFree
        ? QStringLiteral("non-free")
        : componentDownloadMode == ComponentDownloadMode::DistributableAndNonFree
            ? QStringLiteral("all") : QStringLiteral("distributable");
    componentDownloadRunning = true;
    refreshComponentDownloadButtons();
    const QString jobId = QString::number(QRandomGenerator::global()->generate64());
    const QString startId = QStringLiteral("component-install-start-") + jobId;
    const QString pollId = QStringLiteral("component-install-poll-") + jobId;
    QTimer *poller = new QTimer(this);
    poller->setInterval(250);
    const auto lastReply = QSharedPointer<QElapsedTimer>::create();
    const auto statusTimeout = QSharedPointer<int>::create(30000);
    lastReply->start();
    connect(poller, &QTimer::timeout, this, [this, poller, pollId, jobId, lastReply, statusTimeout] {
        if (lastReply->elapsed() > *statusTimeout)
        {
            poller->stop();
            poller->deleteLater();
            finishComponentDownload(false, tr("The installer status is unavailable. The installation may still be running; check the components before retrying."));
            return;
        }
        if (backendClient->isConnected())
            backendClient->sendRequest({{QStringLiteral("type"), QStringLiteral("component_install_poll")},
                                        {QStringLiteral("id"), pollId},
                                        {QStringLiteral("job_id"), jobId}});
    });
    connect(backendClient, &BackendClient::eventReceived, poller, [this, poller, startId, pollId, lastReply, statusTimeout](const QJsonObject &response) {
        if (!componentDownloadRunning) return;
        const QString id = response.value(QStringLiteral("id")).toString();
        if (id != startId && id != pollId) return;
        lastReply->restart();
        if (!response.value(QStringLiteral("ok")).toBool())
        {
            const QString error = response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
            poller->deleteLater();
            finishComponentDownload(false, error);
            return;
        }
        const QJsonObject status = response.value(QStringLiteral("data")).toObject();
        const int interval = status.value(QStringLiteral("poll_after_ms")).toInt();
        const int timeout = status.value(QStringLiteral("status_timeout_ms")).toInt();
        if (interval > 0) poller->setInterval(interval);
        if (timeout > 0) *statusTimeout = timeout;
        if (id == startId)
        {
            return;
        }
        const QString phase = status.value(QStringLiteral("phase")).toString();
        if (componentDownloadStatus != nullptr && phase == QStringLiteral("non-free"))
            componentDownloadStatus->setText(tr("Downloading proprietary W2xEX models..."));
        else if (componentDownloadStatus != nullptr && phase == QStringLiteral("distributable"))
            componentDownloadStatus->setText(tr("Downloading distributable engines and public models..."));
        const int total = status.value(QStringLiteral("total")).toInt();
        if (componentDownloadProgress != nullptr && total > 0) {
            componentDownloadProgress->setRange(0, total);
            componentDownloadProgress->setValue(status.value(QStringLiteral("done")).toInt());
        }
        for (const QJsonValue &line : status.value(QStringLiteral("lines")).toArray())
            if (!line.toString().trimmed().isEmpty()) emit Send_TextBrowser_NewMessage(line.toString().trimmed());
        if (status.value(QStringLiteral("finished")).toBool())
        {
            poller->deleteLater();
            finishComponentDownload(status.value(QStringLiteral("success")).toBool(),
                                    status.value(QStringLiteral("error")).toString());
        }
    });
    backendClient->sendRequest({
        {QStringLiteral("type"), QStringLiteral("component_install_start")},
        {QStringLiteral("id"), startId},
        {QStringLiteral("job_id"), jobId},
        {QStringLiteral("application_directory"), Current_Path},
        {QStringLiteral("runtime_directory"), dependencies.runtimeDirectory()},
        {QStringLiteral("model_directory"), dependencies.proprietaryModelDirectory()},
        {QStringLiteral("mode"), mode}
    });
    poller->start();
#else
    Q_UNUSED(proprietary)
#endif
}

void MainWindow::finishComponentDownload(bool success, const QString &message)
{
#ifdef PLATFORM_LINUX
    componentDownloadRunning = false;
    componentDownloadSucceeded = success;
    if (success && componentDownloadProgress != nullptr)
    {
        componentDownloadProgress->setValue(componentDownloadProgress->maximum());
    }
    if (!success)
    {
        QMessageBox::warning(this, tr("Component download failed"), message);
    }
    else
    {
        backendClient->requestRuntimeSnapshot(Current_Path);
        backendClient->validateRuntime();
        backendClient->listModels();
    }
    refreshComponentDownloadButtons();
    if (componentDownloadDialog != nullptr)
    {
        componentDownloadDialog->done(success ? QDialog::Accepted : QDialog::Rejected);
    }
#else
    Q_UNUSED(success)
    Q_UNUSED(message)
#endif
}

void MainWindow::on_pushButton_InstallLinuxRuntime_clicked()
{
    showComponentProgressDialog(ComponentDownloadMode::Distributable);
}

void MainWindow::on_pushButton_DownloadProprietaryModels_clicked()
{
    showComponentProgressDialog(ComponentDownloadMode::NonFree);
}

int MainWindow::Waifu2x_Compatibility_Test()
{
#ifdef PLATFORM_LINUX
    emit Send_TextBrowser_NewMessage(tr("Compatibility test is ongoing, please wait."));

    const QString appDataDirectory = QStandardPaths::writableLocation(
        QStandardPaths::AppLocalDataLocation);
    const QString testDirectory = QDir(appDataDirectory).filePath("Compatibility_Test");
    const QMap<QString, QPair<bool *, bool *>> results = {
        {QStringLiteral("waifu"), {&isCompatible_Waifu2x_NCNN_Vulkan_NEW, &isCompatible_Waifu2x_NCNN_Vulkan_NEW_CPU}},
        {QStringLiteral("realsr"), {&isCompatible_Realsr_NCNN_Vulkan, &isCompatible_Realsr_NCNN_Vulkan_CPU}},
        {QStringLiteral("srmd"), {&isCompatible_SRMD_NCNN_Vulkan, &isCompatible_SRMD_NCNN_Vulkan_CPU}},
        {QStringLiteral("realesrgan"), {&isCompatible_RealESRGAN, &isCompatible_RealESRGAN_CPU}},
        {QStringLiteral("realcugan"), {&isCompatible_RealCUGAN, &isCompatible_RealCUGAN_CPU}},
        {QStringLiteral("rife"), {&isCompatible_RifeNcnnVulkan, &isCompatible_RifeNcnnVulkan_CPU}},
        {QStringLiteral("cain"), {&isCompatible_CainNcnnVulkan, &isCompatible_CainNcnnVulkan_CPU}},
        {QStringLiteral("dain"), {&isCompatible_DainNcnnVulkan, &isCompatible_DainNcnnVulkan_CPU}},
        {QStringLiteral("ifrnet"), {&isCompatible_IFRNetNcnnVulkan, &isCompatible_IFRNetNcnnVulkan_CPU}}
    };
    const QMap<QString, QPair<QString, bool *>> utilities = {
        {QStringLiteral("apng"), {QStringLiteral("APNG Tools"), &isCompatible_APNG}},
        {QStringLiteral("ffmpeg"), {QStringLiteral("FFmpeg"), &isCompatible_FFmpeg}},
        {QStringLiteral("ffprobe"), {QStringLiteral("FFprobe"), &isCompatible_FFprobe}},
        {QStringLiteral("imagemagick"), {QStringLiteral("ImageMagick"), &isCompatible_ImageMagick}},
        {QStringLiteral("gifsicle"), {QStringLiteral("Gifsicle"), &isCompatible_Gifsicle}},
        {QStringLiteral("sox"), {QStringLiteral("SoX"), &isCompatible_SoX}}
    };
    QJsonObject finalResults;
    QStringList summaryLines;
    QJsonArray resultRows;
    bool showGpuSupport = false;
    bool autoWaifu = false;
    QJsonObject pairPolicy;
    const QString suiteId = QString::number(QRandomGenerator::global()->generate64());
    const QJsonObject started = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("compatibility_suite_start")},
        {QStringLiteral("id"), QStringLiteral("compatibility-suite-start")},
            {QStringLiteral("suite_id"), suiteId},
        {QStringLiteral("application_directory"), Current_Path},
        {QStringLiteral("test_directory"), appDataDirectory.isEmpty() ? QString() : testDirectory}
    }, 30000);
    bool running = started.value(QStringLiteral("ok")).toBool();
    bool suiteSucceeded = running;
    if (!running)
        emit Send_TextBrowser_NewMessage(tr("Unable to start compatibility checks: %1").arg(
            started.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString()));
    while (running)
    {
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("compatibility_suite_poll")},
            {QStringLiteral("id"), QStringLiteral("compatibility-suite-poll")},
            {QStringLiteral("suite_id"), suiteId}
        }, 10000);
        if (!response.value(QStringLiteral("ok")).toBool()) {
            emit Send_TextBrowser_NewMessage(tr("Compatibility progress failed: %1").arg(
                response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString()));
            suiteSucceeded = false;
            break;
        }
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        showGpuSupport = data.value(QStringLiteral("show_gpu_support")).toBool();
        autoWaifu = data.value(QStringLiteral("auto_waifu")).toBool();
        pairPolicy = data.value(QStringLiteral("pair_policy")).toObject();
        const int done = data.value(QStringLiteral("done")).toInt();
        const int total = data.value(QStringLiteral("total")).toInt();
        QMetaObject::invokeMethod(this, [this, done, total]() {
            ui->progressBar_CompatibilityTest->setRange(0, total);
            ui->progressBar_CompatibilityTest->setValue(done);
        }, Qt::QueuedConnection);
        for (const QJsonValue &value : data.value(QStringLiteral("events")).toArray()) {
            const QJsonObject event = value.toObject();
            const QString kind = event.value(QStringLiteral("kind")).toString();
            const QString key = event.value(QStringLiteral("key")).toString();
            if (kind == QStringLiteral("starting")) {
                emit Send_TextBrowser_NewMessage(tr("Testing %1, please wait.").arg(event.value(QStringLiteral("name")).toString()));
            } else if (kind == QStringLiteral("unavailable")) {
                emit Send_TextBrowser_NewMessage(tr("Compatible with %1: No. Install the Linux runtime supplied with this application.")
                    .arg(event.value(QStringLiteral("name")).toString()));
            } else if (kind == QStringLiteral("error")) {
                emit Send_TextBrowser_NewMessage(suiteFailure(event));
                suiteSucceeded = false;
            } else if (kind == QStringLiteral("utility") && utilities.contains(key)) {
                const auto utility = utilities.value(key);
                const QJsonValue passed = event.value(QStringLiteral("passed"));
                QString diagnostic = event.value(QStringLiteral("diagnostic")).toString();
                if (event.value(QStringLiteral("guidance_applies")).toBool())
                    diagnostic = compatibilityGuidance(event.value(QStringLiteral("guidance_policy")).toObject());
                emit Send_TextBrowser_NewMessage(tr("Compatible with %1: %2. %3").arg(
                    utility.first, !passed.isBool() ? tr("Not tested") : passed.toBool() ? tr("Yes") : tr("No"), diagnostic));
            } else if (kind == QStringLiteral("engine")) {
                const QString name = event.value(QStringLiteral("name")).toString();
                const QJsonObject result = event.value(QStringLiteral("result")).toObject();
                const QJsonValue gpu = result.value(QStringLiteral("gpu_passed"));
                const QJsonValue cpu = result.value(QStringLiteral("cpu_passed"));
                QString gpuDiagnostic = result.value(QStringLiteral("gpu_diagnostic")).toString();
                if (result.value(QStringLiteral("gpu_diagnostic_code")).toString() == QStringLiteral("software_device"))
                    gpuDiagnostic = tr("Vulkan selected the software renderer '%1'. Install the hardware Vulkan driver for this machine with the system package manager, then run the test again.")
                        .arg(result.value(QStringLiteral("gpu_device_name")).toString());
                emit Send_TextBrowser_NewMessage(tr("Compatible with %1 (GPU): %2. %3").arg(
                    name, !gpu.isBool() ? tr("Not tested") : gpu.toBool() ? tr("Yes") : tr("No"), gpuDiagnostic));
                if (result.value(QStringLiteral("cpu_tested")).toBool())
                    emit Send_TextBrowser_NewMessage(tr("Compatible with %1 (CPU): %2. %3").arg(
                        name, !cpu.isBool() ? tr("Not tested") : cpu.toBool() ? tr("Yes") : tr("No"), result.value(QStringLiteral("cpu_diagnostic")).toString()));
            }
        }
        running = data.value(QStringLiteral("running")).toBool();
        if (!running && !data.value(QStringLiteral("complete")).toBool()) {
            if (suiteSucceeded) emit Send_TextBrowser_NewMessage(incompleteSuiteReason(
                data.value(QStringLiteral("incomplete_reason")).toObject()));
            suiteSucceeded = false;
        }
        if (running) QThread::msleep(data.value(QStringLiteral("poll_after_ms")).toInt(150));
        else {
            for (const QJsonValue &line : data.value(QStringLiteral("localized_summary")).toArray()) summaryLines.append(compatibilityReportRow(line.toObject()));
            resultRows = data.value(QStringLiteral("localized_details")).toArray();
            if (!data.value(QStringLiteral("final_results")).isObject()) suiteSucceeded = false;
            else finalResults = data.value(QStringLiteral("final_results")).toObject();
        }
    }
    if (!suiteSucceeded)
    {
        if (started.value(QStringLiteral("ok")).toBool())
            backendClient->runRequestBlocking({
                {QStringLiteral("type"), QStringLiteral("compatibility_suite_cancel")},
                {QStringLiteral("id"), QStringLiteral("compatibility-suite-cancel")},
            {QStringLiteral("suite_id"), suiteId}
            }, 3000);
        QMetaObject::invokeMethod(this, [this] {
            Finish_progressBar_CompatibilityTest();
            ui->tab_Home->setEnabled(true); Start_SystemTrayIcon->setEnabled(true);
            ui->tab_EngineSettings->setEnabled(true); ui->tab_VideoSettings->setEnabled(true);
            ui->tab_AdditionalSettings->setEnabled(true); ui->pushButton_compatibilityTest->setEnabled(true);
            ui->pushButton_compatibilityTest->setText(tr("Start compatibility test"));
        }, Qt::QueuedConnection);
        return 1;
    }
    const QJsonObject engineResults = finalResults.value(QStringLiteral("engines")).toObject();
    const QJsonObject utilityResults = finalResults.value(QStringLiteral("utilities")).toObject();
    const QJsonObject proprietarySnapshot = finalResults.value(QStringLiteral("proprietary")).toObject();
    const QJsonObject unsupportedSnapshot = finalResults.value(QStringLiteral("unsupported")).toObject();
    const QMap<QString, bool *> unsupportedTargets = {
        {"waifu_fp16", &isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P},
        {"waifu_old", &isCompatible_Waifu2x_NCNN_Vulkan_OLD},
        {"srmd_cuda", &isCompatible_SRMD_CUDA}, {"converter", &isCompatible_Waifu2x_Converter},
        {"anime_cpu", &isCompatible_Anime4k_CPU}, {"anime_gpu", &isCompatible_Anime4k_GPU},
        {"caffe_cpu", &isCompatible_Waifu2x_Caffe_CPU}, {"caffe_gpu", &isCompatible_Waifu2x_Caffe_GPU},
        {"caffe_cudnn", &isCompatible_Waifu2x_Caffe_cuDNN}, {"rtx", &isCompatible_RTXSuperRes},
        {"maxine", &isCompatible_NvidiaMaxine}
    };
    bool valid = finalResults.value(QStringLiteral("engines")).isObject()
        && finalResults.value(QStringLiteral("utilities")).isObject()
        && finalResults.value(QStringLiteral("proprietary")).isObject()
        && finalResults.value(QStringLiteral("unsupported")).isObject();
    for (auto it = results.cbegin(); it != results.cend(); ++it) {
        const QJsonValue value = engineResults.value(it.key());
        const QJsonObject item = value.toObject();
        valid = valid && value.isObject() && item.value(QStringLiteral("gpu_passed")).isBool()
            && item.value(QStringLiteral("cpu_passed")).isBool() && item.value(QStringLiteral("cpu_tested")).isBool();
    }
    for (auto it = utilities.cbegin(); it != utilities.cend(); ++it)
        valid = valid && utilityResults.value(it.key()).isBool();
    for (auto it = unsupportedTargets.cbegin(); it != unsupportedTargets.cend(); ++it) {
        const QJsonValue value = unsupportedSnapshot.value(it.key());
        const QJsonObject item = value.toObject();
        valid = valid && value.isObject() && item.value(QStringLiteral("passed")).isBool()
            && item.value(QStringLiteral("name")).isString() && item.value(QStringLiteral("advice_code")).isString();
    }
    QMap<QString, QJsonObject> proprietaryResults;
    for (auto it = proprietarySnapshot.constBegin(); it != proprietarySnapshot.constEnd(); ++it) {
        const QJsonObject item = it.value().toObject();
        valid = valid && it.value().isObject() && item.value(QStringLiteral("compatible")).isBool()
            && item.value(QStringLiteral("gpu_state")).isString() && item.value(QStringLiteral("cpu_state")).isString();
        proprietaryResults.insert(it.key(), item);
    }
    if (!valid) {
        emit Send_TextBrowser_NewMessage(tr("Compatibility suite did not complete."));
        QMetaObject::invokeMethod(this, [this] {
            Finish_progressBar_CompatibilityTest();
            ui->tab_Home->setEnabled(true); Start_SystemTrayIcon->setEnabled(true);
            ui->tab_EngineSettings->setEnabled(true); ui->tab_VideoSettings->setEnabled(true);
            ui->tab_AdditionalSettings->setEnabled(true); ui->pushButton_compatibilityTest->setEnabled(true);
            ui->pushButton_compatibilityTest->setText(tr("Start compatibility test"));
        }, Qt::QueuedConnection);
        return 1;
    }
    compatibilityResultRows = resultRows;
    compatibilityShowGpuSupport = showGpuSupport;
    compatibilityAutoWaifu = autoWaifu;
    compatibilityPairPolicy = pairPolicy;
    for (auto it = results.cbegin(); it != results.cend(); ++it) {
        const QJsonObject value = engineResults.value(it.key()).toObject();
        *it.value().first = value.value(QStringLiteral("gpu_passed")).toBool();
        *it.value().second = value.value(QStringLiteral("cpu_passed")).toBool();
    }
    for (auto it = utilities.cbegin(); it != utilities.cend(); ++it)
        *it.value().second = utilityResults.value(it.key()).toBool();
    QMetaObject::invokeMethod(this, [this, proprietaryResults] {
        for (auto it = proprietaryResults.cbegin(); it != proprietaryResults.cend(); ++it) {
            QCheckBox *checkbox = proprietaryCompatibilityCheckboxes.value(it.key(), nullptr);
            if (!checkbox || !checkbox->isEnabledTo(proprietaryCompatibilityGroup)) continue;
            const QJsonObject result = it.value();
            checkbox->setChecked(result.value(QStringLiteral("compatible")).toBool());
            checkbox->setProperty("compatibilityResult", result.toVariantMap());
            checkbox->setToolTip(tr("GPU: %1; CPU fallback: %2").arg(
                compatibilityState(result.value(QStringLiteral("gpu_state")).toString()),
                compatibilityState(result.value(QStringLiteral("cpu_state")).toString())));
        }
    }, Qt::QueuedConnection);
    for (auto it = unsupportedTargets.cbegin(); it != unsupportedTargets.cend(); ++it) {
        const QJsonObject option = unsupportedSnapshot.value(it.key()).toObject();
        *it.value() = option.value(QStringLiteral("passed")).toBool();
        emit Send_TextBrowser_NewMessage(tr("Compatible with %1: No. %2").arg(
            option.value(QStringLiteral("name")).toString(),
            compatibilityAdvice(QJsonObject{{QStringLiteral("code"), option.value(QStringLiteral("advice_code"))}})));
    }

    for (const QString &line : summaryLines) emit Send_TextBrowser_NewMessage(line);

    emit Send_TextBrowser_NewMessage(tr("Compatibility test is complete!"));
    emit Send_SystemTray_NewMessage(tr("Compatibility test is complete!"));
    emit Send_Waifu2x_Compatibility_Test_finished();
    return 0;
#elif defined(PLATFORM_WINDOWS)
    emit Send_TextBrowser_NewMessage(tr("Compatibility test is ongoing, please wait."));
    const QMap<QString, bool *> targets = {
        {"waifu", &isCompatible_Waifu2x_NCNN_Vulkan_NEW},
        {"waifu_old", &isCompatible_Waifu2x_NCNN_Vulkan_OLD},
        {"waifu_fp16", &isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P},
        {"srmd", &isCompatible_SRMD_NCNN_Vulkan},
        {"converter", &isCompatible_Waifu2x_Converter},
        {"anime_cpu", &isCompatible_Anime4k_CPU}, {"anime_gpu", &isCompatible_Anime4k_GPU},
        {"caffe_cpu", &isCompatible_Waifu2x_Caffe_CPU}, {"caffe_gpu", &isCompatible_Waifu2x_Caffe_GPU},
        {"caffe_cudnn", &isCompatible_Waifu2x_Caffe_cuDNN}, {"realsr", &isCompatible_Realsr_NCNN_Vulkan},
        {"srmd_cuda", &isCompatible_SRMD_CUDA}, {"rife", &isCompatible_RifeNcnnVulkan},
        {"cain", &isCompatible_CainNcnnVulkan}, {"dain", &isCompatible_DainNcnnVulkan},
        {"ffmpeg", &isCompatible_FFmpeg}, {"ffprobe", &isCompatible_FFprobe},
        {"imagemagick", &isCompatible_ImageMagick}, {"gifsicle", &isCompatible_Gifsicle}, {"sox", &isCompatible_SoX}
    };
    QJsonObject finalResults;
    QJsonObject recommendation;
    QJsonObject pairPolicy;
    const QString appDataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString suiteId = QString::number(QRandomGenerator::global()->generate64());
    const QJsonObject started = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("compatibility_suite_start")},
        {QStringLiteral("id"), QStringLiteral("compatibility-suite-start")},
            {QStringLiteral("suite_id"), suiteId},
        {QStringLiteral("application_directory"), Current_Path},
        {QStringLiteral("test_directory"), appDataDirectory}
    }, 30000);
    bool running = started.value(QStringLiteral("ok")).toBool();
    bool succeeded = running;
    if (!running) emit Send_TextBrowser_NewMessage(tr("Unable to start compatibility checks: %1").arg(
        started.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString()));
    while (running) {
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("compatibility_suite_poll")},
            {QStringLiteral("id"), QStringLiteral("compatibility-suite-poll")},
            {QStringLiteral("suite_id"), suiteId}
        }, 10000);
        if (!response.value(QStringLiteral("ok")).toBool()) {
            emit Send_TextBrowser_NewMessage(tr("Compatibility progress failed: %1").arg(
                response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString()));
            succeeded = false;
            break;
        }
        const QJsonObject data = response.value(QStringLiteral("data")).toObject();
        recommendation = data.value(QStringLiteral("recommendation")).toObject();
        pairPolicy = data.value(QStringLiteral("pair_policy")).toObject();
        const int done = data.value(QStringLiteral("done")).toInt();
        const int total = data.value(QStringLiteral("total")).toInt();
        QMetaObject::invokeMethod(this, [this, done, total] {
            ui->progressBar_CompatibilityTest->setRange(0, total);
            ui->progressBar_CompatibilityTest->setValue(done);
        }, Qt::QueuedConnection);
        for (const QJsonValue &value : data.value(QStringLiteral("events")).toArray()) {
            const QJsonObject event = value.toObject();
            const QString kind = event.value(QStringLiteral("kind")).toString();
            const QString key = event.value(QStringLiteral("key")).toString();
            if (kind == QStringLiteral("error")) {
                succeeded = false;
                emit Send_TextBrowser_NewMessage(suiteFailure(event));
            } else if (kind == QStringLiteral("windows") && targets.contains(key)) {
                const QJsonValue passed = event.value(QStringLiteral("passed"));
                emit Send_TextBrowser_NewMessage(tr("Compatible with %1: %2. %3").arg(
                    key, !passed.isBool() ? tr("Not tested") : passed.toBool() ? tr("Yes") : tr("No"),
                    event.value(QStringLiteral("diagnostic")).toString()));
            }
        }
        running = data.value(QStringLiteral("running")).toBool();
        if (!running && !data.value(QStringLiteral("complete")).toBool()) {
            if (succeeded) emit Send_TextBrowser_NewMessage(incompleteSuiteReason(
                data.value(QStringLiteral("incomplete_reason")).toObject()));
            succeeded = false;
        }
        if (running) QThread::msleep(data.value(QStringLiteral("poll_after_ms")).toInt(150));
        else if (!data.value(QStringLiteral("final_results")).isObject()) succeeded = false;
        else finalResults = data.value(QStringLiteral("final_results")).toObject();
    }
    const QJsonValue windowsValue = finalResults.value(QStringLiteral("windows"));
    const QJsonValue notTestedValue = finalResults.value(QStringLiteral("not_tested"));
    const QJsonObject found = windowsValue.toObject();
    QSet<QString> notTested;
    if (succeeded) {
        succeeded = windowsValue.isObject() && notTestedValue.isArray();
        for (auto it = targets.cbegin(); it != targets.cend(); ++it)
            succeeded = succeeded && found.value(it.key()).isBool();
        for (const QJsonValue &value : notTestedValue.toArray()) {
            succeeded = succeeded && value.isString();
            if (value.isString()) notTested.insert(value.toString());
        }
        if (!succeeded) emit Send_TextBrowser_NewMessage(tr("Compatibility suite did not complete."));
    }
    if (succeeded) {
        for (auto it = targets.cbegin(); it != targets.cend(); ++it) *it.value() = found.value(it.key()).toBool();
        compatibilityUntested = notTested;
        compatibilityRecommendation = recommendation;
        compatibilityPairPolicy = pairPolicy;
        const QMap<QString, bool *> untestedTargets = {
            {"realesrgan", &isCompatible_RealESRGAN}, {"realesrgan_cpu", &isCompatible_RealESRGAN_CPU},
            {"realcugan", &isCompatible_RealCUGAN}, {"realcugan_cpu", &isCompatible_RealCUGAN_CPU},
            {"ifrnet", &isCompatible_IFRNetNcnnVulkan}, {"ifrnet_cpu", &isCompatible_IFRNetNcnnVulkan_CPU},
            {"rtx", &isCompatible_RTXSuperRes}, {"maxine", &isCompatible_NvidiaMaxine}, {"apng", &isCompatible_APNG}
        };
        for (const QString &key : notTested)
            if (untestedTargets.contains(key)) *untestedTargets.value(key) = false;
        emit Send_TextBrowser_NewMessage(tr("Compatibility test is complete!"));
        emit Send_SystemTray_NewMessage(tr("Compatibility test is complete!"));
        emit Send_Waifu2x_Compatibility_Test_finished();
        return 0;
    }
    if (started.value(QStringLiteral("ok")).toBool())
        backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("compatibility_suite_cancel")},
            {QStringLiteral("id"), QStringLiteral("compatibility-suite-cancel")},
            {QStringLiteral("suite_id"), suiteId}
        }, 3000);
    QMetaObject::invokeMethod(this, [this] {
        Finish_progressBar_CompatibilityTest();
        ui->tab_Home->setEnabled(true); Start_SystemTrayIcon->setEnabled(true);
        ui->tab_EngineSettings->setEnabled(true); ui->tab_VideoSettings->setEnabled(true);
        ui->tab_AdditionalSettings->setEnabled(true); ui->pushButton_compatibilityTest->setEnabled(true);
        ui->pushButton_compatibilityTest->setText(tr("Start compatibility test"));
    }, Qt::QueuedConnection);
    return 1;
#else
    emit Send_TextBrowser_NewMessage(tr("Compatibility checks are not available on this platform."));
    QMetaObject::invokeMethod(this, [this] {
        Finish_progressBar_CompatibilityTest();
        ui->tab_Home->setEnabled(true); Start_SystemTrayIcon->setEnabled(true);
        ui->tab_EngineSettings->setEnabled(true); ui->tab_VideoSettings->setEnabled(true);
        ui->tab_AdditionalSettings->setEnabled(true); ui->pushButton_compatibilityTest->setEnabled(true);
        ui->pushButton_compatibilityTest->setText(tr("Start compatibility test"));
    }, Qt::QueuedConnection);
    return 1;
#endif
}

int MainWindow::Waifu2x_Compatibility_Test_finished()
{
    //更改checkbox状态以显示测试结果
    ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW->setChecked(isCompatible_Waifu2x_NCNN_Vulkan_NEW);
    ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P->setChecked(isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P);
    ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD->setChecked(isCompatible_Waifu2x_NCNN_Vulkan_OLD);
    ui->checkBox_isCompatible_Waifu2x_Converter->setChecked(isCompatible_Waifu2x_Converter);
    ui->checkBox_isCompatible_SRMD_NCNN_Vulkan->setChecked(isCompatible_SRMD_NCNN_Vulkan);
    ui->checkBox_isCompatible_SRMD_CUDA->setChecked(isCompatible_SRMD_CUDA);
    ui->checkBox_isCompatible_Anime4k_CPU->setChecked(isCompatible_Anime4k_CPU);
    ui->checkBox_isCompatible_Anime4k_GPU->setChecked(isCompatible_Anime4k_GPU);
    ui->checkBox_isCompatible_FFmpeg->setChecked(isCompatible_FFmpeg);
    ui->checkBox_isCompatible_FFprobe->setChecked(isCompatible_FFprobe);
    ui->checkBox_isCompatible_ImageMagick->setChecked(isCompatible_ImageMagick);
    ui->checkBox_isCompatible_Gifsicle->setChecked(isCompatible_Gifsicle);
    ui->checkBox_isCompatible_SoX->setChecked(isCompatible_SoX);
    ui->checkBox_isCompatible_Waifu2x_Caffe_CPU->setChecked(isCompatible_Waifu2x_Caffe_CPU);
    ui->checkBox_isCompatible_Waifu2x_Caffe_GPU->setChecked(isCompatible_Waifu2x_Caffe_GPU);
    ui->checkBox_isCompatible_Waifu2x_Caffe_cuDNN->setChecked(isCompatible_Waifu2x_Caffe_cuDNN);
    ui->checkBox_isCompatible_Realsr_NCNN_Vulkan->setChecked(isCompatible_Realsr_NCNN_Vulkan);
    ui->checkBox_isCompatible_RifeNcnnVulkan->setChecked(isCompatible_RifeNcnnVulkan);
    ui->checkBox_isCompatible_CainNcnnVulkan->setChecked(isCompatible_CainNcnnVulkan);
    ui->checkBox_isCompatible_DainNcnnVulkan->setChecked(isCompatible_DainNcnnVulkan);
    ui->checkBox_isCompatible_RealESRGAN->setChecked(isCompatible_RealESRGAN);
    ui->checkBox_isCompatible_RealCUGAN->setChecked(isCompatible_RealCUGAN);
    ui->checkBox_isCompatible_IFRNetNcnnVulkan->setChecked(isCompatible_IFRNetNcnnVulkan);
    ui->checkBox_isCompatible_RTXSuperRes->setChecked(isCompatible_RTXSuperRes);
    ui->checkBox_isCompatible_NvidiaMaxine->setChecked(isCompatible_NvidiaMaxine);
    ui->checkBox_isCompatible_APNG->setChecked(isCompatible_APNG);
    const QMap<QCheckBox *, QString> pairKeys = {
        {ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW, "waifu"},
        {ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P, "waifu_fp16"},
        {ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD, "waifu_old"},
        {ui->checkBox_isCompatible_SRMD_NCNN_Vulkan, "srmd"},
        {ui->checkBox_isCompatible_Anime4k_GPU, "anime_gpu"},
        {ui->checkBox_isCompatible_SRMD_CUDA, "srmd_cuda"},
        {ui->checkBox_isCompatible_Waifu2x_Converter, "converter"},
        {ui->checkBox_isCompatible_Waifu2x_Caffe_GPU, "caffe_gpu"},
        {ui->checkBox_isCompatible_Waifu2x_Caffe_cuDNN, "caffe_cudnn"},
        {ui->checkBox_isCompatible_Realsr_NCNN_Vulkan, "realsr"},
        {ui->checkBox_isCompatible_RealESRGAN, "realesrgan"},
        {ui->checkBox_isCompatible_RealCUGAN, "realcugan"},
        {ui->checkBox_isCompatible_RifeNcnnVulkan, "rife"},
        {ui->checkBox_isCompatible_CainNcnnVulkan, "cain"},
        {ui->checkBox_isCompatible_DainNcnnVulkan, "dain"},
        {ui->checkBox_isCompatible_IFRNetNcnnVulkan, "ifrnet"},
        {ui->checkBox_isCompatible_RTXSuperRes, "rtx"},
        {ui->checkBox_isCompatible_NvidiaMaxine, "maxine"}
    };
    const auto updateGpuCpuCheckboxes = [this, &pairKeys](QCheckBox *gpuCheckbox, bool gpuResult, bool cpuResult) {
        QCheckBox *cpuCheckbox = CompatibilityCpuCheckboxes.value(gpuCheckbox, nullptr);
        if (cpuCheckbox == nullptr)
        {
            return;
        }
        gpuCheckbox->setChecked(gpuResult);
        cpuCheckbox->setChecked(cpuResult);
        cpuCheckbox->setEnabled(compatibilityPairPolicy.value(pairKeys.value(gpuCheckbox)).toBool());
    };
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW,
                            isCompatible_Waifu2x_NCNN_Vulkan_NEW,
                            isCompatible_Waifu2x_NCNN_Vulkan_NEW_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P,
                            isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P, false);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD,
                            isCompatible_Waifu2x_NCNN_Vulkan_OLD, false);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_SRMD_NCNN_Vulkan,
                            isCompatible_SRMD_NCNN_Vulkan,
                            isCompatible_SRMD_NCNN_Vulkan_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Anime4k_GPU,
                            isCompatible_Anime4k_GPU,
                            isCompatible_Anime4k_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_SRMD_CUDA,
                            isCompatible_SRMD_CUDA, false);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Waifu2x_Converter,
                            isCompatible_Waifu2x_Converter, false);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Waifu2x_Caffe_GPU,
                            isCompatible_Waifu2x_Caffe_GPU,
                            isCompatible_Waifu2x_Caffe_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Waifu2x_Caffe_cuDNN,
                            isCompatible_Waifu2x_Caffe_cuDNN, false);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_Realsr_NCNN_Vulkan,
                            isCompatible_Realsr_NCNN_Vulkan,
                            isCompatible_Realsr_NCNN_Vulkan_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_RealESRGAN,
                            isCompatible_RealESRGAN,
                            isCompatible_RealESRGAN_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_RealCUGAN,
                            isCompatible_RealCUGAN,
                            isCompatible_RealCUGAN_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_RifeNcnnVulkan,
                            isCompatible_RifeNcnnVulkan,
                            isCompatible_RifeNcnnVulkan_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_CainNcnnVulkan,
                            isCompatible_CainNcnnVulkan,
                            isCompatible_CainNcnnVulkan_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_DainNcnnVulkan,
                            isCompatible_DainNcnnVulkan,
                            isCompatible_DainNcnnVulkan_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_IFRNetNcnnVulkan,
                            isCompatible_IFRNetNcnnVulkan,
                            isCompatible_IFRNetNcnnVulkan_CPU);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_RTXSuperRes,
                            isCompatible_RTXSuperRes, false);
    updateGpuCpuCheckboxes(ui->checkBox_isCompatible_NvidiaMaxine,
                            isCompatible_NvidiaMaxine, false);
#ifdef PLATFORM_WINDOWS
    const QMap<QString, QCheckBox *> untestedWidgets = {
        {"realesrgan", ui->checkBox_isCompatible_RealESRGAN},
        {"realcugan", ui->checkBox_isCompatible_RealCUGAN},
        {"ifrnet", ui->checkBox_isCompatible_IFRNetNcnnVulkan},
        {"rtx", ui->checkBox_isCompatible_RTXSuperRes},
        {"maxine", ui->checkBox_isCompatible_NvidiaMaxine},
        {"apng", ui->checkBox_isCompatible_APNG}
    };
    for (auto it = untestedWidgets.cbegin(); it != untestedWidgets.cend(); ++it) {
        if (!compatibilityUntested.contains(it.key())) continue;
        it.value()->setChecked(false);
        it.value()->setToolTip(tr("Not tested"));
        if (!it.value()->text().endsWith(tr(" (not tested)")))
            it.value()->setText(it.value()->text() + tr(" (not tested)"));
        QCheckBox *cpu = CompatibilityCpuCheckboxes.value(it.value(), nullptr);
        if (cpu) {
            cpu->setChecked(false);
            cpu->setToolTip(tr("Not tested"));
        }
    }
#endif
    //解除界面管制
    Finish_progressBar_CompatibilityTest();
    ui->tab_Home->setEnabled(1);
    Start_SystemTrayIcon->setEnabled(1);
    ui->tab_EngineSettings->setEnabled(1);
    ui->tab_VideoSettings->setEnabled(1);
    ui->tab_AdditionalSettings->setEnabled(1);
    ui->pushButton_compatibilityTest->setEnabled(1);
    ui->pushButton_compatibilityTest->setText(tr("Start compatibility test"));
    ui->tabWidget->setCurrentIndex(
        UiRouting::compatibilityTabIndex(ui->tabWidget, ui->tab_CompatibilityTest));
#ifdef PLATFORM_LINUX
    QDialog *resultsDialog = new QDialog(this);
    resultsDialog->setObjectName(QStringLiteral("compatibilityResultsDialog"));
    resultsDialog->setProperty("compatibilityRows", compatibilityResultRows.toVariantList());
    resultsDialog->setAttribute(Qt::WA_DeleteOnClose);
    resultsDialog->setWindowTitle(tr("Compatibility Test Results"));
    resultsDialog->resize(780, 700);
    QVBoxLayout *resultsLayout = new QVBoxLayout(resultsDialog);
    QPlainTextEdit *resultsText = new QPlainTextEdit(resultsDialog);
    resultsText->setObjectName(QStringLiteral("compatibilityResultsText"));
    resultsText->setReadOnly(true);
    resultsLayout->addWidget(resultsText);
    QPushButton *closeResultsButton = new QPushButton(tr("Close"), resultsDialog);
    closeResultsButton->setObjectName(QStringLiteral("compatibilityResultsCloseButton"));
    connect(closeResultsButton, &QPushButton::clicked, resultsDialog, &QDialog::accept);
    resultsLayout->addWidget(closeResultsButton, 0, Qt::AlignRight);
    RetranslateCompatibilityPresentation();
    resultsDialog->show();
    resultsDialog->raise();
    resultsDialog->activateWindow();
    ShowGpuSupportPanel();
    if (compatibilityAutoWaifu)
    {
        ui->comboBox_Engine_Image->setCurrentIndex(0);
        on_comboBox_Engine_Image_currentIndexChanged(0);
        ui->comboBox_version_Waifu2xNCNNVulkan->setCurrentIndex(0);
        on_comboBox_version_Waifu2xNCNNVulkan_currentIndexChanged(0);
    }
    return 0;
#endif
    QtConcurrent::run(this, &MainWindow::Play_NFSound);//兼容性测试完成,播放提示音
    /*
    判断是否有必要部件不兼容,如果有则弹出提示
    */
    if (compatibilityRecommendation.value(QStringLiteral("warn_tools")).toBool())
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Notification"));
        MSG->setText(tr("One of the essential plugins is not compatible with your PC, the software may not work normally on your PC.\n\nYou can try to re-install this software, this might solve the problem."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
    /*
    判断插帧引擎是否全部不兼容
    */
    if (compatibilityRecommendation.value(QStringLiteral("warn_frames")).toBool())
    {
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Notification"));
        MSG->setText(tr("All of the Frame Interpolation engines are not compatible with your PC, so you will not be able to use the Frame Interpolation function."));
        MSG->setIcon(QMessageBox::Warning);
        MSG->setModal(true);
        MSG->show();
    }
    //========== 提示是否需要自动调整引擎设定 ==========
    QMessageBox Msg(QMessageBox::Question, QString(tr("Notification")), QString(tr("Do you need the software to automatically adjust the engine settings for you based on the compatibility test results?")));
    Msg.setIcon(QMessageBox::Information);
    QAbstractButton *pYesBtn = Msg.addButton(QString(tr("Yes")), QMessageBox::YesRole);
    QAbstractButton *pNoBtn = Msg.addButton(QString(tr("No")), QMessageBox::NoRole);
    Msg.exec();
    if (Msg.clickedButton() == pYesBtn)
    {
        const QJsonValue frame = compatibilityRecommendation.value(QStringLiteral("frame"));
        if (frame.isDouble()) {
            ui->comboBox_Engine_VFI->setCurrentIndex(frame.toInt());
            on_comboBox_Engine_VFI_currentIndexChanged(0);
        }
        const QJsonValue selected = compatibilityRecommendation.value(QStringLiteral("selection"));
        if (selected.isObject()) {
            const QJsonObject choice = selected.toObject();
            const QJsonValue anime = choice.value(QStringLiteral("anime_gpu"));
            if (anime.isBool()) isShowAnime4kWarning = false;
            const int image = choice.value(QStringLiteral("image")).toInt();
            ui->comboBox_Engine_Image->setCurrentIndex(image);
            ui->comboBox_Engine_GIF->setCurrentIndex(image);
            ui->comboBox_Engine_Video->setCurrentIndex(choice.value(QStringLiteral("video")).toInt());
            on_comboBox_Engine_Image_currentIndexChanged(0);
            on_comboBox_Engine_GIF_currentIndexChanged(0);
            on_comboBox_Engine_Video_currentIndexChanged(0);
            const QJsonValue version = choice.value(QStringLiteral("version"));
            if (version.isDouble()) {
                ui->comboBox_version_Waifu2xNCNNVulkan->setCurrentIndex(version.toInt());
                on_comboBox_version_Waifu2xNCNNVulkan_currentIndexChanged(0);
            }
            const QJsonValue caffe = choice.value(QStringLiteral("caffe"));
            if (caffe.isDouble()) ui->comboBox_ProcessMode_Waifu2xCaffe->setCurrentIndex(caffe.toInt());
            if (anime.isBool()) {
                ui->checkBox_GPUMode_Anime4K->setChecked(anime.toBool());
                on_checkBox_GPUMode_Anime4K_stateChanged(0);
            }
            ui->tabWidget->setCurrentIndex(1);
            return 0;
        }
        //啥引擎都不兼容,提示用户自行修复兼容性问题
        QMessageBox *MSG_ = new QMessageBox();
        MSG_->setWindowTitle(tr("Notification"));
        MSG_->setText(tr("According to the compatibility test results, all engines are not compatible with your computer. Please try to fix the compatibility issue according to the following tutorial:\n\nFirst, try to update your graphics card driver. For the specific update method, please google it. After updating the graphics card driver, open the graphics card driver to see if the current driver supports vulkan (that is, see if can you check the vulkan Driver version and vulkan API version).\n\nIf the current driver supports vulkan but still can't use waifu2x-ncnn-vulkan normally, then manually download the latest version of the beta driver and install it. And then test again to see if your PC is compatible with waifu2x-ncnn-vulkan.\n\nIf it is still not compatible, please uninstall and reinstall the graphics driver and update the Windows OS."));
        MSG_->setIcon(QMessageBox::Warning);
        MSG_->setModal(true);
        MSG_->show();
        return 0;
    }
    if (Msg.clickedButton() == pNoBtn)
    {
        //提醒用户检查测试结果
        QMessageBox *MSG = new QMessageBox();
        MSG->setWindowTitle(tr("Notification"));
        MSG->setText(tr("The compatibility test has been completed. Please check the test results and configure the engine settings based on the test results."));
        MSG->setIcon(QMessageBox::Information);
        MSG->setModal(true);
        MSG->show();
        return 0;
    }
    //===============
    return 0;
}

void MainWindow::ShowGpuSupportPanel()
{
#ifdef PLATFORM_LINUX
    if (!compatibilityShowGpuSupport)
    {
        return;
    }

    QDialog *supportDialog = new QDialog(this);
    supportDialog->setAttribute(Qt::WA_DeleteOnClose);
    supportDialog->setWindowTitle(tr("GPU support diagnosis"));
    supportDialog->resize(760, 460);
    QVBoxLayout *layout = new QVBoxLayout(supportDialog);
    QPlainTextEdit *diagnosis = new QPlainTextEdit(supportDialog);
    diagnosis->setReadOnly(true);
    diagnosis->setPlainText(tr(
        "The GPU compatibility checks did not pass.\n\n"
        "Run the bundled GPU support helper to inspect the Linux/WSL Vulkan driver state.\n"
        "The helper only diagnoses this panel; it does not change the compatibility result."));
    layout->addWidget(diagnosis);
    QPushButton *diagnoseButton = new QPushButton(tr("Run GPU support diagnosis"), supportDialog);
    QPushButton *closeButton = new QPushButton(tr("Close"), supportDialog);
    layout->addWidget(diagnoseButton);
    layout->addWidget(closeButton, 0, Qt::AlignRight);
    connect(closeButton, &QPushButton::clicked, supportDialog, &QDialog::accept);
    connect(diagnoseButton, &QPushButton::clicked, this,
            [this, supportDialog, diagnosis, diagnoseButton]() {
        if (!backendClient || !backendClient->isConnected())
        {
            diagnosis->setPlainText(tr("The GPU support backend is unavailable."));
            return;
        }
        diagnoseButton->setEnabled(false);
        diagnosis->setPlainText(tr("Running GPU support diagnosis..."));
        QLocalSocket *socket = new QLocalSocket(supportDialog);
        QTimer *timeout = new QTimer(socket);
        timeout->setSingleShot(true);
        const auto finish = [socket, diagnosis, diagnoseButton](const QString &message) {
            socket->disconnect();
            socket->abort();
            diagnosis->setPlainText(message);
            diagnoseButton->setEnabled(true);
            socket->deleteLater();
        };
        connect(socket, &QLocalSocket::connected, socket, [socket] {
            socket->write(QJsonDocument(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("gpu_support_diagnosis")},
                {QStringLiteral("id"), QStringLiteral("gpu-support")}
            }).toJson(QJsonDocument::Compact) + '\n');
        });
        connect(socket, &QLocalSocket::readyRead, socket, [socket, finish] {
            if (!socket->canReadLine()) return;
            const QJsonDocument document = QJsonDocument::fromJson(socket->readLine());
            const QJsonObject response = document.object();
            if (response.value(QStringLiteral("id")).toString() != QStringLiteral("gpu-support"))
            {
                finish(QObject::tr("Invalid GPU support response."));
                return;
            }
            const QJsonObject data = response.value(QStringLiteral("data")).toObject();
            const QString text = response.value(QStringLiteral("ok")).toBool()
                ? data.value(QStringLiteral("output")).toString()
                : data.value(QStringLiteral("message")).toString();
            finish(text.isEmpty() ? QObject::tr("GPU support diagnosis returned no details.") : text);
        });
        connect(socket, &QLocalSocket::disconnected, socket, [finish] {
            finish(QObject::tr("The GPU support backend disconnected."));
        });
        connect(socket, &QLocalSocket::errorOccurred, socket,
                [socket, finish](QLocalSocket::LocalSocketError) {
            finish(QObject::tr("GPU support backend error: %1").arg(socket->errorString()));
        });
        connect(timeout, &QTimer::timeout, socket, [finish] {
            finish(QObject::tr("GPU support diagnosis timed out."));
        });
        timeout->start(35000);
        socket->connectToServer(backendClient->socketName());
    });
    supportDialog->show();
    supportDialog->raise();
    supportDialog->activateWindow();
#endif
}

//初始化 -兼容性测试进度条
void MainWindow::Init_progressBar_CompatibilityTest()
{
    ui->progressBar_CompatibilityTest->setEnabled(1);
    ui->progressBar_CompatibilityTest->setVisible(1);
    ui->progressBar_CompatibilityTest->setRange(0, 0);
    ui->progressBar_CompatibilityTest->setValue(0);
}
//进度+1 -兼容性测试进度条
void MainWindow::Add_progressBar_CompatibilityTest()
{
    int CurrentValue = ui->progressBar_CompatibilityTest->value();
    ui->progressBar_CompatibilityTest->setValue(CurrentValue+1);
}
//兼容性测试完成后的操作 -兼容性测试进度条
void MainWindow::Finish_progressBar_CompatibilityTest()
{
    ui->progressBar_CompatibilityTest->setVisible(0);
}
