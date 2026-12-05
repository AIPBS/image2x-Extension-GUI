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
#include "ui_mainwindow.h"

void MainWindow::Image_ProcessingFailed(int rowNum, const QString &reason)
{
    emit Send_TextBrowser_NewMessage(reason + tr(" The original file was retained: ")
                                    + Table_model_image->item(rowNum,2)->text());
    emit Send_Table_image_ChangeStatus_rowNumInt_statusQString(rowNum, "Failed");
    emit Send_progressbar_Add();
    QMutexLocker locker(&mutex_ThreadNumRunning);
    --ThreadNumRunning;
}
/*
多线程调整文件夹内图片大小
*/

/*
根据分辨率判断是否跳过
true = 跳过
*/
std::optional<bool> MainWindow::Image_Gif_AutoSkip_CustRes(int rowNum,bool isGif)
{
    if(ui->checkBox_AutoSkip_CustomRes->isChecked()==false)return false;
    QString SourceFile_fullPath = "";
    if(isGif)
    {
        SourceFile_fullPath = Table_model_gif->item(rowNum,2)->text();
    }
    else
    {
        SourceFile_fullPath = Table_model_image->item(rowNum,2)->text();
    }
    const auto resolution = CustRes_lookup(SourceFile_fullPath);
    if (resolution.status == ResolutionLookup::Status::Error) {
        emit Send_TextBrowser_NewMessage(tr("Unable to inspect custom resolution: ") + resolution.error);
        return std::nullopt;
    }
    if(resolution.status == ResolutionLookup::Status::Found)
    {
        QMap<QString, QString> Res_map = resolution.record;
        int CustRes_height=Res_map["height"].toInt();
        int CustRes_width=Res_map["width"].toInt();
        //=========================
        const auto res_map = Image_Gif_Read_Resolution(SourceFile_fullPath);
        if (!res_map) return std::nullopt;
        int original_height = res_map->value("height");
        int original_width = res_map->value("width");
        if(original_height<=0||original_width<=0)//判断是否读取失败
        {
            return std::nullopt;
        }
        //==========================
        if((CustRes_height*CustRes_width) <= (original_height*original_width))
        {
            return true;
        }
        else
        {
            return false;
        }
    }
    else
    {
        return false;
    }
}
/*
读取图片和GIF的分辨率
*/
/*
根据保存的格式判断是否要启用 质量等级 调整
*/
void MainWindow::on_comboBox_ImageSaveFormat_currentIndexChanged(int)
{
    if(ui->comboBox_ImageSaveFormat->currentIndex()>2)
    {
        ui->spinBox_ImageQualityLevel->setEnabled(0);
        ui->spinBox_ImageQualityLevel->setValue(100);
    }
    else
    {
        ui->spinBox_ImageQualityLevel->setEnabled(1);
    }
}
/*
判断图片是否含有透明通道
*/
