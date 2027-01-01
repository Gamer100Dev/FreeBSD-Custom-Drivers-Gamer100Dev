#pragma once
#include <QtCore>
#include <QtDBus>
#include <fcntl.h>
#include <signal.h>
#include <syslog.h>
#include <unistd.h>
using Map = QVariantMap;
using Msg = QDBusMessage;
using Bus = QDBusConnection;
inline int sigfd[2];
inline void finish(int) {
  char c = 1;
  (void)write(sigfd[1], &c, 1);
}
inline void setup() {
  if (pipe2(sigfd, O_NONBLOCK | O_CLOEXEC))
    qFatal("signal pipe");
  auto n = new QSocketNotifier(sigfd[0], QSocketNotifier::Read, qApp);
  QObject::connect(n, &QSocketNotifier::activated, qApp, [] { qApp->quit(); });
  signal(SIGTERM, finish);
  signal(SIGINT, finish);
}
inline void fail(Bus b, Msg m, QString s = "Invalid arguments") {
  b.send(m.createErrorReply(QDBusError::Failed, s));
}
struct Service : QDBusVirtualObject {
  bool mock;
  Bus bus;
  bool pending = false;
  Service(bool test)
      : mock(test), bus(test ? Bus::sessionBus() : Bus::systemBus()) {
    if (!bus.isConnected() ||
        (test && (!qEnvironmentVariableIsSet("DBUS_SESSION_BUS_ADDRESS") ||
                  geteuid() == 0)))
      qFatal("Bus unavailable or unsafe mock environment");
  }
  void authorize(Msg m, QString action, std::function<void()> fn) {
    if (mock) {
      fn();
      return;
    }
    if (pending) {
      fail(bus, m, "Authorization in progress");
      return;
    }
    pending = true;
    auto a = Msg::createMethodCall(
        "org.freedesktop.PolicyKit1", "/org/freedesktop/PolicyKit1/Authority",
        "org.freedesktop.PolicyKit1.Authority", "CheckAuthorization");
    QDBusArgument subject;
    subject.beginStructure();
    subject << QString("system-bus-name") << Map{{"name", m.service()}};
    subject.endStructure();
    QDBusArgument details;
    details.beginMap(QMetaType::fromType<QString>(),
                     QMetaType::fromType<QString>());
    details.endMap();
    a << QVariant::fromValue(subject) << action << QVariant::fromValue(details)
      << uint(m.isInteractiveAuthorizationAllowed()) << QString();
    auto w = new QDBusPendingCallWatcher(bus.asyncCall(a, 60000), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [=, this] {
      pending = false;
      auto r = w->reply();
      w->deleteLater();
      bool allowed = false;
      if (r.signature() == "(bba{ss})") {
        const auto arg = r.arguments()[0].value<QDBusArgument>();
        bool challenge;
        QMap<QString, QString> extra;
        arg.beginStructure();
        arg >> allowed >> challenge >> extra;
        arg.endStructure();
      }
      if (allowed && bus.interface()->isServiceRegistered(m.service()).value())
        fn();
      else
        bus.send(m.createErrorReply(QDBusError::AccessDenied,
                                    "Authorization denied"));
    });
  }
};
