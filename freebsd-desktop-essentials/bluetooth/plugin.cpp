#include <QtConcurrent>
#include <QtQml>
#include <sys/sysctl.h>
extern "C" {
#include <bluetooth.h>
}
namespace {
int collect(int, const struct bt_devinfo *di, void *arg) {
  if ((di->state & NG_HCI_UNIT_READY) == NG_HCI_UNIT_READY)
    static_cast<QStringList *>(arg)->append(QString::fromLatin1(di->devname));
  return 0;
}
QString deviceName(QByteArray node, const struct bt_devinquiry &peer) {
  ng_hci_remote_name_req_cp cp{};
  ng_hci_remote_name_req_compl_ep ep{};
  cp.bdaddr = peer.bdaddr;
  cp.page_scan_rep_mode = peer.pscan_rep_mode;
  cp.clock_offset = htole16(peer.clock_offset);
  struct bt_devreq r{};
  r.opcode = NG_HCI_OPCODE(NG_HCI_OGF_LINK_CONTROL, NG_HCI_OCF_REMOTE_NAME_REQ);
  r.event = NG_HCI_EVENT_REMOTE_NAME_REQ_COMPL;
  r.cparam = &cp;
  r.clen = sizeof cp;
  r.rparam = &ep;
  r.rlen = sizeof ep;
  int fd = bt_devopen(node.constData());
  if (fd < 0)
    return {};
  int rc = bt_devreq(fd, &r, 2);
  bt_devclose(fd);
  if (rc < 0 || ep.status || memcmp(&ep.bdaddr, &peer.bdaddr, sizeof ep.bdaddr))
    return {};
  return QString::fromUtf8(reinterpret_cast<const char *>(ep.name),
                           sizeof ep.name)
      .section(QChar(0), 0, 0)
      .simplified();
}
// Bluetooth Class of Device, major device field, bits 8..12.
// Keep the original address as the selection key even for identical names.
QVariantMap describe(const struct bt_devinquiry &peer, const QString &node) {
  QString kind,icon="bluetooth";
  switch(peer.dev_class[1]&31) {
  case 1:kind="Computer";icon="computer";break;
  case 2:kind="Phone";icon="phone";break;
  case 3:kind="Network access point";icon="wireless";break;
  case 4:kind="Audio / video";icon="audio";break;
  case 5:kind="Peripheral";icon="peripheral";break;
  case 6:kind="Imaging";break;
  case 7:kind="Wearable";break;
  case 8:kind="Toy";break;
  case 9:kind="Health device";break;
  }
  return {{"kind",kind},{"icon",icon},{"adapter",node},
          {"seen",QTime::currentTime().toString("HH:mm:ss")}};
}
QVariantMap discover(bool scan) {
  QStringList nodes;
  int n = bt_devenum(collect, &nodes);
  QVariantList rows;
  if (nodes.isEmpty()) {
    char driver[64];
    size_t len = sizeof driver;
    bool attached =
        sysctlbyname("dev.ubt.0.%driver", driver, &len, nullptr, 0) == 0;
    return {{"ready", false},
            {"message", attached ? "USB adapter detected. The Bluetooth "
                                   "controller is not initialized."
                        : n < 0  ? "Bluetooth service unavailable"
                                 : "No Bluetooth controller detected"}};
  }
  if (scan) {
    QSet<QString> seen;
    bool success = false;
    for (auto name : nodes) {
      auto node = name.toLatin1();
      struct bt_devinquiry *results = nullptr;
      int count = bt_devinquiry(node.constData(), 6, 64, &results);
      if (count < 0)
        continue;
      success = true;
      QElapsedTimer clock;
      clock.start();
      for (int i = 0; i < count; i++) {
        auto &peer = results[i];
        char addr[32] = {};
        bt_ntoa(&peer.bdaddr, addr);
        QString id = QString::fromLatin1(addr);
        if (seen.contains(id))
          continue;
        seen.insert(id);
        auto title =
            clock.elapsed() < 6000 ? deviceName(node, peer) : QString();
        auto row=describe(peer,name);
        row["address"]=id;
        row["name"]=title;
        rows.append(row);
      }
      free(results);
    }
    if (!success)
      return {{"ready", true},
              {"message", "Discovery failed. Check controller status."}};
  }
  return {{"ready", true},
          {"message", scan ? (rows.empty() ? "No discoverable devices found"
                                           : "Nearby devices")
                           : "Ready to scan"},
          {"devices", rows}};
}
} // namespace
class Radio : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  QVariantMap data;
  QFutureWatcher<QVariantMap> watcher;

public:
  Radio() {
    connect(&watcher, &QFutureWatcher<QVariantMap>::finished, this, [this] {
      data = watcher.result();
      emit changed();
    });
    refresh(false);
  }
  QVariantMap state() const { return data; }
  bool busy() const { return watcher.isRunning(); }
  Q_INVOKABLE void refresh(bool scan) {
    if (busy())
      return;
    watcher.setFuture(QtConcurrent::run(discover, scan));
    emit changed();
  }
signals:
  void changed();
};
class RadioPlugin : public QQmlExtensionPlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)
public:
  void registerTypes(const char *uri) override {
    qmlRegisterType<Radio>(uri, 1, 0, "BluetoothRadio");
  }
};
#include "plugin.moc"
