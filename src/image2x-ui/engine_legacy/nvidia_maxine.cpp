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
