#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>
#include <unistd.h>
int main(int argc, char **argv) {
  if (geteuid() == 0)
    return 1;
  QGuiApplication app(argc, argv);
  app.setDesktopFileName("org.freebsd.aquanet");
  QQmlApplicationEngine e;
  e.load(QUrl("qrc:/aquanet/Main.qml"));
  if (e.rootObjects().isEmpty())
    return 2;
  if (app.arguments().contains("--smoke"))
    QTimer::singleShot(1500, &app, [&] {
      auto w = qobject_cast<QQuickWindow *>(e.rootObjects()[0]);
      auto img = w->grabWindow();
      if (app.arguments().size() == 3)
        img.save(app.arguments()[2]);
      app.exit(img.isNull() ? 3 : 0);
    });
  return app.exec();
}
