#include "scan.h"
#include "../common/service.h"
#include "network.h"
#include <QtConcurrent>
const QString api = "org.freebsd.AquaNet", root = "/org/freebsd/AquaNet";
struct Snapshot {
  QByteArray data;
  QStringList wifi;
  QMap<QString, std::shared_ptr<Ctrl>> attached;
};
Snapshot snapshot(QStringList attachedNames = {}, bool subscribe = false) {
  QMap<QString, std::shared_ptr<Ctrl>> attached;
  auto devs = devices();
  QJsonArray all;
  QStringList wifi;
  for (auto d : devs) {
    if (d["wifi"].toBool()) {
      auto name = d["name"].toString();
      Ctrl c(name);
      if (c.fd >= 0) {
        wifi << name;
        if (subscribe && !attachedNames.contains(name)) {
          auto channel = std::make_shared<Ctrl>(name);
          if (channel->ask("ATTACH") == "OK")
            attached[name] = channel;
        }
        auto status = c.ask("STATUS");
        d["managed"] = status.contains("wpa_state=");
        for (auto l : (status + "\n" + c.ask("SIGNAL_POLL")).split('\n')) {
          auto k = l.split('=').first();
          if (QList<QByteArray>{"ssid", "bssid", "freq", "wpa_state",
                                "key_mgmt", "RSSI"}
                  .contains(k))
            d[QString(k)] = QString::fromUtf8(decode(l.mid(k.size() + 1)));
        }
        d["networks"] = networks(c.ask("LIST_NETWORKS"), c.ask("SCAN_RESULTS") + "\n" + nativeScan(name));
      }
    }
    all << d;
  }
  QJsonArray dns;
  QFile f("/etc/resolv.conf");
  if (f.open(QIODevice::ReadOnly))
    for (auto l : f.read(16384).split('\n'))
      if (l.simplified().startsWith("nameserver "))
        dns << QString(l.simplified().split(' ').value(1));
  return {QJsonDocument(Obj{{"devices", all}, {"dns", dns}})
              .toJson(QJsonDocument::Compact),
          wifi, attached};
}
struct Monitor {
  std::shared_ptr<Ctrl> c;
  QSocketNotifier notifier;
  Monitor(std::shared_ptr<Ctrl> ctrl)
      : c(ctrl), notifier(ctrl->fd, QSocketNotifier::Read) {}
  ~Monitor() {
    if (c->fd >= 0)
      send(c->fd, "DETACH", 6, MSG_DONTWAIT);
  }
};
struct Net : Service {
  QMap<QString, std::shared_ptr<Monitor>> monitors;
  QTimer timer;
  QFileSystemWatcher dirs;
  void trackSockets() {
    const QString dir = "/var/run/wpa_supplicant";
    if (QFileInfo::exists(dir) && !dirs.directories().contains(dir))
      dirs.addPath(dir);
  }
  QThreadPool pool;
  QByteArray data;
  bool externalManager() {
    return !mock && bus.interface()
                        ->isServiceRegistered("org.freedesktop.NetworkManager")
                        .value();
  }
  bool refreshing = false, again = false, busy = false;
  QStringList history;
  Net(bool test) : Service(test) {
    pool.setMaxThreadCount(1);
    timer.setSingleShot(true);
    timer.setInterval(250);
    connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
    if (mock) {
      data =
          R"({"devices":[{"name":"wlan0","wifi":true,"managed":true,"link":true,"ssid":"Harbour","RSSI":"-58","gateway":"192.0.2.1","wpa_state":"COMPLETED","networks":[{"ssid":"Studio","security":"PSK","signal":-58,"id":2},{"ssid":"Library","security":"Open","signal":-63},{"ssid":"Workshop","security":"SAE","signal":-72}]},{"name":"em0","link":false}]})";
      return;
    }
    trackSockets();
    connect(&dirs, &QFileSystemWatcher::directoryChanged, this, [this] {
      monitors.clear();
      trackSockets();
      schedule();
    });
    int fd = socket(PF_ROUTE, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
      auto n = new QSocketNotifier(fd, QSocketNotifier::Read, this);
      connect(n, &QSocketNotifier::activated, this, [this, fd] {
        char b[8192];
        for (int i = 0; i < 64 && recv(fd, b, sizeof b, 0) > 0; i++) {
        }
        schedule();
      });
    }
    refresh();
  }
  void schedule() {
    if (!timer.isActive())
      timer.start();
  }
  void changed() { bus.send(Msg::createSignal(root, api, "Changed")); }
  void refresh() {
    if (refreshing) {
      again = true;
      return;
    }
    trackSockets();
    refreshing = true;
    auto w = new QFutureWatcher<Snapshot>(this);
    connect(w, &QFutureWatcher<Snapshot>::finished, this, [this, w] {
      auto s = w->result();
      w->deleteLater();
      refreshing = false;
      for (auto name : monitors.keys())
        if (!s.wifi.contains(name))
          monitors.remove(name);
      for (auto name : s.wifi)
        if (!monitors.contains(name) && s.attached.contains(name)) {
          auto m = std::make_shared<Monitor>(s.attached[name]);
          monitors[name] = m;
          connect(&m->notifier, &QSocketNotifier::activated, this,
                  [this, name](int fd) {
                    auto release = [this, name] {
                      auto m = monitors.take(name);
                      if (m) {
                        m->notifier.setEnabled(false);
                        QTimer::singleShot(0, this, [m] {});
                      }
                    };
                    char b[2048];
                    int n = recv(fd, b, sizeof b, 0);
                    if (n <= 0) {
                      release();
                      schedule();
                      return;
                    }
                    QByteArray ev(b, n);
                    QString label;
                    if (ev.contains("CTRL-EVENT-SSID-TEMP-DISABLED") ||
                        ev.contains("AUTH-REJECT"))
                      label = "Authentication failed";
                    else if (ev.contains("CTRL-EVENT-CONNECTED"))
                      label = "Connected";
                    else if (ev.contains("CTRL-EVENT-DISCONNECTED"))
                      label = "Disconnected";
                    if (ev.contains("CTRL-EVENT-TERMINATING"))
                      release();
                    if (!label.isEmpty()) {
                      history.prepend(QTime::currentTime().toString() + " " +
                                      name + " " + label);
                      if (history.size() > 20)
                        history.removeLast();
                    }
                    schedule();
                  });
        }
      auto o = QJsonDocument::fromJson(s.data).object();
      o["history"] = QJsonArray::fromStringList(history);
      auto v = QJsonDocument(o).toJson(QJsonDocument::Compact);
      if (v != data) {
        data = v;
        changed();
      }
      if (again) {
        again = false;
        schedule();
      }
    });
    w->setFuture(
        QtConcurrent::run(&pool, snapshot, QStringList(monitors.keys()), true));
  }
  QString introspect(const QString &) const override {
    return R"(<interface name="org.freebsd.AquaNet">
 <method name="Snapshot"><arg type="s" direction="out"/></method><signal name="Changed"/>
 <method name="Request"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="h" direction="in"/></method></interface>)";
  }
  bool handleMessage(const Msg &m, const Bus &) override {
    if (m.interface() != api)
      return false;
    if (m.member() == "Snapshot" && m.signature().isEmpty())
      return bus.send(m.createReply(QString::fromUtf8(data)));
    auto a = m.arguments();
    if (m.member() != "Request" || m.signature() != "sssh" || mock || busy ||
        a[2].toString().size() > 1024) {
      fail(bus, m);
      return true;
    }
    auto name = a[0].toString(), op = a[1].toString();
    auto o = QJsonDocument::fromJson(a[2].toString().toUtf8()).object();
    if (externalManager() || !monitors.contains(name) ||
        !QStringList{"scan", "disconnect", "reconnect", "join", "select",
                     "priority", "forget"}
             .contains(op)) {
      fail(bus, m, "Interface or operation unavailable");
      return true;
    }
    authorize(
        m, "org.freebsd.aquanet." + QString(op == "scan" ? "scan" : "manage"),
        [=, this] {
          if (externalManager()) {
            fail(bus, m, "NetworkManager owns interface management");
            return;
          }
          auto descriptor = a[3].value<QDBusUnixFileDescriptor>();
          char buf[65];
          auto n =
              recv(descriptor.fileDescriptor(), buf, sizeof buf, MSG_DONTWAIT);
          if (n < 1 || n > 64 || buf[0] != '!') {
            fail(bus, m);
            return;
          }
          QByteArray key(buf + 1, n - 1);
          explicit_bzero(buf, sizeof buf);
          busy = true;
          auto w = new QFutureWatcher<bool>(this);
          connect(w, &QFutureWatcher<bool>::finished, this, [=, this] {
            busy = false;
            if (w->result())
              bus.send(m.createReply());
            else
              fail(bus, m, "Supplicant rejected operation");
            w->deleteLater();
            schedule();
          });
          w->setFuture(QtConcurrent::run(&pool, [=]() mutable {
            if (!devices().value(name)["wifi"].toBool())
              return false;
            Ctrl c(name);
            bool ok = command(c, op, o, key);
            key.fill(0);
            return ok;
          }));
        });
    return true;
  }
};
int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  if (app.arguments().contains("--probe")) {
    auto s = snapshot();
    auto devices =
        QJsonDocument::fromJson(s.data).object()["devices"].toArray();
    qInfo() << "interfaces" << devices.size() << "wireless sockets"
            << s.wifi.size();
    for (auto v : devices) {
      auto d = v.toObject();
      qInfo() << "wifi" << d["wifi"].toBool() << "managed"
              << d["managed"].toBool() << "gateway"
              << !d["gateway"].toString().isEmpty() << "dhcp"
              << d["dhcp"].toBool() << "cached networks"
              << d["networks"].toArray().size();
    }
    return 0;
  }
  setup();
  Net n(app.arguments().contains("--mock"));
  if (!n.bus.registerVirtualObject(root, &n) || !n.bus.registerService(api))
    return 1;
  return app.exec();
}
