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
 * NVIDIA RTX Super Resolution (RTX VSR)
 *
 * Driver-level AI upscaler for RTX 30/40/50 series GPUs.
 * Requires NVIDIA driver 531.18+ and a supported GPU.
 *
 * This is NOT a spawned QProcess-based engine. Instead, it uses the
 * NVIDIA Video Effects SDK / driver-level API calls, which this build does
 * not link, so this file only holds the engine's UI messages and handlers.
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

// ============================================================================
// RTX Super-Res — UI Slot Methods
// ============================================================================

/*
 * Handle click on the "Install NVIDIA Broadcast SDK (Maxine)" push button.
 * This provides information about where to download the SDK.
 */
void MainWindow::on_pushButton_InstallMaxineSDK_RTXSuperRes_clicked()
{
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Install NVIDIA Broadcast SDK"));
    MSG->setText(
        tr("NVIDIA Maxine Video Effects SDK provides advanced AI-powered "
           "video effects including:\n\n"
           "- Super Resolution\n"
           "- Artifact Reduction\n"
           "- Video Denoising\n"
           "- Virtual Background\n\n"
           "Download from: https://developer.nvidia.com/maxine\n\n"
           "After installation, make the NVIDIA VFX SDK Core and "
           "nvvfxvideosuperres feature available to this application."));
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
}

/*
 * Handle state change on checkBox_PrioritizeQuality_RTXSuperRes.
 */
void MainWindow::on_checkBox_PrioritizeQuality_RTXSuperRes_stateChanged(int)
{
    if (ui->checkBox_PrioritizeQuality_RTXSuperRes->isChecked())
    {
        emit Send_TextBrowser_NewMessage(
            tr("RTX Super-Res: Quality mode set to [Prioritize Quality]. "
               "Processing will be slower but quality will be higher."));
    }
    else
    {
        emit Send_TextBrowser_NewMessage(
            tr("RTX Super-Res: Quality mode set to [Balanced]."));
    }
}

/*
 * Handle state change on checkBox_DisableDenoise_RTXSuperRes.
 */
void MainWindow::on_checkBox_DisableDenoise_RTXSuperRes_stateChanged(int)
{
    if (ui->checkBox_DisableDenoise_RTXSuperRes->isChecked())
    {
        emit Send_TextBrowser_NewMessage(
            tr("RTX Super-Res: Denoising disabled."));
    }
    else
    {
        emit Send_TextBrowser_NewMessage(
            tr("RTX Super-Res: Denoising enabled (default)."));
    }
}

/*
 * Handle the isCompatible checkbox for RTX Super-Res.
 * Since this is a stub, it always reads as unchecked.
 */
void MainWindow::on_checkBox_isCompatible_RTXSuperRes_clicked()
{
    // Stub: RTX Super-Res compatibility is never confirmed
    ui->checkBox_isCompatible_RTXSuperRes->setChecked(false);

    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("RTX Super-Res Compatibility"));
    MSG->setText(
        tr("NVIDIA RTX Super Resolution uses driver-level APIs and cannot "
           "be tested through the standard compatibility test.\n\n"
           "Requirements:\n"
           "  - NVIDIA driver 531.18 or higher\n"
           "  - RTX 30/40/50 series GPU\n"
           "  - Windows 10/11\n\n"
           "If your system meets these requirements, RTX Super-Res should "
           "be available at the driver level."));
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
}

void MainWindow::on_checkBox_PrioritizeQuality_RTXSuperRes_clicked()
{
}

void MainWindow::on_checkBox_DisableDenoise_RTXSuperRes_clicked()
{
}
