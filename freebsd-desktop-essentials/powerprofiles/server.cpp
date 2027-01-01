#include "../common/service.h"
#include "api.h"
#include "hardware.h"
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/un.h>
struct Hold {
  QString owner, api, profile, reason, app;
};
using Holds = QMap<uint, Hold>;
struct Power : Service {
  Hardware hw;
  QString active, base = "balanced";
  Holds holds;
  uint serial = 0;
  QDBusServiceWatcher watch;
  const QString state = "/var/db/freebsd-power-profiles/selection";
  Power(bool test) : Service(test), hw(test) {
    qDBusRegisterMetaType<Rows>();
    watch.setConnection(bus);
    watch.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    connect(&watch, &QDBusServiceWatcher::serviceUnregistered, this,
            [this](QString s) {
              auto h = holds;
              h.removeIf([&](auto it) { return it.value().owner == s; });
              if (!update(base, h, false)) {
                holds = h;
                notify();
              }
              watch.removeWatchedService(s);
            });
  }
  // The key set comes exclusively from live hardware. Never accept sysctl
  // names from the recovery record, even on a privileged filesystem.
  const QString journal = "/var/run/fbsdprofiles-original.json";
  bool checkpoint() {
    if (!hw.valid() || hw.conflict() || !hw.discover())
      return false;
    QFile file(journal);
    if (file.exists()) {
      if (!file.open(QIODevice::ReadOnly))
        return false;
      auto o = QJsonDocument::fromJson(file.read(65536)).object();
      if (o.isEmpty())
        return false;
      for (auto k : hw.current.keys())
        if (o.contains(QString(k))) {
          int v = o[QString(k)].toInt(-1);
          auto bounds = hw.limits.value(k, {0, 100});
          if (v < bounds.first || v > bounds.second)
            return false;
          hw.original[k] = v;
        }
    }
    QJsonObject o;
    for (auto k : hw.current.keys())
      o[QString(k)] = hw.original[k];
    QSaveFile f(journal);
    auto bytes = QJsonDocument(o).toJson();
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() &&
           f.commit();
  }
  bool published = false;
  QFile lock{"/var/run/fbsdprofiles.lock"};
  bool start() {
    // Serialize rc.d and D-Bus activation before touching the recovery record.
    if (!mock && (!lock.open(QIODevice::ReadWrite) ||
                  flock(lock.handle(), LOCK_EX | LOCK_NB)))
      return false;
    for (auto n : {modern, legacy})
      if (bus.interface()->isServiceRegistered(n).value() || !bus.registerVirtualObject(path(n), this))
        return false;
    if (!mock) {
      if (!checkpoint()) {
        hw.error = hw.conflict() ? "Stop competing powerd or powerdxx first" :
                   "Check EPP, GPU limits, configuration and recovery record";
        return false;
      }
      QFile f(state);
      if (f.open(QIODevice::ReadOnly)) {
        auto s = QString::fromUtf8(f.read(32)).trimmed();
        if (profiles.contains(s))
          base = s;
      }
      int fd =
          socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
      sockaddr_un addr{};
      addr.sun_family = AF_UNIX;
      strlcpy(addr.sun_path, "/var/run/devd.seqpacket.pipe",
              sizeof addr.sun_path);
      if (fd >= 0 && !::connect(fd, (sockaddr *)&addr, sizeof addr)) {
        auto n = new QSocketNotifier(fd, QSocketNotifier::Read, this);
        connect(n, &QSocketNotifier::activated, this, [this, n, fd] {
          char b[2048];
          int l = recv(fd, b, sizeof b, 0);
          if (l <= 0) {
            n->setEnabled(false);
            close(fd);
            return;
          }
          QByteArray ev(b, l);
          if (ev.contains("system=ACPI") &&
              (ev.contains("Resume") || ev.contains("ACAD") ||
               ev.contains("CMBAT"))) {
            if (ev.contains("Resume"))
              update(base, holds, false);
            else
              hw.discover();
          }
        });
      } else if (fd >= 0)
        close(fd);
    }
    // Only publish a verified policy. Reannounce after acquiring both
    // names so already-running PowerDevil instances refresh their cache.
    if (!update(base, {}, false))
      return false;
    for (auto n : {modern, legacy}) {
      if (!bus.registerService(n)) {
        qCritical() << n << bus.lastError();
        hw.apply("restore");
        return false;
      }
    }
    published = true;
    notify();
    return true;
  }
  QString introspect(const QString &p) const override {
    QString n = p == path(modern) ? modern : legacy;
    return QString(R"(<interface name="%1">
 <property name="ActiveProfile" type="s" access="readwrite"/>
 <property name="Profiles" type="aa{sv}" access="read"/>
 <property name="ActiveProfileHolds" type="aa{sv}" access="read"/>
 <property name="PerformanceDegraded" type="s" access="read"/>
 <property name="PerformanceInhibited" type="s" access="read"/>
 <property name="Actions" type="as" access="read"/>
 <property name="ActionsInfo" type="aa{sv}" access="read"/>
 <property name="Version" type="s" access="read"/>
 <method name="HoldProfile"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="u" direction="out"/></method>
 <method name="ReleaseProfile"><arg type="u" direction="in"/></method>
 <method name="SetActionEnabled"><arg type="s" direction="in"/><arg type="b" direction="in"/></method>
 <signal name="ProfileReleased"><arg type="u"/></signal>
 </interface><interface name="org.freebsd.Profiles"><method name="Diagnose"><arg type="s" direction="out"/></method><method name="RestoreDefaults"/></interface>)")
        .arg(n);
  }
  Map values() {
    Rows list, h;
    for (auto s : profiles)
      list << Map{{"Profile", s},
                  {"Driver", "hwpstate_intel"},
                  {"CpuDriver", "hwpstate_intel"}};
    for (auto v : holds)
      h << Map{{"ApplicationId", v.app},
               {"Reason", v.reason},
               {"Profile", v.profile}};
    return {{"ActiveProfile", active},
            {"Profiles", QVariant::fromValue(list)},
            {"ActiveProfileHolds", QVariant::fromValue(h)},
            {"PerformanceInhibited", QString()},
            {"PerformanceDegraded", QString()},
            {"Actions", QStringList()},
            {"ActionsInfo", QVariant::fromValue(Rows{})},
            {"Version", "0.1.1"}};
  }
  void notify() {
    for (auto n : {modern, legacy}) {
      auto s = Msg::createSignal(path(n), props, "PropertiesChanged");
      s << n << values() << QStringList();
      bus.send(s);
    }
  }
  bool update(QString target, Holds h, bool save, bool restore = false) {
    QString desired = target;
    for (auto v : h) {
      desired = v.profile;
      if (desired == "power-saver")
        break;
    }
    if (!hw.apply(restore ? "restore" : desired, [&] {
          if (mock || !save)
            return true;
          QSaveFile f(state);
          auto b = target.toUtf8();
          return f.open(QIODevice::WriteOnly) && f.write(b) == b.size() &&
                 f.commit();
        })) {
      syslog(LOG_ERR, "Cannot update power profile: %s", qPrintable(hw.error));
      return false;
    }
    if (save)
      for (auto i = holds.begin(); i != holds.end(); ++i) {
        auto s = Msg::createTargetedSignal(i->owner, path(i->api), i->api,
                                           "ProfileReleased");
        s << i.key();
        bus.send(s);
      }
    for (auto v : holds)
      watch.removeWatchedService(v.owner);
    for (auto v : h)
      watch.addWatchedService(v.owner);
    active = desired;
    base = target;
    holds = h;
    if (published) notify();
    return true;
  }
  bool handleMessage(const Msg &m, const Bus &) override {
    if (m.interface() == "org.freedesktop.DBus.Introspectable" ||
        m.interface() == "org.freedesktop.DBus.Peer")
      return false;
    auto n = m.path() == path(modern) ? modern : legacy;
    auto a = m.arguments();
    auto f = m.member(), i = m.interface(), sig = m.signature();
    if (i == props && a.value(0) == n) {
      if (f == "GetAll" && sig == "s")
        return bus.send(m.createReply(values()));
      if (f == "Get" && sig == "ss" && values().contains(a[1].toString()))
        return bus.send(m.createReply(
            QVariant::fromValue(QDBusVariant(values()[a[1].toString()]))));
      if (f == "Set" && sig == "ssv" && a[1] == "ActiveProfile") {
        auto v = a[2].value<QDBusVariant>().variant();
        if (v.typeId() == QMetaType::QString &&
            profiles.contains(v.toString())) {
          authorize(m, "org.freebsd.profiles.switch", [=, this] {
            if (update(v.toString(), {}, true))
              bus.send(m.createReply());
            else
              fail(bus, m, hw.error);
          });
          return true;
        }
      }
    }
    if (i == "org.freebsd.Profiles" && sig.isEmpty()) {
      if (f == "Diagnose") {
        auto d = QJsonDocument::fromJson(hw.report().toUtf8()).object();
        d["active"] = active;
        d["selection"] = base;
        return bus.send(
            m.createReply(QString::fromUtf8(QJsonDocument(d).toJson())));
      }
      if (f == "RestoreDefaults") {
        authorize(m, "org.freebsd.profiles.switch", [=, this] {
          if (update("balanced", {}, true, true))
            bus.send(m.createReply());
          else
            fail(bus, m, hw.error);
        });
        return true;
      }
    }
    if (i == n && f == "HoldProfile" && sig == "sss" &&
        (a[0] == "performance" || a[0] == "power-saver") &&
        a[1].toString().size() <= 512 && a[2].toString().size() <= 256 &&
        holds.size() < 128) {
      authorize(m, "org.freebsd.profiles.hold", [=, this] {
        auto h = holds;
        do {
          ++serial;
        } while (!serial || h.contains(serial));
        h[serial] = {m.service(), n, a[0].toString(), a[1].toString(),
                     a[2].toString()};
        if (update(base, h, false))
          bus.send(m.createReply(serial));
        else
          fail(bus, m, hw.error);
      });
      return true;
    }
    if (i == n && f == "ReleaseProfile" && sig == "u" &&
        holds.value(a[0].toUInt()).owner == m.service()) {
      auto h = holds;
      h.remove(a[0].toUInt());
      if (update(base, h, false))
        bus.send(m.createReply());
      else
        fail(bus, m, hw.error);
      return true;
    }
    fail(bus, m);
    return true;
  }
};
int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  setup();
  if (app.arguments().contains("--probe")) {
    Hardware hw(false);
    qInfo().noquote() << hw.report();
    return 0;
  }
  Power p(app.arguments().contains("--mock"));
  if (!p.start()) {
    qCritical() << "Cannot claim both bus names or apply policy" << p.hw.error;
    return 1;
  }
  int rc = app.exec();
  if (!p.hw.apply("restore"))
    return 1;
  if (!p.mock)
    QFile::remove(p.journal);
  return rc;
}
