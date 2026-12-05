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

int MainWindow::Waifu2x_Caffe_Image(int rowNum,bool ReProcess_MissingAlphaChannel)
{
    return SRMD_Linux_Image(rowNum, ReProcess_MissingAlphaChannel, QStringLiteral("waifu2x-caffe"));
}
/*
Waifu2x_Caffe
预读取引擎设定
*/
QString MainWindow::Waifu2xCaffe_PreLoad_Settings()
{
    QString Waifu2x_Caffe_Settings_str = " ";
    //处理模式
    switch(ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex())
    {
        case 0:
            {
                Waifu2x_Caffe_Settings_str.append("-p cpu ");
                break;
            }
        case 1:
            {
                Waifu2x_Caffe_Settings_str.append("-p gpu ");
                break;
            }
        case 2:
            {
                Waifu2x_Caffe_Settings_str.append("-p cudnn ");
                break;
            }
    }
    //模型
    QString model_folder_path = Current_Path + "/waifu2x-caffe/models/";
    int ImageStyle = ui->comboBox_ImageStyle_Waifu2xCaffe->currentIndex();
    switch(ImageStyle)
    {
        case 0:
            {
                switch(ui->comboBox_Model_2D_Waifu2xCaffe->currentIndex())
                {
                    case 0:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"anime_style_art\" ");
                            break;
                        }
                    case 1:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"anime_style_art_rgb\" ");
                            break;
                        }
                    case 2:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"cunet\" ");
                            break;
                        }
                    case 3:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"photo\" ");
                            break;
                        }
                    case 4:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"upconv_7_anime_style_art_rgb\" ");
                            break;
                        }
                    case 5:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"upconv_7_photo\" ");
                            break;
                        }
                    case 6:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"upresnet10\" ");
                            break;
                        }
                }
                break;
            }
        case 1:
            {
                switch(ui->comboBox_Model_3D_Waifu2xCaffe->currentIndex())
                {
                    case 0:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"upconv_7_photo\" ");
                            break;
                        }
                    case 1:
                        {
                            Waifu2x_Caffe_Settings_str.append("--model_dir \""+model_folder_path+"photo\" ");
                            break;
                        }
                }
                break;
            }
    }
    //TTA
    if(ui->checkBox_TTA_Waifu2xCaffe->isChecked())
    {
        Waifu2x_Caffe_Settings_str.append("-t 1 ");
    }
    else
    {
        Waifu2x_Caffe_Settings_str.append("-t 0 ");
    }
    //显卡设定
    if(ui->checkBox_EnableMultiGPU_Waifu2xCaffe->isChecked()==false)
    {
        //单个显卡
        //GPU ID
        if(ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex()>0)
        {
            Waifu2x_Caffe_Settings_str.append("--gpu "+QString::number(ui->spinBox_GPUID_Waifu2xCaffe->value(),10)+" ");
        }
        //Batch size
        Waifu2x_Caffe_Settings_str.append("-b "+QString::number(ui->spinBox_BatchSize_Waifu2xCaffe->value(),10)+" ");
        //Split size
        Waifu2x_Caffe_Settings_str.append("-c "+QString::number(ui->spinBox_SplitSize_Waifu2xCaffe->value(),10)+" ");
    }
    return Waifu2x_Caffe_Settings_str;
}
/*
Waifu2x_Caffe
读取配置生成配置string
*/
QString MainWindow::Waifu2x_Caffe_ReadSettings()
{
    QString Waifu2x_Caffe_Settings_str = "";
    Waifu2x_Caffe_Settings_str.append(Waifu2xCaffe_PreLoad_Settings_Str);
    //显卡设定
    if(ui->checkBox_EnableMultiGPU_Waifu2xCaffe->isChecked())
    {
        //多显卡
        Waifu2x_Caffe_Settings_str.append(Waifu2xCaffe_GetGPUInfo()+" ");
    }
    return Waifu2x_Caffe_Settings_str;
}
//判断是否启用了caffe引擎
bool MainWindow::isWaifu2xCaffeEnabled()
{
    if(ui->comboBox_Engine_Image->currentIndex()!=4&&ui->comboBox_Engine_GIF->currentIndex()!=4&&ui->comboBox_Engine_Video->currentIndex()!=4)
    {
        ui->label_ImageStyle_W2xCaffe->setVisible(0);
        ui->comboBox_ImageStyle_Waifu2xCaffe->setVisible(0);
        ui->comboBox_ImageStyle_Waifu2xCaffe->setEnabled(0);
        return false;
    }
    else
    {
        ui->label_ImageStyle_W2xCaffe->setVisible(1);
        ui->comboBox_ImageStyle_Waifu2xCaffe->setVisible(1);
        ui->comboBox_ImageStyle_Waifu2xCaffe->setEnabled(1);
        return true;
    }
}
/*
删除caffe引擎生成的错误日志
*/
void MainWindow::DeleteErrorLog_Waifu2xCaffe()
{
    QStringList FileNameList;
    if (!file_getFileNames_in_Folder_nofilter(Current_Path, &FileNameList))
        return;
    QString Full_Path_File = "";
    if(!FileNameList.isEmpty())
    {
        for(int i = 0; i < FileNameList.size(); i++)
        {
            QString tmp = FileNameList.at(i);
            Full_Path_File = Current_Path + "/" + tmp;
            if(Full_Path_File.contains("error_log_"))
            {
                QFile::remove(Full_Path_File);
            }
        }
    }
}

void MainWindow::on_checkBox_EnableMultiGPU_Waifu2xCaffe_stateChanged(int)
{
    if(ui->checkBox_EnableMultiGPU_Waifu2xCaffe->isChecked())
    {
        ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->setEnabled(1);
        ui->pushButton_VerifyGPUsConfig_Waifu2xCaffe->setEnabled(1);
        //===
        ui->pushButton_SplitSize_Add_Waifu2xCaffe->setEnabled(0);
        ui->pushButton_SplitSize_Minus_Waifu2xCaffe->setEnabled(0);
        ui->spinBox_BatchSize_Waifu2xCaffe->setEnabled(0);
        ui->spinBox_GPUID_Waifu2xCaffe->setEnabled(0);
        ui->spinBox_SplitSize_Waifu2xCaffe->setEnabled(0);
    }
    else
    {
        ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->setEnabled(0);
        ui->pushButton_VerifyGPUsConfig_Waifu2xCaffe->setEnabled(0);
        //===
        ui->pushButton_SplitSize_Add_Waifu2xCaffe->setEnabled(1);
        ui->pushButton_SplitSize_Minus_Waifu2xCaffe->setEnabled(1);
        ui->spinBox_BatchSize_Waifu2xCaffe->setEnabled(1);
        ui->spinBox_GPUID_Waifu2xCaffe->setEnabled(1);
        ui->spinBox_SplitSize_Waifu2xCaffe->setEnabled(1);
    }
}

void MainWindow::on_comboBox_ProcessMode_Waifu2xCaffe_currentIndexChanged(int)
{
    if(ui->comboBox_ProcessMode_Waifu2xCaffe->currentIndex()==0)
    {
        ui->checkBox_EnableMultiGPU_Waifu2xCaffe->setEnabled(0);
        ui->checkBox_EnableMultiGPU_Waifu2xCaffe->setChecked(0);
    }
    else
    {
        ui->checkBox_EnableMultiGPU_Waifu2xCaffe->setEnabled(1);
    }
}
//读取多显卡设定
QString MainWindow::Waifu2xCaffe_GetGPUInfo()
{
    GetGPUInfo_QMutex_Waifu2xCaffe.lock();
    //====
    QStringList GPU_List = ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    //====
    int MAX_GPU_ID_Waifu2xCaffe = GPU_List.size()-1;
    if(GPU_ID_Waifu2xCaffe_GetGPUInfo>MAX_GPU_ID_Waifu2xCaffe)
    {
        GPU_ID_Waifu2xCaffe_GetGPUInfo=0;
    }
    //======
    QString GPUInfo="";
    QStringList GPUID_BatchSize_SplitSize = GPU_List.at(GPU_ID_Waifu2xCaffe_GetGPUInfo).split(",");
    GPUID_BatchSize_SplitSize.removeAll("");
    if(GPUID_BatchSize_SplitSize.size()==3)
    {
        GPUInfo = "--gpu "+GPUID_BatchSize_SplitSize.at(0).trimmed()+" -b "+GPUID_BatchSize_SplitSize.at(1).trimmed()+" -c "+GPUID_BatchSize_SplitSize.at(2).trimmed();
    }
    else
    {
        GPUInfo = "--gpu 0 -b 1 -c 64";
    }
    //======
    GPU_ID_Waifu2xCaffe_GetGPUInfo++;
    if(GPU_ID_Waifu2xCaffe_GetGPUInfo>MAX_GPU_ID_Waifu2xCaffe)
    {
        GPU_ID_Waifu2xCaffe_GetGPUInfo=0;
    }
    //======
    GetGPUInfo_QMutex_Waifu2xCaffe.unlock();
    return GPUInfo;
}

void MainWindow::on_lineEdit_MultiGPUInfo_Waifu2xCaffe_editingFinished()
{
    QString Format_str="0123456789:,";
    QString GPUs_str = ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text().trimmed().replace("：",":").replace("，",",").remove(" ").remove("　");
    for (int i=0; i<GPUs_str.length(); i++)
    {
        if(Format_str.contains(GPUs_str.at(i))==false)
        {
            GPUs_str.remove(GPUs_str.at(i));
        }
    }
    ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->setText(GPUs_str);
}

void MainWindow::on_pushButton_VerifyGPUsConfig_Waifu2xCaffe_clicked()
{
    on_lineEdit_MultiGPUInfo_Waifu2xCaffe_editingFinished();
    QStringList GPU_List = ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    //======
    QString VerRes = "";
    //======
    for (int i=0; i<GPU_List.size(); i++)
    {
        QStringList GPUID_BatchSize_SplitSize = GPU_List.at(i).split(",");
        GPUID_BatchSize_SplitSize.removeAll("");
        if(GPUID_BatchSize_SplitSize.size()==3)
        {
            VerRes.append("GPU ["+QString::number(i,10)+"]: ID:["+GPUID_BatchSize_SplitSize.at(0).trimmed()+"]"+tr(" Batch Size:[")+GPUID_BatchSize_SplitSize.at(1).trimmed()+"]"+tr(" Split Size:[")+GPUID_BatchSize_SplitSize.at(2).trimmed()+"]\n\n");
        }
        else
        {
            VerRes.append("Error:["+GPU_List.at(i)+"]\n\n");
        }
    }
    //=====
    if(VerRes=="")
    {
        VerRes="Current configuration is wrong or empty.";
    }
    //======
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("GPUs List according to your configuration"));
    MSG->setText(VerRes);
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(true);
    MSG->show();
    //======
    emit Send_TextBrowser_NewMessage("\nWaifu2x-caffe GPUs List(user configuration):\n"+VerRes);
}

int MainWindow::Get_NumOfGPU_W2xCaffe()
{
    QStringList GPU_List = ui->lineEdit_MultiGPUInfo_Waifu2xCaffe->text().trimmed().remove(" ").remove("　").split(":");
    GPU_List.removeDuplicates();
    GPU_List.removeAll("");
    int GPUNum = 0;
    QStringList GPUID_BatchSize_SplitSize;
    //======
    for (int i=0; i<GPU_List.size(); i++)
    {
        GPUID_BatchSize_SplitSize = GPU_List.at(i).split(",");
        GPUID_BatchSize_SplitSize.removeAll("");
        if(GPUID_BatchSize_SplitSize.size()==3)
        {
            GPUNum++;
        }
    }
    //=====
    if(GPUNum<1)GPUNum=1;
    return GPUNum;
}
