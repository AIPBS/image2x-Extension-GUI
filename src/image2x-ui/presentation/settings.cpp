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

#include <QComboBox>
#include <QDataStream>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QLineEdit>
#include <QSpinBox>
#include <QStringList>
#include <QVariant>
#include <QVector>

#include <functional>

namespace {

enum class SettingKind { Bool, Int, Double, Text, List, Variant };

// One settings key as the core describes it: the kind of value it holds and the
// widget or main window member that stores it.
struct SettingBinding
{
    QString key;    // as the document keys it: "/settings/Name"
    SettingKind kind = SettingKind::Text;
    QString widget; // ui object name, empty for member-only keys
    QString member; // MainWindow member name, empty for widget-only keys
    bool apply = true;     // false for values the UI only writes to the file
    bool deferred = false; // applied after the UI refresh handlers
};

// The core returns one row per owned key; the window keeps them for the saves
// that follow the load. One window runs per process.
QVector<SettingBinding> &boundSettings()
{
    static QVector<SettingBinding> bindings;
    return bindings;
}

bool parseBindings(const QJsonValue &input, QVector<SettingBinding> *output)
{
    output->clear();
    if (!input.isArray()) return false;
    for (const QJsonValue &entry : input.toArray())
    {
        const QJsonObject row = entry.toObject();
        SettingBinding binding;
        binding.key = row.value(QStringLiteral("key")).toString();
        const QString kind = row.value(QStringLiteral("kind")).toString();
        if (kind == QLatin1String("bool")) binding.kind = SettingKind::Bool;
        else if (kind == QLatin1String("int")) binding.kind = SettingKind::Int;
        else if (kind == QLatin1String("double")) binding.kind = SettingKind::Double;
        else if (kind == QLatin1String("text")) binding.kind = SettingKind::Text;
        else if (kind == QLatin1String("list")) binding.kind = SettingKind::List;
        else if (kind == QLatin1String("variant")) binding.kind = SettingKind::Variant;
        else return false;
        binding.widget = row.value(QStringLiteral("widget")).toString();
        binding.member = row.value(QStringLiteral("member")).toString();
        binding.apply = row.value(QStringLiteral("apply")).toBool(true);
        binding.deferred = row.value(QStringLiteral("deferred")).toBool();
        if (binding.key.isEmpty() || (binding.widget.isEmpty() && binding.member.isEmpty()))
            return false;
        output->append(binding);
    }
    return !output->isEmpty();
}

// Values the window owns rather than a widget: detected devices, the
// compatibility results the engine pages read back, and the version string.
using MemberRead = QVariant (*)(MainWindow *);
using MemberWrite = void (*)(MainWindow *, const QVariant &);

struct MemberAccess
{
    MemberRead read = nullptr;
    MemberWrite write = nullptr;
};

#define SETTINGS_MEMBER(name)                                                        \
    values.insert(QStringLiteral(#name), MemberAccess{                               \
        [](MainWindow *window) { return QVariant::fromValue(window->name); },        \
        [](MainWindow *window, const QVariant &value) {                              \
            window->name = value.value<decltype(window->name)>(); }})
#define SETTINGS_ACTION(name)                                                        \
    values.insert(QStringLiteral(#name), MemberAccess{                               \
        [](MainWindow *window) { return QVariant(window->name->isChecked()); },      \
        [](MainWindow *window, const QVariant &value) {                              \
            window->name->setChecked(value.toBool()); }})

const QHash<QString, MemberAccess> &memberAccessors()
{
    static const QHash<QString, MemberAccess> accessors = [] {
        QHash<QString, MemberAccess> values;
        SETTINGS_MEMBER(VERSION);
        SETTINGS_MEMBER(Available_GPUID);
        SETTINGS_MEMBER(GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan);
        SETTINGS_MEMBER(Available_GPUID_Realsr_ncnn_vulkan);
        SETTINGS_MEMBER(GPUIDs_List_MultiGPU_RealsrNcnnVulkan);
        SETTINGS_MEMBER(Available_ProcessorList_converter);
        SETTINGS_MEMBER(GPUIDs_List_MultiGPU_Waifu2xConverter);
        SETTINGS_MEMBER(Available_GPUID_srmd);
        SETTINGS_MEMBER(GPUIDs_List_MultiGPU_SrmdNcnnVulkan);
        SETTINGS_MEMBER(Available_GPUID_FrameInterpolation);
        SETTINGS_ACTION(QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile);
        SETTINGS_ACTION(QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal);
        SETTINGS_MEMBER(isCompatible_Waifu2x_NCNN_Vulkan_NEW);
        SETTINGS_MEMBER(isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P);
        SETTINGS_MEMBER(isCompatible_Waifu2x_NCNN_Vulkan_OLD);
        SETTINGS_MEMBER(isCompatible_Waifu2x_Converter);
        SETTINGS_MEMBER(isCompatible_SRMD_NCNN_Vulkan);
        SETTINGS_MEMBER(isCompatible_SRMD_CUDA);
        SETTINGS_MEMBER(isCompatible_Anime4k_CPU);
        SETTINGS_MEMBER(isCompatible_Anime4k_GPU);
        SETTINGS_MEMBER(isCompatible_FFmpeg);
        SETTINGS_MEMBER(isCompatible_FFprobe);
        SETTINGS_MEMBER(isCompatible_ImageMagick);
        SETTINGS_MEMBER(isCompatible_Gifsicle);
        SETTINGS_MEMBER(isCompatible_SoX);
        SETTINGS_MEMBER(isCompatible_Waifu2x_Caffe_CPU);
        SETTINGS_MEMBER(isCompatible_Waifu2x_Caffe_GPU);
        SETTINGS_MEMBER(isCompatible_Waifu2x_Caffe_cuDNN);
        SETTINGS_MEMBER(isCompatible_Realsr_NCNN_Vulkan);
        SETTINGS_MEMBER(isCompatible_RifeNcnnVulkan);
        SETTINGS_MEMBER(isCompatible_CainNcnnVulkan);
        SETTINGS_MEMBER(isCompatible_DainNcnnVulkan);
        return values;
    }();
    return accessors;
}

bool readSettingMember(MainWindow *window, const QString &name, QVariant *value)
{
    const MemberAccess access = memberAccessors().value(name);
    if (!access.read) return false;
    *value = access.read(window);
    return true;
}

bool writeSettingMember(MainWindow *window, const QString &name, const QVariant &value)
{
    const MemberAccess access = memberAccessors().value(name);
    if (!access.write) return false;
    access.write(window, value);
    return true;
}

// The kind a settings widget stores, so a descriptor that names the wrong
// widget fails the load instead of silently saving a default.
bool widgetKind(QWidget *widget, SettingKind *kind)
{
    if (qobject_cast<QFontComboBox *>(widget)) *kind = SettingKind::Variant;
    else if (qobject_cast<QCheckBox *>(widget) || qobject_cast<QGroupBox *>(widget))
        *kind = SettingKind::Bool;
    else if (qobject_cast<QDoubleSpinBox *>(widget)) *kind = SettingKind::Double;
    else if (qobject_cast<QSpinBox *>(widget) || qobject_cast<QComboBox *>(widget))
        *kind = SettingKind::Int;
    else if (qobject_cast<QLineEdit *>(widget)) *kind = SettingKind::Text;
    else return false;
    return true;
}

// Converts a stored value for its widget or member, matching the accessors the
// per-key code used to read.
QVariant convertedValue(SettingKind kind, const QVariant &value)
{
    switch (kind)
    {
        case SettingKind::Bool: return QVariant(value.toBool());
        case SettingKind::Int: return QVariant(value.toInt());
        case SettingKind::Double: return QVariant(value.toDouble());
        case SettingKind::Text: return QVariant(value.toString());
        case SettingKind::List: return QVariant(value.toStringList());
        case SettingKind::Variant: return value;
    }
    return value;
}

bool readSettingWidget(MainWindow *window, const SettingBinding &binding, QVariant *value)
{
    if (binding.widget.isEmpty())
        return readSettingMember(window, binding.member, value);
    QWidget *target = window->findChild<QWidget *>(binding.widget);
    if (qobject_cast<QFontComboBox *>(target)) *value = qobject_cast<QFontComboBox *>(target)->currentFont();
    else if (qobject_cast<QCheckBox *>(target)) *value = qobject_cast<QCheckBox *>(target)->isChecked();
    else if (qobject_cast<QGroupBox *>(target)) *value = qobject_cast<QGroupBox *>(target)->isChecked();
    else if (qobject_cast<QComboBox *>(target)) *value = qobject_cast<QComboBox *>(target)->currentIndex();
    else if (qobject_cast<QSpinBox *>(target)) *value = qobject_cast<QSpinBox *>(target)->value();
    else if (qobject_cast<QDoubleSpinBox *>(target)) *value = qobject_cast<QDoubleSpinBox *>(target)->value();
    else if (qobject_cast<QLineEdit *>(target)) *value = qobject_cast<QLineEdit *>(target)->text();
    else return false;
    return true;
}

bool writeSettingWidget(MainWindow *window, const SettingBinding &binding, const QVariant &value)
{
    if (binding.widget.isEmpty())
        return writeSettingMember(window, binding.member, value);
    QWidget *target = window->findChild<QWidget *>(binding.widget);
    if (auto *font = qobject_cast<QFontComboBox *>(target)) font->setCurrentFont(value.value<QFont>());
    else if (auto *check = qobject_cast<QCheckBox *>(target)) check->setChecked(value.toBool());
    else if (auto *group = qobject_cast<QGroupBox *>(target)) group->setChecked(value.toBool());
    else if (auto *combo = qobject_cast<QComboBox *>(target)) combo->setCurrentIndex(value.toInt());
    else if (auto *spin = qobject_cast<QSpinBox *>(target)) spin->setValue(value.toInt());
    else if (auto *decimal = qobject_cast<QDoubleSpinBox *>(target)) decimal->setValue(value.toDouble());
    else if (auto *line = qobject_cast<QLineEdit *>(target)) line->setText(value.toString());
    else return false;
    // Compatibility results are shown by a checkbox and read back from the
    // member the engine pages use.
    if (!binding.member.isEmpty() && !writeSettingMember(window, binding.member, value)) return false;
    return true;
}

// Settings the UI refreshes around a value: GPU detection repopulates the
// selection, the update channel needs its guarded setter, and the frame
// interpolation engine keeps its previous index so loading does not reset the
// detected devices.
enum class HookPhase { Before, Instead, After };

struct SettingsHook
{
    QString key;
    HookPhase phase = HookPhase::After;
    std::function<bool(MainWindow *, const SettingBinding &, const QVariant &)> run;
};

struct GpuGroup
{
    const char *availableKey;
    const char *rowsKey;
    std::function<void(MainWindow *)> detect;
    const char *rowsMember;
    const char *combo;
    const char *enabled;
    const char *tile;
};

const GpuGroup GPU_GROUPS[] = {
    {"settings/Available_GPUID_Waifu2xNCNNVulkan", "settings/GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan",
     [](MainWindow *window) { window->Waifu2x_DetectGPU_finished(); },
     "GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan",
     "comboBox_GPUIDs_MultiGPU_Waifu2xNCNNVulkan", "checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan",
     "spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xNCNNVulkan"},
    {"settings/Available_GPUID_Realsr_ncnn_vulkan", "settings/GPUIDs_List_MultiGPU_RealsrNcnnVulkan",
     [](MainWindow *window) { window->Realsr_ncnn_vulkan_DetectGPU_finished(); },
     "GPUIDs_List_MultiGPU_RealsrNcnnVulkan",
     "comboBox_GPUIDs_MultiGPU_RealsrNcnnVulkan", "checkBox_isEnable_CurrentGPU_MultiGPU_RealsrNcnnVulkan",
     "spinBox_TileSize_CurrentGPU_MultiGPU_RealsrNcnnVulkan"},
    {"settings/Available_ProcessorList_converter", "settings/GPUIDs_List_MultiGPU_Waifu2xConverter",
     [](MainWindow *window) { window->Waifu2x_DumpProcessorList_converter_finished(); },
     "GPUIDs_List_MultiGPU_Waifu2xConverter",
     "comboBox_GPUIDs_MultiGPU_Waifu2xConverter", "checkBox_isEnable_CurrentGPU_MultiGPU_Waifu2xConverter",
     "spinBox_TileSize_CurrentGPU_MultiGPU_Waifu2xConverter"},
    {"settings/Available_GPUID_srmd", "settings/GPUIDs_List_MultiGPU_SrmdNcnnVulkan",
     [](MainWindow *window) { window->SRMD_DetectGPU_finished(); },
     "GPUIDs_List_MultiGPU_SrmdNcnnVulkan",
     "comboBox_GPUIDs_MultiGPU_SrmdNCNNVulkan", "checkBox_isEnable_CurrentGPU_MultiGPU_SrmdNCNNVulkan",
     "spinBox_TileSize_CurrentGPU_MultiGPU_SrmdNCNNVulkan"},
    {"settings/Available_GPUID_FrameInterpolation", "",
     [](MainWindow *window) { window->FrameInterpolation_DetectGPU_finished(); }, "", "", "", ""},
};

// Marshals widget values into the core-owned settings document: text for
// scalars, string arrays for lists, and QDataStream bytes for Qt-only types
// such as QFont, which the core persists unchanged.
class SettingsDocument
{
public:
    void setValue(const QString &key, const QVariant &value)
    {
        if (value.userType() == QMetaType::QStringList)
            values.insert(key, QJsonArray::fromStringList(value.toStringList()));
        else if (value.userType() == QMetaType::QString || value.userType() == QMetaType::Bool
                 || value.userType() == QMetaType::Int || value.userType() == QMetaType::UInt
                 || value.userType() == QMetaType::LongLong || value.userType() == QMetaType::ULongLong
                 || value.userType() == QMetaType::Double)
            values.insert(key, value.toString());
        else
        {
            QByteArray bytes;
            QDataStream stream(&bytes, QIODevice::WriteOnly);
            stream.setVersion(QDataStream::Qt_4_0);
            stream << value;
            if (stream.status() != QDataStream::Ok) valid = false;
            QJsonArray encoded;
            for (unsigned char byte : bytes) encoded.append(int(byte));
            values.insert(key, encoded);
        }
    }

    QJsonObject values;
    bool valid = true;
};

// Rebuilds the widget values from the core's document. Arrays of strings are
// lists; arrays of numbers are the opaque QDataStream bytes.
bool decodeSettingsDocument(const QJsonObject &input, QVariantMap *output)
{
    output->clear();
    for (auto it = input.begin(); it != input.end(); ++it)
    {
        const QJsonValue data = it.value();
        if (data.isString())
        {
            output->insert(it.key(), data.toString());
            continue;
        }
        if (!data.isArray()) return false;
        bool strings = true;
        QStringList list;
        for (const QJsonValue &entry : data.toArray())
        {
            if (!entry.isString()) { strings = false; break; }
            list.append(entry.toString());
        }
        if (strings)
        {
            output->insert(it.key(), list);
            continue;
        }
        QByteArray bytes;
        for (const QJsonValue &entry : data.toArray())
        {
            const int byte = entry.toInt(-1);
            if (byte < 0 || byte > 255) return false;
            bytes.append(char(byte));
        }
        QDataStream stream(bytes);
        stream.setVersion(QDataStream::Qt_4_0);
        QVariant value;
        stream >> value;
        if (stream.status() != QDataStream::Ok) return false;
        output->insert(it.key(), value);
    }
    return true;
}

// Every binding must reach a widget that stores its kind, or a member the
// window exposes, before any value is applied or saved.
bool bindingsMatchWindow(MainWindow *window)
{
    for (const SettingBinding &binding : boundSettings())
    {
        if (!binding.widget.isEmpty())
        {
            QWidget *target = window->findChild<QWidget *>(binding.widget);
            SettingKind kind = SettingKind::Text;
            if (!target || !widgetKind(target, &kind) || kind != binding.kind)
            {
                qWarning() << "Settings binding does not match a widget:" << binding.key;
                return false;
            }
        }
        if (!binding.member.isEmpty() && !memberAccessors().contains(binding.member))
        {
            qWarning() << "Settings binding does not match a member:" << binding.key;
            return false;
        }
    }
    return true;
}

bool applyGpuOption(BackendClient *backend, const QList<QMap<QString, QString>> &options,
                    int index, QCheckBox *enabled, QSpinBox *tile)
{
    QJsonArray entries;
    for (const auto &option : options)
        entries.append(QJsonObject{{"enabled", option.value("isEnabled")},
                                   {"tile", option.value("TileSize")}});
    const QJsonObject response = backend->runRequestBlocking({
        {"type", "settings_gpu_option"}, {"id", "settings-gpu-option"},
        {"options", entries}, {"index", index}}, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool()
        || response.value("event").toString() != "settings_gpu_option"
        || !data.value("selected").isBool()
        || (data.value("selected").toBool()
            && (!data.value("enabled").isBool() || !data.value("tile").isDouble()))) {
        qWarning() << "Unable to restore GPU options:" << data.value("message").toString();
        return false;
    }
    if (data.value("selected").toBool()) {
        enabled->setChecked(data.value("enabled").toBool());
        tile->setValue(data.value("tile").toInt());
    }
    return true;
}

bool restoreGpuOption(MainWindow *window, const GpuGroup &group)
{
    QVariant rows;
    if (!readSettingMember(window, QString::fromLatin1(group.rowsMember), &rows)) return false;
    QComboBox *selection = window->findChild<QComboBox *>(QString::fromLatin1(group.combo));
    QCheckBox *enabled = window->findChild<QCheckBox *>(QString::fromLatin1(group.enabled));
    QSpinBox *tile = window->findChild<QSpinBox *>(QString::fromLatin1(group.tile));
    if (!selection || !enabled || !tile) return false;
    return applyGpuOption(window->backendClient,
        rows.value<QList<QMap<QString, QString>>>(), selection->currentIndex(), enabled, tile);
}

const QVector<SettingsHook> &settingsHooks()
{
    static const QVector<SettingsHook> hooks = [] {
        QVector<SettingsHook> result;
        for (const GpuGroup &group : GPU_GROUPS)
        {
            result.append({QString::fromLatin1(group.availableKey), HookPhase::After,
                [group](MainWindow *window, const SettingBinding &, const QVariant &) {
                    group.detect(window);
                    return true;
                }});
            if (group.rowsKey[0] == '\0') continue;
            result.append({QString::fromLatin1(group.rowsKey), HookPhase::After,
                [group](MainWindow *window, const SettingBinding &, const QVariant &) {
                    return restoreGpuOption(window, group);
                }});
        }
        result.append({QStringLiteral("settings/CustFont_isEnabled"), HookPhase::After,
            [](MainWindow *window, const SettingBinding &, const QVariant &) {
                window->Set_Font_fixed();
                return true;
            }});
        result.append({QStringLiteral("settings/comboBox_UpdateChannel"), HookPhase::Instead,
            [](MainWindow *window, const SettingBinding &, const QVariant &value) {
                window->comboBox_UpdateChannel_setCurrentIndex_self(value.toInt());
                return true;
            }});
        result.append({QStringLiteral("settings/comboBox_Engine_VFI"), HookPhase::Before,
            [](MainWindow *window, const SettingBinding &, const QVariant &value) {
                window->Old_FrameInterpolation_Engine_Index = value.toInt();
                return true;
            }});
        // The IFRNet model list changed between versions: an index the current
        // list does not have keeps the default instead of clearing the model.
        result.append({QStringLiteral("settings/comboBox_Model_IFRNet"), HookPhase::Instead,
            [](MainWindow *window, const SettingBinding &binding, const QVariant &value) {
                auto *model = qobject_cast<QComboBox *>(window->findChild<QWidget *>(binding.widget));
                if (!model) return false;
                const int index = value.toInt();
                if (index >= 0 && index < model->count()) model->setCurrentIndex(index);
                return true;
            }});
        return result;
    }();
    return hooks;
}

bool applySettingBinding(MainWindow *window, const SettingBinding &binding, const QVariant &value)
{
    bool handled = false;
    for (const SettingsHook &hook : settingsHooks())
    {
        if (hook.key != binding.key) continue;
        if (hook.phase == HookPhase::Before && !hook.run(window, binding, value)) return false;
        if (hook.phase == HookPhase::Instead)
        {
            handled = true;
            if (!hook.run(window, binding, value)) return false;
        }
    }
    if (!handled && !writeSettingWidget(window, binding, value))
    {
        qWarning() << "Unable to apply settings value:" << binding.key;
        return false;
    }
    for (const SettingsHook &hook : settingsHooks())
        if (hook.key == binding.key && hook.phase == HookPhase::After
            && !hook.run(window, binding, value))
            return false;
    return true;
}

// Applies the loaded document through the core's bindings. Deferred keys are
// applied after the window refreshed its engine-dependent widgets.
bool applySettings(MainWindow *window, const QVariantMap &document, bool deferred)
{
    for (const SettingBinding &binding : boundSettings())
    {
        if (binding.deferred != deferred || !binding.apply) continue;
        if (!document.contains(binding.key))
        {
            qWarning() << "Settings document is missing a binding:" << binding.key;
            return false;
        }
        const QVariant value = convertedValue(binding.kind, document.value(binding.key));
        if (!applySettingBinding(window, binding, value)) return false;
    }
    return true;
}

bool captureSettings(MainWindow *window, SettingsDocument *document)
{
    if (boundSettings().isEmpty())
    {
        qWarning() << "Settings bindings are unavailable; settings will not be saved.";
        return false;
    }
    for (const SettingBinding &binding : boundSettings())
    {
        QVariant value;
        if (!readSettingWidget(window, binding, &value))
        {
            qWarning() << "Unable to read settings value:" << binding.key;
            return false;
        }
        document->setValue(binding.key, value);
    }
    return true;
}

} // namespace

QString MainWindow::Settings_FilePath() const
{
    if (!settingsResolvedPath.isEmpty())
        return settingsResolvedPath;
    const QString settingsDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (!backendClient)
        return {};
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("file_operation")},
        {QStringLiteral("id"), QStringLiteral("settings-directory")},
        {QStringLiteral("operation"), QStringLiteral("settings_path")},
        {QStringLiteral("directory"), settingsDirectory},
        {QStringLiteral("fallback"), Current_Path + "/settings.ini"}
    }, 30000);
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        qWarning() << "Unable to select settings path:"
                   << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
        return {};
    }
    settingsResolvedPath = response.value(QStringLiteral("data")).toObject().value(QStringLiteral("path")).toString();
    return settingsResolvedPath;
}

std::optional<bool> MainWindow::Settings_AutoSaveAllowed() const
{
    if (!backendClient) return std::nullopt;
    const QString path = Settings_FilePath();
    if (path.isEmpty()) return std::nullopt;
    const QJsonObject response = backendClient->runRequestBlocking({
        {"type", "settings_auto_save_allowed"}, {"id", "settings-auto-save"},
        {"path", path}
    }, 3000);
    const QJsonObject data = response.value("data").toObject();
    if (!response.value("ok").toBool() || response.value("id").toString() != "settings-auto-save"
        || response.value("event").toString() != "settings_auto_save_allowed"
        || !data.value("allowed").isBool()) {
        qWarning() << "Unable to inspect settings save policy:" << data.value("message").toString();
        return std::nullopt;
    }
    return data.value("allowed").toBool();
}

/*
保存设置
删除原设置文件,保存设置
*/
int MainWindow::Settings_Save()
{
    return Settings_Save(true, QStringLiteral("normal"));
}

int MainWindow::Settings_Save(bool migrationComplete, const QString &intent)
{
    const QString settings_ini = Settings_FilePath();
    SettingsDocument capture;
    if (!captureSettings(this, &capture)) return 1;
    if (!capture.valid) return 1;
    if (backendClient)
    {
        const QJsonObject response = backendClient->runRequestBlocking({
            {QStringLiteral("type"), QStringLiteral("settings_save")},
            {QStringLiteral("id"), QStringLiteral("save-settings")},
            {QStringLiteral("path"), settings_ini},
            {QStringLiteral("values"), capture.values},
            {QStringLiteral("migration_complete"), migrationComplete},
            {QStringLiteral("intent"), intent}
        }, 30000);
        if (!response.value(QStringLiteral("ok")).toBool())
        {
            qWarning() << "Unable to save settings:"
                       << response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString();
            return 1;
        }
    }
    else return 1;
    return 0;
}
/*
读取&应用设置
如果设置文件不存在则生成默认设置文件,读取设置,应用设置
*/
int MainWindow::Settings_Read_Apply()
{
    const QString settings_ini = Settings_FilePath();
    const QString legacySettingsPath = Current_Path+"/settings.ini";
    if (!backendClient)
    {
        return 1;
    }
    const QJsonObject loadResponse = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("settings_document")},
        {QStringLiteral("id"), QStringLiteral("load-settings")},
        {QStringLiteral("path"), settings_ini},
        {QStringLiteral("legacy_path"), legacySettingsPath},
        {QStringLiteral("expected_version"), VERSION},
        {QStringLiteral("beta"), isBetaVer}
    }, 30000);
    const QJsonObject metadata = loadResponse.value(QStringLiteral("data")).toObject();
    if (!loadResponse.value(QStringLiteral("ok")).toBool())
    {
        qWarning() << "Unable to load settings:" << metadata.value(QStringLiteral("message")).toString();
        return 1;
    }
    QVector<SettingBinding> bindings;
    if (!parseBindings(metadata.value(QStringLiteral("bindings")), &bindings))
    {
        qWarning() << "Unable to read the settings bindings from the backend.";
        return 1;
    }
    boundSettings() = bindings;
    if (!bindingsMatchWindow(this)) return 1;
    if (metadata.value(QStringLiteral("initialize")).toBool())
    {
        const QJsonValue initial = metadata.value(QStringLiteral("initial_values"));
        const QJsonObject values = initial.toObject();
        const QJsonValue recycle = values.value(QStringLiteral("recycle"));
        const QJsonValue channel = values.value(QStringLiteral("update_channel"));
        if (!initial.isObject() || (!recycle.isNull() && !recycle.isBool())
            || (!channel.isNull() && !channel.isDouble())
            || recycle.isUndefined() || channel.isUndefined())
        {
            qWarning() << "Invalid initial settings values";
            return 1;
        }
        if (recycle.isBool())
        {
            QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile->setChecked(recycle.toBool());
            QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal->setChecked(recycle.toBool());
        }
        if (channel.isDouble())
            comboBox_UpdateChannel_setCurrentIndex_self(channel.toInt());
        if (Settings_Save(metadata.value(QStringLiteral("defaults_complete")).toBool(), QStringLiteral("defaults")) != 0)
        {
            return 1;
        }
        return Settings_Read_Apply();
    }
    if (!metadata.value(QStringLiteral("values")).isObject()
        || !decodeSettingsDocument(metadata.value(QStringLiteral("values")).toObject(), &loadedSettings))
    {
        qWarning() << "Unable to decode settings file:" << settings_ini;
        return 1;
    }
    isShowAnime4kWarning=false;
    if (!applySettings(this, loadedSettings, false)) return 1;
    //====
    on_comboBox_language_currentIndexChanged(0);
    on_groupBox_FrameInterpolation_clicked();
    isCustomVideoSettingsClicked=false;
    on_groupBox_video_settings_clicked();
    isCustomVideoSettingsClicked=true;
    on_checkBox_AlwaysHideSettings_stateChanged(0);
    on_checkBox_AlwaysHideTextBrowser_stateChanged(0);
    on_checkBox_DelOriginal_stateChanged(0);
    on_checkBox_FileList_Interactive_stateChanged(0);
    on_checkBox_OutPath_isEnabled_stateChanged(0);
    on_checkBox_AudioDenoise_stateChanged(0);
    on_checkBox_ProcessVideoBySegment_stateChanged(0);
    on_checkBox_EnablePreProcessing_Anime4k_stateChanged(0);
    on_checkBox_EnablePostProcessing_Anime4k_stateChanged(0);
    on_checkBox_SpecifyGPU_Anime4k_stateChanged(0);
    on_checkBox_GPUMode_Anime4K_stateChanged(0);
    on_checkBox_ShowInterPro_stateChanged(0);
    //====
    on_comboBox_version_Waifu2xNCNNVulkan_currentIndexChanged(0);
    on_comboBox_Engine_GIF_currentIndexChanged(0);
    isShowAnime4kWarning=false;
    on_comboBox_Engine_Image_currentIndexChanged(0);
    on_comboBox_Engine_Video_currentIndexChanged(0);
    on_comboBox_ImageStyle_currentIndexChanged(0);
    on_comboBox_model_vulkan_currentIndexChanged(0);
    //=====
    if (!applySettings(this, loadedSettings, true)) return 1;
    //=====
    on_spinBox_textbrowser_fontsize_valueChanged(0);
    //===
    on_comboBox_AspectRatio_custRes_currentIndexChanged(0);
    //=====
    Init_Table();
    //====
    on_checkBox_acodec_copy_2mp4_stateChanged(1);
    on_checkBox_vcodec_copy_2mp4_stateChanged(1);
    on_checkBox_MultiThread_VFI_stateChanged(1);
    //==================================
    if (Settings_Save(true, QStringLiteral("apply")) != 0)
    {
        return 1;
    }
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("settings_finalize")},
        {QStringLiteral("id"), QStringLiteral("finalize-settings")},
        {QStringLiteral("path"), settings_ini},
        {QStringLiteral("had_backup"), metadata.value(QStringLiteral("backup_exists")).toBool()}
    }, 30000);
    if (!response.value(QStringLiteral("ok")).toBool())
        QMessageBox::warning(this, tr("Error"),
            tr("Settings were saved, but the old backup could not be removed: %1")
                .arg(response.value(QStringLiteral("data")).toObject().value(QStringLiteral("message")).toString()));
    //==================================
    return 0;
}

QVariant MainWindow::Settings_Read_value(QString Key)
{
    return loadedSettings.value(Key);
}

/*
保存设置pushbutton
保存设置,弹窗
*/
void MainWindow::on_pushButton_SaveSettings_clicked()
{
    if (Settings_Save() != 0)
    {
        QMessageBox::warning(this, tr("Error"), tr("Unable to save settings."));
        return;
    }
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Notification"));
    MSG->setText(tr("Settings saved successfully!"));
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(false);
    MSG->show();
}
/*
重置设置
删除设置文件,重置标记=true,弹窗
*/
void MainWindow::on_pushButton_ResetSettings_clicked()
{
    QMessageBox Msg(QMessageBox::Question, QString(tr("Warning")), QString(tr("Do you really wanna RESET all the settings?")));
    Msg.setIcon(QMessageBox::Warning);
    Msg.addButton(QString(tr("YES")), QMessageBox::YesRole);
    QAbstractButton *pNoBtn = Msg.addButton(QString(tr("NO")), QMessageBox::NoRole);
    Msg.exec();
    if (Msg.clickedButton() == pNoBtn)return;
    //============
    const QString settings_ini = Settings_FilePath();
    if (!backendClient)
    {
        QMessageBox::warning(this, tr("Error"), tr("Unable to reset settings."));
        return;
    }
    const QJsonObject response = backendClient->runRequestBlocking({
        {QStringLiteral("type"), QStringLiteral("settings_reset")},
        {QStringLiteral("id"), QStringLiteral("reset-settings")},
        {QStringLiteral("path"), settings_ini}
    }, 30000);
    if (!response.value(QStringLiteral("ok")).toBool())
    {
        QMessageBox::warning(this, tr("Error"), tr("Unable to reset settings."));
        return;
    }
    //============
    QMessageBox *MSG = new QMessageBox();
    MSG->setWindowTitle(tr("Notification"));
    MSG->setText(tr("The settings file has been reset, please restart the software manually for the default settings to take effect."));
    MSG->setIcon(QMessageBox::Information);
    MSG->setModal(false);
    MSG->show();
}
