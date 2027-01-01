#include "../aquanet/network.h"
#include "../aquanet/scan.h"
#include "../powerprofiles/api.h"
#include "../powerprofiles/hardware.h"
#define CHECK(test)                                                            \
  do {                                                                         \
    if (!(test))                                                               \
      qFatal("Failure line %d", __LINE__);                                     \
  } while (false)
struct Observer : QObject {
  Q_OBJECT
public:
  uint released = 0;
  int updates = 0;
public slots:
  void changed(QString api, QVariantMap map, QStringList) {
    if (api == modern && map.contains("ActiveProfile"))
      updates++;
  }
  void release(uint id) { released = id; }
};
void integration() {
  auto b = QDBusConnection::sessionBus();
  Observer observer;
  CHECK(b.connect(modern, path(modern), props, "PropertiesChanged", &observer,
                  SLOT(changed(QString, QVariantMap, QStringList))));
  CHECK(b.connect(legacy, path(legacy), legacy, "ProfileReleased", &observer,
                  SLOT(release(uint))));
  auto other =
      QDBusConnection::connectToBus(QDBusConnection::SessionBus, "other");
  auto call = [](QDBusConnection bus, QString api, QString method,
                 QVariantList args) {
    auto m = QDBusMessage::createMethodCall(
        api, path(api), method == "Get" || method == "Set" ? props : api,
        method);
    m.setArguments(args);
    return bus.call(m);
  };
  auto get = [&] {
    return call(b, modern, "Get", {modern, "ActiveProfile"})
        .arguments()
        .value(0)
        .value<QDBusVariant>()
        .variant()
        .toString();
  };
  auto hold = [&](QDBusConnection bus, QString n, QString p) {
    return call(bus, n, "HoldProfile", {p, "test", "org.freebsd.test"})
        .arguments()
        .value(0)
        .toUInt();
  };
  auto set = [&](QString p) {
    return call(
        b, modern, "Set",
        {modern, "ActiveProfile", QVariant::fromValue(QDBusVariant(p))});
  };
  CHECK(get() == "balanced");
  CHECK(set("bogus").type() == QDBusMessage::ErrorMessage);
  CHECK(!hold(b, modern, "balanced"));
  uint a = hold(b, modern, "performance");
  CHECK(a && get() == "performance");
  CHECK(call(other, legacy, "ReleaseProfile", {a}).type() ==
        QDBusMessage::ErrorMessage);
  auto c = hold(other, legacy, "power-saver");
  CHECK(c && get() == "power-saver");
  QDBusConnection::disconnectFromBus("other");
  other = b;
  for (int k = 0; k < 50 && get() != "performance"; k++)
    QThread::msleep(20);
  CHECK(get() == "performance");
  CHECK(call(b, modern, "ReleaseProfile", {a}).type() ==
            QDBusMessage::ReplyMessage &&
        get() == "balanced");
  uint last = hold(b, legacy, "performance");
  CHECK(last);
  CHECK(set("power-saver").type() == QDBusMessage::ReplyMessage &&
        get() == "power-saver");
  for (int k = 0; k < 60 && (!observer.released || !observer.updates); k++) {
    QCoreApplication::processEvents();
    QThread::msleep(10);
  }
  CHECK(observer.updates > 0 && observer.released == last);
}
int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  if (argc == 2) {
    integration();
    return 0;
  }
  struct Fake {
    QList<QByteArray> sent;
    QByteArray reject;
    QByteArray ask(QByteArray cmd) {
      sent << cmd;
      if (cmd == reject)
        return "FAIL";
      if (cmd == "ADD_NETWORK")
        return "5";
      if (cmd == "LIST_NETWORKS")
        return "network id / ssid / bssid / "
               "flags\n1\tA\tany\t[CURRENT]\n2\tB\tany\t[DISABLED]"
               "\n5\tX\tany\t[DISABLED]";
      return "OK";
    }
  } fake;
  Obj join = {{"ssid", "X"}, {"security", "PSK"}};
  CHECK(command(fake, "join", join, "12345678"));
  CHECK(fake.sent.contains("ENABLE_NETWORK 1 no-connect") &&
        !fake.sent.contains("ENABLE_NETWORK 2 no-connect"));
  fake.reject = "SET_NETWORK 5 proto RSN";
  CHECK(!command(fake, "join", join, "12345678") &&
        fake.sent.last() == "REMOVE_NETWORK 5");
  CHECK(command(fake, "disconnect", {}, {}));
  CHECK(command(fake, "reconnect", {}, {}));
  CHECK(!command(fake, "unknown", {}, {}));
  Hardware h(true);
  auto baseline = h.sim;
  CHECK(h.apply("power-saver") && h.sim["cpu0"] == 90 && h.sim["gpu1"] == 580);
  CHECK(h.apply("balanced") && h.sim == baseline);
  for (auto k : h.sim.keys()) {
    h.fault = k;
    CHECK(!h.apply("power-saver") && h.sim == baseline);
  }
  h.fault.clear();
  CHECK(!h.apply("performance", [] { return false; }) && h.sim == baseline);
  h.sim.remove("gpu0");
  h.sim.remove("gpu1");
  CHECK(h.apply("performance"));
  h.sim.clear();
  CHECK(!h.apply("balanced"));
  auto rsn = QByteArray::fromHex("30120100000fac040100000fac040100000fac02");
  CHECK(scanSecurity(rsn, true) == "[WPA2-PSK]");
  rsn.back() = 8;
  CHECK(scanSecurity(rsn, true) == "[SAE]");
  CHECK(scanSecurity(rsn.first(8), false) == "[RSN]");
  CHECK(scanSecurity({}, true) == "[RSN]" &&
        scanSecurity({}, false) == "[ESS]");
  ieee80211req_scan_result record{};
  QByteArray name = QByteArray::fromHex("615c0962");
  record.isr_ie_off = sizeof(record);
  record.isr_len = sizeof(record) + name.size() + rsn.size();
  record.isr_ssid_len = name.size();
  record.isr_ie_len = rsn.size();
  record.isr_noise = -95;
  record.isr_rssi = 80;
  auto raw =
      QByteArray(reinterpret_cast<char *>(&record), sizeof record) + name + rsn;
  CHECK(parseNativeScan(raw.first(raw.size() - 1)).isEmpty());
  auto native = networks({}, parseNativeScan(raw));
  CHECK(native.size() == 1 &&
        native.first().toObject()["ssid"].toString().toUtf8() == name);
  auto rows =
      networks("2\thello\tany\t[CURRENT]\n",
               "a\t2412\t-72\t[WPA2-PSK-CCMP]\thello\nb\t5180\t-50\t[SAE]"
               "\thello\nc\t5200\t-70\t[ESS]\t\nx\t2412\t-67\t[ESS]\tworld\n");
  CHECK(rows.size() == 2);
  auto r = rows[0].toObject();
  CHECK(r["id"] == 2 && r["security"] == "SAE" && r["channel"] == 36 &&
        r["bssid"] == "b");
  CHECK(decode("a\\x20b\\t\\\\") == "a b\t\\");
  CHECK(validJoin("a;$(x)\n", "12345678", "PSK"));
  CHECK(!validJoin("a", "1234\n5678", "PSK") &&
        !validJoin("a", "short", "PSK"));
  CHECK(!validJoin(QByteArray(33, 'a'), "", "Open") &&
        validJoin("x", "", "Open"));
  CHECK(!validJoin("x", "12345678", "EAP"));
}

#include "checks.moc"
