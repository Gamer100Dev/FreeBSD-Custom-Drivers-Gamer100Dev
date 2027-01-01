#include <KNotification>
#include <KWallet>
#include <QtDBus>
#include <QtQml>
#include <sys/socket.h>
#include <unistd.h>
class Client : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
  Q_PROPERTY(QString message READ message NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  const QString api = "org.freebsd.AquaNet", root = "/org/freebsd/AquaNet";
  QDBusConnection bus = QDBusConnection::systemBus();
  QVariantMap data;
  QString text;
  bool working = false;

public:
  Client() {
    bus.connect(api, root, api, "Changed", this, SLOT(refresh()));
    auto w = new QDBusServiceWatcher(
        api, bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(w, &QDBusServiceWatcher::serviceOwnerChanged, this,
            &Client::refresh);
    refresh();
  }
  QVariantMap state() const { return data; }
  QString message() const { return text; }
  bool busy() const { return working; }
  Q_INVOKABLE void walletRequest(QString dev, QVariantMap options,
                                 QString password, QString mode) {
    if (working || !QStringList{"remember", "use", "erase"}.contains(mode))
      return;
    auto wallet = KWallet::Wallet::openWallet(KWallet::Wallet::NetworkWallet(),
                                              0, KWallet::Wallet::Asynchronous);
    if (!wallet) {
      text = "KWallet unavailable";
      emit changed();
      return;
    }
    working = true;
    emit changed();
    auto id = options["security"].toString() + ":" +
              options["ssid"].toString().toUtf8().toHex();
    wallet->setParent(this);
    connect(wallet, &KWallet::Wallet::walletOpened, this,
            [=, this](bool ok) mutable {
              wallet->deleteLater();
              working = false;
              QString folder = "AquaNet";
              if (ok &&
                  (wallet->hasFolder(folder) || wallet->createFolder(folder)) &&
                  wallet->setFolder(folder)) {
                if (mode == "erase") {
                  text = wallet->removeEntry(id) ? "No stored password"
                                                 : "Password removed";
                  emit changed();
                  return;
                }
                if ((mode == "remember" && !password.isEmpty() &&
                     !wallet->writePassword(id, password)) ||
                    (mode == "use" && !wallet->readPassword(id, password))) {
                  request(dev, "join", options, password);
                  password.fill(' ');
                  return;
                }
              }
              text = "KWallet operation failed or missing password";
              emit changed();
            });
  }
  Q_INVOKABLE void request(QString dev, QString op, QVariantMap options,
                           QString password) {
    if (working)
      return;
    int fd[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, fd))
      return;
    auto key = "!" + password.toUtf8();
    password.fill(' ');
    auto sent = send(fd[0], key, key.size(), 0);
    key.fill(0);
    close(fd[0]);
    QDBusUnixFileDescriptor desc;
    desc.giveFileDescriptor(fd[1]);
    if (sent != key.size())
      return;
    auto m = QDBusMessage::createMethodCall(api, root, api, "Request");
    m.setInteractiveAuthorizationAllowed(true);
    m << dev << op
      << QString::fromUtf8(
             QJsonDocument::fromVariant(options).toJson(QJsonDocument::Compact))
      << QVariant::fromValue(desc);
    working = true;
    text.clear();
    emit changed();
    auto w = new QDBusPendingCallWatcher(bus.asyncCall(m, 70000), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
      working = false;
      text = w->isError()
                 ? "Request failed. Check permissions and Wi-Fi support."
                 : QString();
      if (!text.isEmpty())
        KNotification::event(KNotification::Warning, "AquaNet", text);
      w->deleteLater();
      emit changed();
    });
  }
public slots:
  void refresh() {
    auto w = new QDBusPendingCallWatcher(
        bus.asyncCall(
            QDBusMessage::createMethodCall(api, root, api, "Snapshot")),
        this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
      auto r = w->reply();
      w->deleteLater();
      if (r.type() == QDBusMessage::ErrorMessage) {
        data.clear();
        text = "AquaNet service unavailable";
      } else {
        auto old = data.value("history").toList();
        data =
            QJsonDocument::fromJson(r.arguments().value(0).toString().toUtf8())
                .object()
                .toVariantMap();
        auto h = data.value("history").toList();
        if (h != old && h.value(0).toString().endsWith("Authentication failed"))
          KNotification::event(KNotification::Warning, "AquaNet",
                               "Wi-Fi authentication failed");
        text.clear();
      }
      emit changed();
    });
  }
signals:
  void changed();
};
class Plugin : public QQmlExtensionPlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)
public:
  void registerTypes(const char *uri) override {
    qmlRegisterType<Client>(uri, 1, 0, "NetworkClient");
  }
};
#include "plugin.moc"
