/*
 * Copyright (C) 2026 AIPEAC
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef IMAGE2X_QT_SETTINGS_CODEC_H
#define IMAGE2X_QT_SETTINGS_CODEC_H

#include <QJsonObject>
#include <QJsonArray>
#include <QDataStream>
#include <QIODevice>
#include <QMetaType>
#include <QVariant>

class IniCapture
{
public:
    void setValue(const QString &key, const QVariant &value)
    {
        QJsonObject encoded;
        if (!value.isValid())
            encoded.insert(QStringLiteral("kind"), QStringLiteral("invalid"));
        else if (value.userType() == QMetaType::QStringList)
        {
            encoded.insert(QStringLiteral("kind"), QStringLiteral("list"));
            encoded.insert(QStringLiteral("value"), QJsonArray::fromStringList(value.toStringList()));
        }
        else if (value.userType() == QMetaType::QString || value.userType() == QMetaType::Bool
                 || value.userType() == QMetaType::Int || value.userType() == QMetaType::UInt
                 || value.userType() == QMetaType::LongLong || value.userType() == QMetaType::ULongLong
                 || value.userType() == QMetaType::Double)
        {
            encoded.insert(QStringLiteral("kind"), QStringLiteral("string"));
            encoded.insert(QStringLiteral("value"), value.toString());
        }
        else
        {
            QByteArray bytes;
            QDataStream stream(&bytes, QIODevice::WriteOnly);
            stream.setVersion(QDataStream::Qt_4_0);
            stream << value;
            if (stream.status() != QDataStream::Ok) valid = false;
            QJsonArray array;
            for (unsigned char byte : bytes) array.append(int(byte));
            encoded.insert(QStringLiteral("kind"), QStringLiteral("variant"));
            encoded.insert(QStringLiteral("value"), array);
        }
        QString normalized = key;
        if (normalized.startsWith('/')) normalized.remove(0, 1);
        values.insert(normalized, encoded);
    }
    QJsonObject values;
    bool valid = true;
};

inline bool decodeIniValues(const QJsonObject &input, QVariantMap *output)
{
    output->clear();
    for (auto it = input.begin(); it != input.end(); ++it)
    {
        const QJsonObject encoded = it.value().toObject();
        const QString kind = encoded.value(QStringLiteral("kind")).toString();
        const QJsonValue data = encoded.value(QStringLiteral("value"));
        QVariant value;
        if (kind == QStringLiteral("string") && data.isString())
            value = data.toString();
        else if (kind == QStringLiteral("list") && data.isArray())
        {
            QStringList list;
            for (const QJsonValue &entry : data.toArray())
            {
                if (!entry.isString()) return false;
                list.append(entry.toString());
            }
            value = list;
        }
        else if (kind == QStringLiteral("variant") && data.isArray())
        {
            QByteArray bytes;
            for (const QJsonValue &entry : data.toArray())
            {
                const int byte = entry.toInt(-1);
                if (byte < 0 || byte > 255) return false;
                bytes.append(char(byte));
            }
            QDataStream stream(bytes);
            stream.setVersion(QDataStream::Qt_4_0);
            stream >> value;
            if (stream.status() != QDataStream::Ok) return false;
        }
        else if (kind != QStringLiteral("invalid"))
            return false;
        output->insert(it.key(), value);
    }
    return true;
}

#endif
