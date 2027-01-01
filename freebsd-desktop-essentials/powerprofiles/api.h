#pragma once
#include <QtCore>
#include <QtDBus>
using Rows = QList<QVariantMap>;
inline QString modern = "org.freedesktop.UPower.PowerProfiles",
               legacy = "net.hadess.PowerProfiles",
               props = "org.freedesktop.DBus.Properties";
inline QString path(QString name) { return "/" + name.replace('.', '/'); }
inline QStringList profiles = {"power-saver", "balanced", "performance"};
