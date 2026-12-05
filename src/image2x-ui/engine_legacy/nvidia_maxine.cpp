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
 * NVIDIA Maxine Video Effects SDK
 *
 * Provides AI-powered video pre/post-processing effects:
 *   - Super Resolution
 *   - Artifact Reduction
 *   - Video Denoising
 *   - Virtual Background
 *
 * Platform support:
 *   - Linux: NOT available. The SDK is Windows-only upstream, and the Linux
 *     NVIDIA VFX SDK runtime is not linked by this build.
 *
 * For this reconstructed version:
 *   - Returns an error message that Maxine is unavailable
 *   - The pushButton_InstallMaxineSDK_RTXSuperRes is shared with RTX Super-Res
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
#include "ui_mainwindow.h"

#include <QFileInfo>

// ============================================================================
// NVIDIA Maxine — Platform Check
// ============================================================================

/*
 * Check whether NVIDIA Maxine is available on the current platform.
 * Checks for the SDK runtime on the current platform.
 */
bool MainWindow::NvidiaMaxine_IsAvailable()
{
    return QFileInfo::exists("/usr/local/VideoFX");
}

/*
 * Print the platform availability message to the text browser.
 */
void MainWindow::NvidiaMaxine_ShowPlatformMessage()
{
    emit Send_TextBrowser_NewMessage(
        tr("NVIDIA Maxine Video Effects SDK is NOT available on Linux. "
           "The SDK supports Windows only. "
           "Please use an alternative engine for video processing on this platform."));
}

// ============================================================================
// NVIDIA Maxine — Image Processing
// ============================================================================

/*
 * Process a single image through NVIDIA Maxine Video Effects SDK.
 *
 * The SDK is not available on Linux: reports the platform message and fails
 * the job without touching the source image.
 */
int MainWindow::NvidiaMaxine_Image(int rowNum, bool)
{
    NvidiaMaxine_ShowPlatformMessage();
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
    emit Send_progressbar_Add();
    mutex_ThreadNumRunning.lock();
    ThreadNumRunning--;
    mutex_ThreadNumRunning.unlock();
    return 0;
}

// ============================================================================
// NVIDIA Maxine — Video Processing
// ============================================================================

/*
 * Process a video through NVIDIA Maxine Video Effects SDK.
 *
 * The SDK is not available on Linux: reports the platform message and fails
 * the job.
 */
int MainWindow::NvidiaMaxine_Video(int rowNum)
{
    NvidiaMaxine_ShowPlatformMessage();
    emit Send_Table_video_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
    emit Send_progressbar_Add();
    return 0;
}

// ============================================================================
// NVIDIA Maxine — Video by Segment Processing
// ============================================================================

/*
 * Stub for NVIDIA Maxine video processing by segment.
 * For now, delegates to the non-segment version.
 */
int MainWindow::NvidiaMaxine_Video_BySegment(int rowNum)
{
    return NvidiaMaxine_Video(rowNum);
}

// ============================================================================
// NVIDIA Maxine — Settings / Config
// ============================================================================

/*
 * Read NVIDIA Maxine settings from UI and return command-line argument string.
 */
QString MainWindow::NvidiaMaxine_ReadSettings()
{
    QString config = " ";

    // Super-resolution (always enabled for this engine)
    config.append("--super-res ");

    // Denoise control
    if (ui->checkBox_DisableDenoise_RTXSuperRes
        && ui->checkBox_DisableDenoise_RTXSuperRes->isChecked())
    {
        config.append("--no-denoise ");
    }
    else
    {
        config.append("--denoise ");
    }

    // Quality preference
    if (ui->checkBox_PrioritizeQuality_RTXSuperRes
        && ui->checkBox_PrioritizeQuality_RTXSuperRes->isChecked())
    {
        config.append("--quality high ");
    }

    // Artifact reduction
    config.append("--artifact-reduction ");

    return config;
}

// ============================================================================
// NVIDIA Maxine — Compatibility Test
// ============================================================================

/*
 * Compatibility test for NVIDIA Maxine.
 * Reports as not available.
 */
bool MainWindow::NvidiaMaxine_CompatibilityTest()
{
    emit Send_TextBrowser_NewMessage(
        tr("Testing NVIDIA Maxine Video Effects SDK compatibility, please wait."));

    // Linux SDK installations use the NVIDIA VFX SDK libraries and models,
    // rather than the Windows sample executable.
    emit Send_TextBrowser_NewMessage(
        tr("Compatible with NVIDIA Maxine Video Effects SDK: No. "
           "[The Linux NVIDIA VFX SDK is not installed. Install the VFX SDK Core "
           "and nvvfxvideosuperres feature from NVIDIA NGC, then restart the application.]"));
    emit Send_Add_progressBar_CompatibilityTest();
    return false;
}

// ============================================================================
// NVIDIA Maxine — UI Slot Methods
// ============================================================================

/*
 * Handle the isCompatible checkbox for NVIDIA Maxine.
 * This always shows unchecked and displays a message.
 */
void MainWindow::on_checkBox_isCompatible_NvidiaMaxine_clicked()
{
    ui->checkBox_isCompatible_NvidiaMaxine->setChecked(false);

    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("NVIDIA Maxine Compatibility"));
    MSG->setText(
        tr("NVIDIA Maxine Video Effects SDK is only available on Windows.\n\n"
           "Your current platform does not support this engine. "
           "Please use an alternative engine such as:\n"
           "  - waifu2x-ncnn-vulkan\n"
           "  - RealSR-ncnn-vulkan\n"
           "  - Anime4K"));
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
}
