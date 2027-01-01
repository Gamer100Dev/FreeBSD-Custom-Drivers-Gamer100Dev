#include "api.h"
#include "doctor.h"
int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  auto args = app.arguments();
  bool test = args.removeAll("--mock");
  auto bus =
      test ? QDBusConnection::sessionBus() : QDBusConnection::systemBus();
  auto cmd = args.value(1);
  if (cmd == "doctor" && !test) return doctor();
  QString i = props, f = "Get";
  QVariantList a = {modern, QString("ActiveProfile")};
  if (cmd == "list")
    a[1] = "Profiles";
  else if (cmd == "set" && profiles.contains(args.value(2))) {
    f = "Set";
    a << QVariant::fromValue(QDBusVariant(args[2]));
  } else if (QStringList{"diagnose", "status", "capabilities",
                         "restore-defaults"}
                 .contains(cmd)) {
    i = "org.freebsd.Profiles";
    f = cmd == "restore-defaults" ? "RestoreDefaults" : "Diagnose";
    a.clear();
  } else if (cmd != "get")
    return 2;
  auto m = QDBusMessage::createMethodCall(modern, path(modern), i, f);
  m.setArguments(a);
  m.setInteractiveAuthorizationAllowed(true);
  auto r = bus.call(m, QDBus::Block, 65000);
  if (r.type() == QDBusMessage::ErrorMessage) {
    qCritical() << r.errorMessage();
    return 1;
  }
  QTextStream out(stdout);
  auto v = r.arguments().value(0);
  if (cmd == "list") {
    auto list = qdbus_cast<Rows>(v.value<QDBusVariant>().variant());
    for (auto item : list)
      out << item["Profile"].toString() << '\n';
  } else if (cmd == "get")
    out << v.value<QDBusVariant>().variant().toString() << '\n';
  else if (v.isValid())
    out << v.toString() << '\n';
}
