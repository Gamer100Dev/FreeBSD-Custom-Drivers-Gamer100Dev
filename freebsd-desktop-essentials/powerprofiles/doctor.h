#pragma once
#include "api.h"
#include "hardware.h"

// Read-only checks. Avoid auto-start so a stopped service stays visible.
inline int doctor() {
  QTextStream out(stdout);
  bool ok = true;
  auto check = [&](QString label, bool pass, QString hint,
                   bool optional = false) {
    out << label.leftJustified(34)
        << (pass       ? "PASS"
            : optional ? "WARN"
                       : "FAIL");
    if (!pass)
      out << "  " << hint;
    out << Qt::endl;
    if (!pass && !optional)
      ok = false;
  };
  out << "FreeBSD Power Profiles Diagnostics\n";
  auto sys = QDBusConnection::systemBus(),
       session = QDBusConnection::sessionBus();
  auto call = [](QDBusConnection b, QString service, QString object,
                 QString iface, QString method, QVariantList args = {}) {
    auto m = QDBusMessage::createMethodCall(service, object, iface, method);
    m.setAutoStartService(false);
    m.setArguments(args);
    return b.call(m, QDBus::Block, 3000);
  };
  auto owner = [](QDBusConnection b, QString name) {
    return b.isConnected() ? b.interface()->serviceOwner(name).value()
                           : QString();
  };
  auto complete = [](QStringList names) {
    for (auto p : profiles)
      if (!names.contains(p))
        return false;
    return true;
  };
  check("System D-Bus", sys.isConnected(), "Check service dbus status");
  auto id = owner(sys, modern);
  check("Daemon running", !id.isEmpty(),
        "Check service fbsdprofiles status and powerd conflicts");
  QString active;
  for (auto name : {modern, legacy}) {
    bool opt = name == legacy;
    auto all = call(sys, name, path(name), props, "GetAll", {name});
    auto data = qdbus_cast<QVariantMap>(all.arguments().value(0));
    auto get =
        call(sys, name, path(name), props, "Get", {name, "ActiveProfile"});
    QString current =
        get.arguments().value(0).value<QDBusVariant>().variant().toString();
    if (!opt)
      active = current;
    bool api = !id.isEmpty() && owner(sys, name) == id &&
               all.signature() == "a{sv}" && get.signature() == "v" &&
               data.value("ActiveProfile") == current &&
               profiles.contains(current) && current == active;
    check(opt ? "Legacy D-Bus API (optional)" : "Modern D-Bus API", api,
          "Check owner, object and Properties.Get/GetAll: " +
              all.errorMessage(),
          opt);
    auto xml = call(sys, name, path(name),
                    "org.freedesktop.DBus.Introspectable", "Introspect");
    QXmlStreamReader reader(xml.arguments().value(0).toString());
    QMap<QString, QString> types;
    bool match = false;
    while (!reader.atEnd()) {
      reader.readNext();
      if (!reader.isStartElement())
        continue;
      auto a = reader.attributes();
      if (reader.name() == u"interface")
        match = a.value("name") == name;
      if (match && reader.name() == u"property")
        types[a.value("name").toString()] = a.value("type").toString();
    }
    QStringList invalid;
    QMap<QString, QString> expected = {{"ActiveProfile", "s"},
                                       {"Profiles", "aa{sv}"},
                                       {"ActiveProfileHolds", "aa{sv}"},
                                       {"PerformanceDegraded", "s"},
                                       {"PerformanceInhibited", "s"},
                                       {"Actions", "as"},
                                       {"Version", "s"},
                                       {"ActionsInfo", "aa{sv}"}};
    for (auto key : expected.keys()) {
      auto v = data.value(key);
      QString sig;
      if (v.metaType() == QMetaType::fromType<QDBusArgument>())
        sig = v.value<QDBusArgument>().currentSignature();
      else if (v.isValid())
        sig = QString::fromLatin1(QDBusMetaType::typeToSignature(v.metaType()));
      if (types.value(key) != expected[key] || sig != expected[key])
        invalid << key;
    }
    check(opt ? "Legacy signatures (optional)" : "D-Bus property signatures",
          invalid.isEmpty() && !reader.hasError(),
          "Compare XML and wire types for " + invalid.join(", "), opt);
    QStringList names;
    if (!invalid.contains("Profiles"))
      for (auto row : qdbus_cast<Rows>(data.value("Profiles")))
        if (!row.value("Driver").toString().isEmpty() &&
            row.value("Driver") != "placeholder")
          names << row.value("Profile").toString();
    check(opt ? "Legacy choices (optional)" : "Available profiles",
          complete(names), "Check Profile and Driver dictionaries", opt);
  }
  check("Active profile: " + active, profiles.contains(active),
        "Check saved policy and hardware apply errors");
  QProcess auth;
  auth.start("/usr/local/bin/pkcheck",
             {"--action-id", "org.freebsd.profiles.switch", "--system-bus-name",
              sys.baseService()});
  check("Polkit switch permission",
        auth.waitForFinished(5000) &&
            auth.exitStatus() == QProcess::NormalExit && auth.exitCode() == 0,
        "Run from an active desktop. Check polkitd and fbsdprofiles.policy: " +
            QString::fromUtf8(auth.readAllStandardError()).trimmed());
  QString kde = "org.kde.Solid.PowerManagement",
          obj = "/org/kde/Solid/PowerManagement/Actions/PowerProfile",
          iface = kde + ".Actions.PowerProfile";
  check("PowerDevil running", !owner(session, kde).isEmpty(),
        "Run in Plasma as the desktop user and check PowerDevil");
  auto now = call(session, kde, obj, iface, "currentProfile");
  auto choices = call(session, kde, obj, iface, "profileChoices");
  check("PowerDevil profile action",
        now.signature() == "s" && choices.signature() == "as",
        "Check action plugin and restart PowerDevil after installing daemon: " +
            now.errorMessage());
  auto value = now.arguments().value(0).toString();
  check("PowerDevil current: " + value, profiles.contains(value),
        "Check initial GetAll and PropertiesChanged");
  check("PowerDevil profile choices",
        complete(choices.arguments().value(0).toStringList()),
        "Check daemon metadata and refresh PowerDevil");
  Hardware hw(false);
  bool ready = hw.discover() && hw.valid() && !hw.conflict() &&
               profiles.contains(active);
  for (auto k : hw.current.keys())
    if (k.startsWith("dev.") && hw.current[k] != hw.policy.value(active, -1))
      ready = false;
  check("CPU backend", ready,
        "Check EPP values, config and competing powerd services");
  bool gpu = !hw.limits.isEmpty();
  for (auto k : hw.limits.keys()) {
    auto prefix = k.left(k.size() - 12);
    int boost = hw.read(prefix + "boost_freq_mhz");
    out << k << " = " << hw.current[k] << " MHz, boost " << boost << " MHz\n";
    gpu &= boost > 0 &&
           (active != "power-saver" || !hw.cap ||
            hw.current[k] <=
                hw.limits[k].first +
                    (hw.limits[k].second - hw.limits[k].first) * hw.cap / 100);
  }
  check("Intel GPU backend", gpu,
        "Check i915 GT RPS controls, boost and SaverGpuPercent", !hw.cap);
  check("Profile synchronisation", profiles.contains(active) && active == value,
        "Compare session currentProfile with system ActiveProfile");
  return ok ? 0 : 1;
}
